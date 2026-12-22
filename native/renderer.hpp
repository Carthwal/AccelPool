#pragma once
#include "display.hpp"
#include <memory>

namespace pool::native {
inline UINT64 completed(Gpu& g) {
    const auto v=g.done->GetCompletedValue();
    if(v==UINT64_MAX) {
        DX(g.dev->GetDeviceRemovedReason());
        throw std::runtime_error("fence invalidated");
    }
    return v;
}
inline void await(Gpu& g,UINT64 ticket) {
    if(completed(g)>=ticket) return;
    DX(g.done->SetEventOnCompletion(ticket,g.wake.value));
    if(WaitForSingleObject(g.wake.value,10000)!=WAIT_OBJECT_0 || completed(g)<ticket)
        throw std::runtime_error("GPU completion timeout");
}
inline void drain(Gpu& g) noexcept {
    try { g.finish(); }
    catch(const std::exception& e) {
        auto hr=g.dev->GetDeviceRemovedReason();
        std::cerr<<"drain: "<<e.what()<<" removal=0x"<<std::hex<<hr<<std::dec<<std::endl;
        // Never free allocations under a still-live queue after a failed drain.
        if(SUCCEEDED(hr)) std::_Exit(3);
    }
}
inline std::array<UINT64,2> ticks(const Batch& batch) {
    std::array<UINT64,2> t{};
    read(batch.stamps,t.data(),sizeof t);
    if(t[1]<t[0]) throw std::runtime_error("invalid timestamps");
    return t;
}
inline double delta(Gpu& g,UINT64 a,UINT64 b) {
    if(b<a) throw std::runtime_error("out of order timestamp");
    return double(b-a)*1e6/double(g.hz);
}
struct Sample {
    Frame frame;
    Decision decision{Route::local,"default"};
    UINT64 endTick=0,startTick=0;
    unsigned pending=0;
    double draw=0,work=0,send=0,receive=0,gap=0,compose=0,interval=0,hostWait=0;
    bool ready=false;
};
struct Resources {
    Buffer energy,map;
    std::unique_ptr<Batch> work;
    explicit Resources(Gpu& g):energy(writable(g,tile)),map(writable(g,tile)) {}
};
struct Remote {
    Resources scratch;
    Link link;
    Buffer received;
    Transfer transfer;
    Remote(Gpu& g,Gpu& rx):scratch(rx),link(rx,g,tile.bytes()),received(g.buffer(tile.bytes())),
        transfer(link,scratch.map,received,tile.bytes()) {}
};
struct Slot {
    Resources local;
    Buffer color,output;
    std::unique_ptr<Remote> remote;
    std::unique_ptr<Batch> draw,compose,copy;
    UINT64 ticket=0;
    Sample sample{};
    explicit Slot(Gpu& g):local(g),color(writable(g,scene)) {}
};
template<class F> void record(std::unique_ptr<Batch>& batch,Gpu& g,F fn) {
    if(batch && &batch->gpu==&g) batch->rerecord(fn);
    else batch=std::make_unique<Batch>(g,fn);
}
class Renderer {
    Gpu& g;
    const std::vector<UINT> table;
    const UINT64 version;
    Worker local;
    Raster raster;
    Program compose;
    std::unique_ptr<Raster11> on11;
    std::unique_ptr<Worker> worker;
    std::array<std::unique_ptr<Slot>,4> slots;
    const unsigned depth;
    unsigned head=0,count=0;
    static const std::vector<UINT>& checked(const std::vector<UINT>& data) {
        if(data.size()!=1024) throw std::invalid_argument("expected 1024 packed lights");
        return data;
    }
public:
    Renderer(Gpu& primary,unsigned lookahead,bool d11,const std::vector<UINT>& lights=lightTable(),
             UINT64 generation=1):g(primary),table(checked(lights)),version(generation),local(primary,table),raster(g,d11),
        compose(g,"compose"),depth(lookahead) {
        if(!version || depth<2 || depth>slots.size()) throw std::invalid_argument("bad generation or lookahead");
        if(d11) on11=std::make_unique<Raster11>(g,raster);
        for(unsigned i=0;i<depth;++i) slots[i]=std::make_unique<Slot>(g);
    }
    ~Renderer() { if(worker) drain(worker->gpu); drain(g); }
    void attach(Gpu& rx) {
        if(count || worker || &rx==&g) throw std::logic_error("invalid worker attachment");
        if(!rx.room(8ull<<20)) throw std::runtime_error("RX budget too low");
        auto programs=std::make_unique<Worker>(rx,table);
        std::array<std::unique_ptr<Remote>,4> storage;
        for(unsigned i=0;i<depth;++i) storage[i]=std::make_unique<Remote>(g,rx);
        for(unsigned i=0;i<depth;++i) slots[i]->remote=std::move(storage[i]);
        worker=std::move(programs);
    }
    bool full() const { return count==depth; }
    bool empty() const { return !count; }
    void check11() const { if(on11) on11->check(); }
    Load load(double busy) const {
        Load info{bool(worker),false,0,depth,busy};
        if(!worker) return info;
        info.room=worker->gpu.room(0) && g.room(0);
        for(unsigned i=0;i<count;++i) {
            const auto& slot=*slots[(head+i)%depth];
            if(slot.sample.decision.route==Route::remote) {
                auto& link=slot.remote->link;
                auto value=link.signal->GetCompletedValue();
                if(value==UINT64_MAX) throw std::runtime_error("RX shared fence invalidated");
                if(value<link.value) ++info.pending;
            }
        }
        return info;
    }
    // A cooperating client may record its own GTX scene into the supplied
    // buffer. The callback must fill every pixel, retain its resources until
    // retirement and leave the list open. The worker sees only the light table.
    using SceneRecorder=void (*)(List*,ID3D12Resource*,const Frame&,void*);
    void issue(const Frame& f,Decision choice,const Buffer& output,Display* display,
               SceneRecorder client=nullptr,void* context=nullptr) {
        if(full() || validate(f,version)!=Status::ok || !output || (on11 && client))
            throw std::logic_error("invalid submission or no free slot");
        const auto desc=output->GetDesc();
        D3D12_HEAP_PROPERTIES hp{};
        ComPtr<ID3D12Device> owner;
        DX(output->GetDevice(IID_PPV_ARGS(&owner)));
        DX(output->GetHeapProperties(&hp,nullptr));
        if(owner.Get()!=g.dev.Get() || desc.Dimension!=D3D12_RESOURCE_DIMENSION_BUFFER ||
           desc.Width!=scene.bytes() || (hp.Type!=D3D12_HEAP_TYPE_DEFAULT && hp.Type!=D3D12_HEAP_TYPE_READBACK))
            throw std::invalid_argument("expected GTX RGBA8 output buffer");
        for(unsigned i=0;i<count;++i)
            if(slots[(head+i)%depth]->output.Get()==output.Get())
                throw std::logic_error("output still in flight");
        if(display) display->beginFrame();
        auto& s=*slots[(head+count)%depth];
        auto pressure=load(-1);
        if(choice.route==Route::remote && (!pressure.room || !independent(f)))
            choice={Route::local,"fallback"};
        s.sample={f,choice,0,0,pressure.pending};
        s.output=output;
        const bool mixed=choice.route==Route::remote;
        auto& w=mixed?*worker:local;
        auto& scratch=mixed?s.remote->scratch:s.local;
        auto& map=mixed?s.remote->received:s.local.map;
        record(scratch.work,w.gpu,[&](List* cmd) {
            w.lights.run(cmd,f,tile,w.table,scratch.energy);
            transition(cmd,scratch.energy.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            w.resolve.run(cmd,f,tile,scratch.energy,scratch.map);
        });
        record(s.draw,g,[&](List* cmd) {
            if(client) { client(cmd,s.color.Get(),f,context); return; }
            if(!on11) raster.draw(cmd,f.drawIterations,57+f.sequence);
            raster.history(cmd,s.color,width,height,on11?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_RENDER_TARGET);
        });
        record(s.compose,g,[&](List* cmd) { compose.run(cmd,f,scene,map,s.color); });
        record(s.copy,g,[&](List* cmd) {
            cmd->CopyBufferRegion(output.Get(),0,s.color.Get(),0,scene.bytes());
            if(display) display->copy(cmd,s.color);
        });
        if(mixed) {
            scratch.work->submit();
            s.remote->transfer.send.submit();
            s.remote->link.publish();
        }
        if(on11) on11->draw(f);
        s.draw->submit();
        if(on11) on11->release();
        if(mixed) {
            auto& link=s.remote->link;
            s.sample.ready=link.signal->GetCompletedValue()>=link.value;
            link.consume(link.value);
            s.remote->transfer.receive.submit();
        } else scratch.work->submit();
        s.compose->submit();
        s.copy->submit();
        if(display) display->present();
        s.ticket=++g.serial;
        DX(g.queue->Signal(g.done.Get(),s.ticket));
        ++count;
    }
    Sample retire() {
        if(empty()) throw std::logic_error("no pending frames");
        auto& s=*slots[head];
        auto start=Clock::now();
        await(g,s.ticket);
        auto result=s.sample;
        result.hostWait=elapsed(start);
        result.draw=s.draw->us();
        result.work=(result.decision.route==Route::remote?s.remote->scratch:s.local).work->us();
        result.compose=s.compose->us();
        result.endTick=ticks(*s.copy)[1];
        result.startTick=ticks(*s.draw)[0];
        if(result.decision.route==Route::remote) {
            auto& x=s.remote->transfer;
            result.send=x.send.us();
            result.receive=x.receive.us();
            result.gap=delta(g,ticks(*s.draw)[1],ticks(x.receive)[0]);
        }
        s.output.Reset();
        --count;
        head=(head+1)%depth;
        return result;
    }
};
}
