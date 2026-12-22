#pragma once
#include "workloads.hpp"
#include <ostream>

namespace pool {
inline void frames(Link& out,Link& back,Work work,UINT cycles,std::ostream& log) {
    Gpu& gtx=out.from;
    Gpu& rx=out.to;
    Raster raster(gtx);
    Kernel local(gtx,work),remote(rx,work);
    Batch localJob(gtx,[&](List* cmd){ local.dispatch(cmd,work); });
    Batch remoteJob(rx,[&](List* cmd){ remote.dispatch(cmd,work); });
    Batch even(gtx,[&](List* cmd){ raster.draw(cmd,cycles,101); });
    Batch odd(gtx,[&](List* cmd){ raster.draw(cmd,cycles,5423); });
    Batch history(gtx,[&](List* cmd){ raster.history(cmd,local.input,work.w,work.h); });
    auto readImage=gtx.buffer(work.bytes(),D3D12_HEAP_TYPE_READBACK);
    auto readOutput=gtx.buffer(work.bytes(),D3D12_HEAP_TYPE_READBACK);
    Copy checkImage(gtx,local.input,readImage,work.bytes());
    Copy checkOutput(gtx,local.output,readOutput,work.bytes());
    std::vector<UINT> checked(work.count());
    Transfer input(out,local.input,remote.input,work.bytes());
    Transfer output(back,remote.output,local.output,work.bytes());
    std::array<std::vector<UINT>,2> images,expected;
    for (UINT k=0;k<2;++k) {
        auto& image=images[k];
        image.resize(work.count());
        for (UINT p=0;p<work.count();++p) {
            UINT xy=p%work.w+(p/work.w)*width;
            image[p]=noise(xy+(k ? 5423u : 101u),cycles)&255;
        }
        expected[k]=reference(work,image);
    }
    even.submit();
    history.submit();
    gtx.finish();
    if(download(gtx,local.input,work.count())!=images[0]) throw std::runtime_error("initial render mismatch");
    Graph graph;
    const auto draw=graph.add({Kind::draw,{}, {1},true});
    const auto job=graph.add({work.kind,{2},{3},true});
    const auto verify=graph.add({Kind::consume,{1,3},{2},true});
    if (!graph.after(verify,job) || !graph.after(verify,draw) || !graph.eligible(job,draw))
        throw std::logic_error("incorrect frame dependencies");
    Scheduler scheduler;
    unsigned choices=0,offloads=0;
    for (unsigned i=0;i<72;++i) {
        const unsigned k=i%2;
        Batch& render=k ? even : odd;
        const bool warm=i<4, calibration=i<28;
        const bool refresh=i==48 || i==49;
        const bool space=rx.room(0);
        auto choice=scheduler.choose(graph,job,draw,true,space);
        if (calibration || refresh) {
            const bool probe=space && ((i%4==1) || (i%4==2));
            choice={probe ? Route::remote : Route::local,warm ? "warmup" : refresh ? "refresh" : "calibration"};
        }
        bool useRx=choice.route==Route::remote;
        if (!calibration && !refresh) { ++choices; if (useRx) ++offloads; }
        auto start=Clock::now();
        if (useRx) {
            input.send.submit();
            out.handoff();
            render.submit();
            input.receive.submit();
            remoteJob.submit();
            output.send.submit();
            back.handoff();
            output.receive.submit();
        } else {
            render.submit();
            localJob.submit();
        }
        gtx.finish();
        const double wall=elapsed(start);
        // Replace history only after the last reader has finished.
        checkOutput.submit();
        history.submit();
        checkImage.submit();
        gtx.finish();
        read(readOutput,checked.data(),work.bytes());
        if (checked!=expected[k]) throw std::runtime_error("compute output mismatch");
        read(readImage,checked.data(),work.bytes());
        if (checked!=images[1-k]) throw std::runtime_error("render output mismatch");
        log<<work.name()<<','<<work.bytes()<<','<<cycles<<','<<i<<','<<choice.reason<<','
           <<(useRx ? "RX" : "GTX")<<','<<scheduler.local.median<<','<<scheduler.remote.median<<','
           <<scheduler.local.upper<<','<<scheduler.remote.upper<<','
           <<render.us()<<','<<(useRx ? remoteJob : localJob).us()<<','
           <<(useRx ? input.send.us() : 0)<<','<<(useRx ? input.receive.us() : 0)<<','
           <<(useRx ? output.send.us() : 0)<<','<<(useRx ? output.receive.us() : 0)<<','<<wall<<",pass\n";
        if (!warm) scheduler.observe(choice.route,wall);
    }
    log.flush();
    std::cout<<work.name()<<" bytes="<<work.bytes()<<" draw_cycles="<<cycles<<" RX_choices="<<offloads<<'/'<<choices
             <<" final_local_median_us="<<scheduler.local.median<<" final_remote_median_us="<<scheduler.remote.median<<std::endl;
}
}
