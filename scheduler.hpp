#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <vector>

namespace pool {
enum class Kind { draw, compute, blur, consume };
using Id = uint32_t;
struct Pass {
    Kind kind;
    std::set<Id> reads, writes;
    bool known; // All resource identities and side effects must be resolved.
};

// Resource IDs name underlying storage. Overlapping views must use the same ID.
class Graph {
    struct History {
        std::set<size_t> readers;
        std::set<size_t> writer;
    };
    std::map<Id, History> history;
    std::vector<std::set<size_t>> ancestors;
    std::vector<Pass> passes;
    std::set<size_t> barrier;
public:
    size_t add(const Pass& p) {
        const size_t n = passes.size();
        if (n >= 256) throw std::length_error("frame graph capacity");
        auto deps = barrier;
        if (!p.known) {
            for (size_t i=0; i<n; ++i) deps.insert(i);
            barrier = {n};
        }
        for (Id id : p.reads) {
            const auto& writers=history[id].writer;
            deps.insert(writers.begin(),writers.end());
        }
        for (Id id : p.writes) {
            auto& h = history[id];
            deps.insert(h.writer.begin(), h.writer.end());
            deps.insert(h.readers.begin(), h.readers.end());
            h.writer = {n};
            h.readers.clear();
        }
        for (Id id : p.reads)
            if (!p.writes.contains(id)) history[id].readers.insert(n);
        auto closure = deps;
        for (size_t d : deps) closure.insert(ancestors[d].begin(), ancestors[d].end());
        ancestors.push_back(std::move(closure));
        passes.push_back(p);
        return n;
    }
    bool after(size_t b, size_t a) const { return ancestors.at(b).contains(a); }
    bool eligible(size_t job, size_t render) const {
        const auto& p = passes.at(job);
        const auto& r = passes.at(render);
        return r.kind == Kind::draw && r.known && p.known &&
            (p.kind == Kind::compute || p.kind == Kind::blur) &&
            !p.writes.empty() && !after(job,render) && !after(render,job);
    }
    // A chain may keep its intermediates private only when there are no
    // outside readers, unrelated writes, or hidden ordering boundaries.
    bool canGroup(std::span<const size_t> jobs,size_t render) const {
        if (jobs.empty()) return false;
        for (size_t i=0;i<jobs.size();++i) {
            const size_t n=jobs[i];
            if (!eligible(n,render)) return false;
            const auto& p=passes[n];
            if (p.reads.size()!=1 || p.writes.size()!=1 || p.reads==p.writes) return false;
            if (i && (n!=jobs[i-1]+1 || p.reads!=passes[n-1].writes)) return false;
            if (i+1==jobs.size()) break;
            Id intermediate=*p.writes.begin();
            for(size_t later=n+2;later<passes.size();++later) {
                if (!passes[later].known || passes[later].reads.contains(intermediate)) return false;
                if (passes[later].writes.contains(intermediate)) break;
            }
        }
        return true;
    }
};

// Four balanced orderings prevent one route always following the same workload.
enum class Trial : unsigned { gtx, repeated, resident, adaptive };
inline Trial order(unsigned block,unsigned position) {
    constexpr std::array<unsigned,4> pattern{0,1,3,2};
    return static_cast<Trial>((pattern.at(position)+block)%4);
}

struct Estimate {
    std::array<double,12> window{};
    double median = 0, upper = 0;
    size_t samples = 0, cursor = 0;
    void update(double us) {
        if (!std::isfinite(us) || us < 0) throw std::invalid_argument("bad duration");
        window[cursor]=us;
        cursor=(cursor+1)%window.size();
        samples=std::min(samples+1,window.size());
        auto sorted=window;
        std::sort(sorted.begin(),sorted.begin()+samples);
        median=(sorted[(samples-1)/2]+sorted[samples/2])*0.5;
        upper=sorted[(samples*9+9)/10-1];
    }
};

enum class Route { local, remote };
struct Decision {
    Route route;
    const char* reason;
};

// One instance per kernel, input shape and render-load class. Wall time includes
// both transfers, queue stalls, GPU work and host submission/completion.
class Scheduler {
    bool offload = false;
public:
    Estimate local, remote;
    void observe(Route route, double us) {
        (route == Route::remote ? remote : local).update(us);
    }
    Decision choose(const Graph& graph, size_t job, size_t draw, bool bridgeReady, bool budgetOK) {
        if (!graph.eligible(job, draw)) return {Route::local, "dependency"};
        if (!bridgeReady || !budgetOK) return {Route::local, "unavailable"};
        if (local.samples < 4 || remote.samples < 4) return {Route::local, "cold"};
        const double gain = local.median - remote.median;
        const double margin = std::max(15.0, 0.05*local.median);
        // Don't trade severe tail regressions for a better typical frame.
        offload = remote.upper <= local.upper + margin && gain > (offload ? margin*0.4 : margin);
        return offload ? Decision{Route::remote, "overlap"} : Decision{Route::local, "cost"};
    }
};
}
