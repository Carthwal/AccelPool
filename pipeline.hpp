#pragma once
#include "workloads.hpp"
#include <iomanip>
#include <sstream>

namespace pool {
struct ThreePass {
    Kernel filter;
    Buffer scratch;
    Batch first,second,last;
    ThreePass(Gpu& gpu,Work work) : filter(gpu,work),
        scratch(gpu.buffer(work.bytes(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)),
        first(gpu,[&](List* cmd){ filter.dispatch(cmd,work); }),
        second(gpu,[&](List* cmd){ filter.dispatch(cmd,work,filter.output,scratch); }),
        last(gpu,[&](List* cmd){ filter.dispatch(cmd,work,scratch,filter.output); }) {}
    void submit() const {
        // Each submission finishes in COMMON through D3D12 buffer decay.
        first.submit();
        second.submit();
        last.submit();
    }
    double us() const { return first.us()+second.us()+last.us(); }
};

// Distinct lists for each crossing allow all the waits to stay GPU-side.
struct Crossing {
    Transfer input,output;
    Crossing(Link& out,Link& back,const Buffer& src,const Buffer& dst,Kernel& remote,size_t bytes)
        : input(out,src,remote.input,bytes),output(back,remote.output,dst,bytes) {}
    void begin(const Batch* parallelDraw=nullptr) {
        input.send.submit();
        input.link.handoff();
        if (parallelDraw) parallelDraw->submit();
        input.receive.submit();
    }
    void end() {
        output.send.submit();
        output.link.handoff();
        output.receive.submit();
    }
};

inline std::string pipeline(Link& out,Link& back,unsigned blocks,std::ostream& csv) {
    Gpu& gtx=out.from;
    Gpu& rx=out.to;
    constexpr Work work{Kind::blur,256,144};
    constexpr UINT cycles=4096;
    constexpr unsigned warmup=12;
    constexpr std::array names{"GTX","RX-each","RX-chain","Adaptive"};
    Graph graph;
    auto draw=graph.add({Kind::draw,{},{1},true});
    std::array<size_t,3> jobs{
        graph.add({Kind::blur,{2},{3},true}),graph.add({Kind::blur,{3},{4},true}),
        graph.add({Kind::blur,{4},{5},true})};
    graph.add({Kind::consume,{1,5},{2},true});
    if (!graph.canGroup(jobs,draw)) throw std::logic_error("unsafe filter chain");

    std::cout<<"Preparing three filters and CPU reference images..."<<std::endl;
    Raster raster(gtx);
    ThreePass local(gtx,work),remote(rx,work);
    auto& src=local.filter.input;
    auto& dst=local.filter.output;
    Crossing initial(out,back,src,dst,remote.filter,work.bytes());
    Crossing middle(out,back,dst,dst,remote.filter,work.bytes());
    Crossing finalPass(out,back,dst,dst,remote.filter,work.bytes());
    Batch again(rx,[&](List* cmd){ remote.filter.dispatch(cmd,work); });
    Batch finish(rx,[&](List* cmd){ remote.filter.dispatch(cmd,work); });
    Batch even(gtx,[&](List* cmd){ raster.draw(cmd,cycles,101); });
    Batch odd(gtx,[&](List* cmd){ raster.draw(cmd,cycles,5423); });
    Batch history(gtx,[&](List* cmd){ raster.history(cmd,src,work.w,work.h); });
    auto checkSrc=gtx.buffer(work.bytes(),D3D12_HEAP_TYPE_READBACK);
    auto checkDst=gtx.buffer(work.bytes(),D3D12_HEAP_TYPE_READBACK);
    Copy imageRead(gtx,src,checkSrc,work.bytes()),resultRead(gtx,dst,checkDst,work.bytes());
    std::vector<UINT> checked(work.count());
    std::array<std::vector<UINT>,2> images,expected;
    for (UINT k=0;k<2;++k) {
        auto& image=images[k];
        image.resize(work.count());
        for (UINT p=0;p<work.count();++p)
            image[p]=noise(p%work.w+(p/work.w)*width+(k ? 5423u : 101u),cycles)&255;
        expected[k]=image;
        for (unsigned pass=0;pass<3;++pass) expected[k]=reference(work,expected[k]);
    }
    even.submit();
    history.submit();
    imageRead.submit();
    gtx.finish();
    read(checkSrc,checked.data(),work.bytes());
    if (checked!=images[0]) throw std::runtime_error("history initialization failed");
    Scheduler scheduler;
    unsigned offloads=0;
    std::array<std::vector<double>,4> times;
    csv<<"phase,block,position,trial,route,reason,crossings,payload_bytes,draw_gpu_us,filters_gpu_us,wall_us,gtx_budget_bytes,rx_budget_bytes,verification\n";
    for(unsigned block=0;block<blocks+warmup;++block) {
        const bool warm=block<warmup;
        auto gm=gtx.memory(),rm=rx.memory();
        if (!gtx.room(0) || !rx.room(0)) throw std::runtime_error("insufficient budget for paired test");
        for(unsigned position=0;position<4;++position) {
            Trial trial=order(block,position);
            const unsigned index=static_cast<unsigned>(trial);
            const unsigned k=position%2;
            auto& render=k ? even : odd;
            const auto start=Clock::now();
            Decision decision=trial==Trial::adaptive ?
                scheduler.choose(graph,jobs.back(),draw,true,true) :
                Decision{trial==Trial::gtx ? Route::local : Route::remote,"control"};
            const bool useRx=decision.route==Route::remote;
            if (!useRx) {
                render.submit();
                local.submit();
            } else if (trial==Trial::repeated) {
                initial.begin(&render);
                remote.first.submit();
                initial.end();
                middle.begin();
                again.submit();
                middle.end();
                finalPass.begin();
                finish.submit();
                finalPass.end();
            } else {
                initial.begin(&render);
                remote.submit();
                initial.end();
            }
            gtx.finish();
            const double wall=elapsed(start);
            resultRead.submit();
            history.submit();
            imageRead.submit();
            gtx.finish();
            read(checkDst,checked.data(),work.bytes());
            if (checked!=expected[k]) throw std::runtime_error("three-pass result mismatch");
            read(checkSrc,checked.data(),work.bytes());
            if (checked!=images[1-k]) throw std::runtime_error("render mismatch");
            const double filters=!useRx ? local.us() : trial==Trial::repeated ?
                remote.first.us()+again.us()+finish.us() : remote.us();
            const unsigned crossings=!useRx ? 0 : trial==Trial::repeated ? 6 : 2;
            // Paired controls refresh both estimates equally, even after a route change.
            if (trial==Trial::gtx || trial==Trial::resident) scheduler.observe(decision.route,wall);
            if (!warm) {
                times[index].push_back(wall);
                if (trial==Trial::adaptive && useRx) ++offloads;
            }
            csv<<(warm?"warmup":"measure")<<','<<(warm?block:block-warmup)<<','<<position<<','
               <<names[index]<<','<<(useRx?"RX":"GTX")<<','<<decision.reason<<','<<crossings<<','
               <<crossings*work.bytes()<<','<<render.us()<<','<<filters<<','<<wall<<','
               <<gm.Budget<<','<<rm.Budget<<",pass\n";
        }
        if (!warm && ((block-warmup+1)%100==0 || block+1==blocks+warmup)) {
            csv.flush();
            std::cout<<"Verified "<<block-warmup+1<<" / "<<blocks<<" blocks"<<std::endl;
        }
    }
    std::ostringstream summary;
    summary<<std::fixed<<std::setprecision(3)
           <<"Three bilateral passes, 256 x 144, "<<blocks<<" measurements per route\n"
           <<"Route          Median ms     P95 ms     P99 ms\n";
    for (size_t i=0;i<names.size();++i) {
        auto& v=times[i];
        std::sort(v.begin(),v.end());
        summary<<std::left<<std::setw(14)<<names[i]<<std::right<<std::setw(10)
               <<(v[(blocks-1)/2]+v[blocks/2])/2000.0<<std::setw(11)<<v[(blocks*95+99)/100-1]/1000
               <<std::setw(11)<<v[(blocks*99+99)/100-1]/1000<<'\n';
    }
    summary<<"Adaptive chose RX on "<<offloads<<" of "<<blocks<<" frames.\n"
           <<"RX-each transfers 864 KiB per frame. RX-chain transfers 288 KiB.\n"
           <<"All outputs verified. These are synthetic times, not game FPS.\n";
    return summary.str();
}
}
