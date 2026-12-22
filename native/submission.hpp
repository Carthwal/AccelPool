#pragma once
#include "../scheduler.hpp"
#include <mutex>
#include <optional>

namespace pool::native {
enum class Op { raster, lights, resolve, compose };
struct Binding {
    Op op;
    Id input,output;
    uint32_t groups;
    bool operator==(const Binding&) const = default;
};

// The owned program has four disjoint allocations. 1 is the in-place scene,
// 2 the immutable light table, 3 the private accumulation and 4 the light map.
constexpr std::array<Binding,4> layout{{
    {Op::raster,0,1,3},{Op::lights,2,3,256},
    {Op::resolve,3,4,256},{Op::compose,4,1,9216}
}};
struct Frame {
    uint32_t sequence=0;
    uint32_t drawIterations=1024;
    uint32_t lightCount=512;
    uint64_t tableVersion=1;
    bool independent=true;
    std::array<Binding,4> commands=layout;
};
enum class Status { ok, invalid, stale, full };
inline Status validate(const Frame& f,uint64_t resident) {
    if(f.commands!=layout || !f.lightCount || f.lightCount>1024 ||
       !f.drawIterations || f.drawIterations>4096) return Status::invalid;
    if(!f.tableVersion || f.tableVersion!=resident) return Status::stale;
    return Status::ok;
}

// No GPU waits in the producer. A successful submission transfers a snapshot,
// never caller-owned pointers. The executor is the sole queue consumer.
class Inbox {
    std::mutex lock;
    std::array<Frame,4> frames{};
    size_t head=0,count=0;
    const uint64_t resident;
public:
    explicit Inbox(uint64_t version):resident(version) {}
    Status submit(const Frame& f) {
        auto status=validate(f,resident);
        if(status!=Status::ok) return status;
        std::lock_guard guard(lock);
        if(count==frames.size()) return Status::full;
        frames[(head+count++)%frames.size()]=f;
        return Status::ok;
    }
    std::optional<Frame> pop() {
        std::lock_guard guard(lock);
        if(!count) return {};
        auto result=frames[head];
        head=(head+1)%frames.size();
        --count;
        return result;
    }
};

inline bool independent(const Frame& f) {
    if(!f.independent || f.commands!=layout) return false;
    Graph graph;
    const auto& [draw,lights,resolve,compose]=f.commands;
    auto r=graph.add({Kind::draw,{},{draw.output},true});
    std::array jobs{
        graph.add({Kind::compute,{lights.input},{lights.output},true}),
        graph.add({Kind::compute,{resolve.input},{resolve.output},true})};
    auto join=graph.add({Kind::consume,{compose.input,compose.output},{compose.output},true});
    return graph.canGroup(jobs,r) && graph.after(join,r) && graph.after(join,jobs.back());
}

struct Load {
    bool available=false,room=false;
    unsigned pending=0,depth=0;
    double rxBusy=-1;
};
struct Policy {
    Estimate local,mixed,transfer,stall,worker,localTail,mixedTail;
    bool enabled=false;
    Decision choose(const Frame& f,Load load) {
        if(!independent(f)) return {Route::local,"dependent"};
        if(!load.available || !load.room) return {Route::local,"budget-or-device"};
        if(load.depth<2 || load.pending>=load.depth-1 || load.rxBusy>=97) return {Route::local,"congested"};
        if(local.samples<4 || mixed.samples<4) return {Route::local,"cold"};
        const double margin=std::max(15.,local.median*.05);
        if(transfer.median+worker.median>=local.median || stall.upper>local.median*.25)
            return {Route::local,"bridge-or-stall"};
        enabled=mixed.upper<local.upper+margin && mixedTail.median<=localTail.median+margin &&
                local.median-mixed.median>margin*(enabled?.4:1.);
        return enabled?Decision{Route::remote,"overlap"}:Decision{Route::local,"cost"};
    }
};
// In-process runtime for the offline callback path. Never takes external DDIs,
// driver handles or vendor GPU addresses as input.
Status record12(Inbox& inbox,const Frame& description);
void verifyCallbacks();
}
