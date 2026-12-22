#pragma once
#include "workloads.hpp"
#include <memory>
#include <sstream>
#include <iomanip>

namespace pool::split {
constexpr Work tile{Kind::blur,128,128};
constexpr Work frame{Kind::consume,width,height};
constexpr UINT layers=64,depth=3,drawCost=4096,drawSeed=57,blockFrames=24;
constexpr UINT seed(UINT i) { return (i%6+1)*73241u; }

struct Reference {
    std::vector<UINT> table,base;
    std::array<std::vector<UINT>,6> filtered;
    Reference() : table(tile.count()*layers),base(tile.count()) {
        for(UINT i=0;i<table.size();++i) table[i]=noise(i+511,2);
        for(UINT i=0;i<base.size();++i) base[i]=noise(i+drawSeed,drawCost)&255;
        for(UINT j=0;j<filtered.size();++j) {
            std::vector<UINT> field(tile.count());
            for(UINT p=0;p<field.size();++p) {
                UINT v=p+seed(j);
                for(UINT layer=0;layer<layers;++layer) v=noise(v+table[p+layer*tile.count()],1);
                field[p]=v&255;
            }
            filtered[j]=reference(tile,field);
        }
    }
    void verify(UINT i,const std::vector<UINT>& data) const {
        const auto& wanted=filtered[i%6];
        if(!std::equal(wanted.begin(),wanted.end(),data.begin()))
            throw std::runtime_error("auxiliary result mismatch or stale frame");
        for(UINT p=0;p<base.size();++p) {
            UINT at=(p%width)%128+128*((p/width)%128);
            if(data[p+base.size()]!=((base[p]*3+wanted[at]+2)>>2))
                throw std::runtime_error("GTX composite mismatch");
        }
    }
};

struct Programs {
    ComputeProgram field,filter,compose;
    Programs(Gpu& primary,Gpu& worker) : field(worker,"field"),filter(worker,"bilateral"),compose(primary,"composite") {}
};
struct Slot {
    Buffer generated,filtered,received;
    std::unique_ptr<Link> bridge;
    std::unique_ptr<Transfer> crossing;
    std::array<std::unique_ptr<Batch>,2> field;
    Batch post,composite,check;
    UINT64 ticket=0;
    UINT job=UINT_MAX;
    Slot(Gpu& gtx,Gpu& worker,Programs& programs,UINT id,const Buffer& table,const Buffer& scene,const Buffer& readback)
        : generated(worker.buffer(tile.bytes(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)),
          filtered(worker.buffer(tile.bytes(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)),
          received(&worker==&gtx?filtered:gtx.buffer(tile.bytes())),
          post(worker,[&](List* cmd){ programs.filter.run(cmd,tile,generated,filtered,radius,0); }),
          composite(gtx,[&](List* cmd){ programs.compose.run(cmd,frame,received,scene,0,0); }),
          check(gtx,[&](List* cmd){
              cmd->CopyBufferRegion(readback.Get(),0,received.Get(),0,tile.bytes());
              cmd->CopyBufferRegion(readback.Get(),tile.bytes(),scene.Get(),0,tile.bytes());
          }) {
        if(&worker!=&gtx) {
            bridge=std::make_unique<Link>(worker,gtx,tile.bytes());
            crossing=std::make_unique<Transfer>(*bridge,filtered,received,tile.bytes());
        }
        for(UINT k=0;k<2;++k)
            field[k]=std::make_unique<Batch>(worker,[&](List* cmd){
                programs.field.run(cmd,tile,table,generated,layers,seed(id+k*depth));
            });
    }
    void produce(UINT index) {
        if(job!=UINT_MAX) throw std::logic_error("slot still in flight");
        job=index;
        field[(job/depth)%2]->submit();
        post.submit();
        if(bridge) {
            crossing->send.submit();
            ticket=bridge->publish();
        }
    }
    bool ready() const {
        if(!bridge) return false;
        auto value=bridge->signal->GetCompletedValue();
        if(value==UINT64_MAX) throw std::runtime_error("RX fence invalidated");
        return value>=ticket;
    }
    void consume(UINT index) {
        if(job!=index) throw std::logic_error("slot sequence mismatch");
        if(bridge) {
            bridge->consume(ticket);
            crossing->receive.submit();
        }
        composite.submit();
        check.submit();
    }
};

// The renderer owns all bindings. The worker never sees a foreign command
// list or address. Only independent passes may run before the current draw.
class Executor {
    Gpu &gtx,&worker;
    bool mixed;
    Programs programs;
    Raster raster;
    Buffer table,scene,readback;
    Batch draw;
    std::array<std::unique_ptr<Slot>,depth> slots;
    std::vector<UINT> data;
public:
    Executor(Gpu& primary,Gpu& aux,const Reference& ref)
        : gtx(primary),worker(aux),mixed(&primary!=&aux),programs(primary,aux),raster(gtx),
          table(worker.buffer(tile.bytes()*layers)),
          scene(gtx.buffer(frame.bytes(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)),
          readback(gtx.buffer(tile.bytes()*2,D3D12_HEAP_TYPE_READBACK)),
          draw(gtx,[&](List* cmd) {
              raster.draw(cmd,drawCost,drawSeed);
              raster.history(cmd,scene,width,height);
          }),data(tile.count()*2) {
        upload(worker,table,ref.table);
        Graph graph;
        auto render=graph.add({Kind::draw,{},{1},true});
        std::array chain{graph.add({Kind::compute,{2},{3},true}),graph.add({Kind::blur,{3},{4},true})};
        auto join=graph.add({Kind::consume,{1,4},{1},true});
        if(!graph.canGroup(chain,render) || !graph.after(join,render) || !graph.after(join,chain.back()))
            throw std::logic_error("invalid composition graph");
        for(UINT i=0;i<depth;++i) slots[i]=std::make_unique<Slot>(gtx,worker,programs,i,table,scene,readback);
    }
    double block(const Reference& ref,UINT number,std::ostream& log,UINT& readyCount) {
        if(!gtx.room(0) || !worker.room(0)) throw std::runtime_error("insufficient memory budget");
        const auto start=Clock::now();
        try {
            if(mixed) for(UINT i=0;i<depth;++i) slots[i]->produce(i);
            for(UINT i=0;i<blockFrames;++i) {
                auto& slot=*slots[i%depth];
                const bool ready=slot.ready();
                const auto begin=Clock::now();
                draw.submit();
                if(!mixed) slot.produce(i);
                slot.consume(i);
                gtx.finish();
                const double wall=elapsed(begin);
                read(readback,data.data(),tile.bytes()*2);
                ref.verify(i,data);
                if(number) {
                    if(ready) ++readyCount;
                    log<<number<<','<<(mixed?"GTX+RX":"GTX")<<','<<i<<','<<i%depth<<','<<ready<<','
                       <<draw.us()<<','<<slot.field[(i/depth)%2]->us()<<','<<slot.post.us()<<','
                       <<slot.composite.us()<<','<<wall<<",pass\n";
                }
                slot.job=UINT_MAX;
                if(mixed && i+depth<blockFrames) slot.produce(i+depth);
            }
        } catch(...) {
            if(mixed) worker.finish();
            gtx.finish();
            throw;
        }
        return elapsed(start);
    }
};

inline std::string measure(Gpu& gtx,Gpu& rx,std::ostream& log,std::ostream& blocks) {
    std::cout<<"D3D12 cooperative test: GTX draw and composite, RX compute, filter and 4 MiB table."<<std::endl;
    Reference ref;
    Executor local(gtx,gtx,ref),mixed(gtx,rx,ref);
    log<<"block,route,frame,slot,ready_before_draw,draw_gpu_us,field_gpu_us,filter_gpu_us,composite_gpu_us,consumer_us,verification\n";
    blocks<<"block,route,frames,elapsed_us\n";
    UINT ready=0;
    std::array<double,2> time{};
    constexpr UINT pairs=12;
    for(UINT block=0;block<=pairs;++block) {
        for(UINT k=0;k<2;++k) {
            const UINT index=(block+k)%2;
            auto& executor=index?mixed:local;
            const double duration=executor.block(ref,block,log,ready);
            if(block) {
                time[index]+=duration;
                blocks<<block<<','<<(index?"GTX+RX":"GTX")<<','<<blockFrames<<','<<duration<<'\n';
            }
        }
    }
    constexpr UINT count=pairs*blockFrames;
    std::ostringstream result;
    result<<std::fixed<<std::setprecision(3)
          <<"Owned D3D12 workload, "<<count<<" measured frames per route\n"
          <<"GTX only: "<<time[0]/count/1000<<" ms/frame\n"
          <<"GTX + RX: "<<time[1]/count/1000<<" ms/frame\n"
          <<"RX results ready before GTX draw: "<<ready<<" / "<<count<<"\n"
          <<"Throughput change: "<<(time[0]/time[1]-1)*100<<"%\n"
          <<"Timing includes queue fill, drain and verification. No game was measured.\n";
    return result.str();
}
}
