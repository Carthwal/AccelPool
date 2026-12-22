#pragma once
#include "renderer.hpp"

namespace pool::native {
// Single owner, ordered with the renderer's submission thread. Each logical
// page owns independent storage, so releasing a page releases its allocation.
class PageStore {
public:
    static constexpr size_t bytes=64*1024,capacity=16,limit=4;
    enum class Result { complete, pending, busy, pressure, missing };
    struct State {
        UINT64 version=0,backed=0;
        bool primary=false,secondary=false,pending=false;
        bool dirty() const { return version!=backed; }
    };
private:
    struct Flight {
        Gpu& destination;
        Buffer target;
        Link link;
        Transfer copy;
        UINT64 version,ticket=0;
        bool prefetch,cancelled=false;
        Flight(Gpu& a,Gpu& b,const Buffer& source,UINT64 generation,bool restore)
          : destination(b),target(b.buffer(bytes)),link(a,b,bytes),copy(link,source,target,bytes),
            version(generation),prefetch(restore) {}
        void issue() {
            copy.send.submit();
            link.handoff();
            copy.receive.submit();
            ticket=++destination.serial;
            DX(destination.queue->Signal(destination.done.Get(),ticket));
        }
    };
    struct Page {
        Buffer hot,cold;
        UINT64 version=0,backed=0,lastAccess=0;
        std::unique_ptr<Flight> flight;
    };
    Gpu &gtx,&rx;
    std::array<Page,capacity> pages;
    size_t pending=0;
    UINT64 clock=0;
    Result move(Page& p,bool prefetch) {
        if(p.flight || pending>=limit) return Result::busy;
        auto& target=prefetch?gtx:rx;
        if(!target.room(bytes*2)) return Result::pressure;
        auto& src=prefetch?p.cold:p.hot;
        if(!src || (prefetch && p.version!=p.backed)) return Result::missing;
        p.flight=std::make_unique<Flight>(prefetch?rx:gtx,target,src,p.version,prefetch);
        ++pending;
        p.flight->issue();
        return Result::pending;
    }
public:
    PageStore(Gpu& primary,Gpu& worker):gtx(primary),rx(worker) {}
    ~PageStore() { if(pending) { drain(gtx); drain(rx); } }
    State state(size_t id) const {
        auto& p=pages.at(id);
        return {p.version,p.backed,bool(p.hot),bool(p.cold),bool(p.flight)};
    }
    Result write(size_t id,const std::vector<UINT>& words) {
        auto& p=pages.at(id);
        if(words.size()!=bytes/4) throw std::invalid_argument("full page required");
        if(p.flight) return Result::busy;
        if(!gtx.room(bytes*2)) return Result::pressure;
        auto fresh=gtx.buffer(bytes);
        upload(gtx,fresh,words);
        p.hot=std::move(fresh);
        p.lastAccess=++clock;
        ++p.version;
        return Result::complete;
    }
    Result evict(size_t id) {
        auto& p=pages.at(id);
        if(p.flight) return Result::busy;
        if(!p.version) return Result::missing;
        if(p.backed==p.version && p.cold) {
            p.hot.Reset();
            return Result::complete;
        }
        return move(p,false);
    }
    Result prefetch(size_t id) {
        auto& p=pages.at(id);
        if(p.flight) return Result::busy;
        p.lastAccess=++clock;
        return p.hot?Result::complete:move(p,true);
    }
    bool cancel(size_t id) {
        auto& p=pages.at(id);
        if(!p.flight) return false;
        p.flight->cancelled=true;
        return true;
    }
    bool retire(size_t id,bool wait=false) {
        auto& p=pages.at(id);
        if(!p.flight) return true;
        auto& f=*p.flight;
        if(!f.ticket) throw std::logic_error("migration submission failed");
        if(wait) await(f.destination,f.ticket);
        else if(completed(f.destination)<f.ticket) return false;
        if(p.version!=f.version) throw std::logic_error("stale page completion");
        if(!f.cancelled) {
            if(f.prefetch) p.hot=std::move(f.target);
            else {
                p.cold=std::move(f.target);
                p.backed=f.version;
                p.hot.Reset();
            }
        }
        --pending;
        p.flight.reset();
        return true;
    }
    // Reclaim at most one page per call. Never discard the only valid copy.
    Result trim(UINT64 reserve=0) {
        if(!rx.room(0)) {
            for(auto& p:pages) if(!p.flight && p.hot && p.cold) {
                p.cold.Reset();
                p.backed=0;
                return Result::complete;
            }
            return Result::pressure;
        }
        if(gtx.room(reserve)) return Result::complete;
        size_t victim=capacity;
        for(size_t i=0;i<capacity;++i) {
            auto& p=pages[i];
            if(p.hot && !p.flight && (victim==capacity || p.lastAccess<pages[victim].lastAccess)) victim=i;
        }
        return victim==capacity?Result::pressure:evict(victim);
    }
    std::vector<UINT> readPage(size_t id,bool backing=false) {
        auto& p=pages.at(id);
        const auto& src=backing?p.cold:p.hot;
        if(p.flight || !src || (backing && p.version!=p.backed)) throw std::logic_error("page unavailable");
        p.lastAccess=++clock;
        return download(backing?rx:gtx,src,bytes/4);
    }
};
}
