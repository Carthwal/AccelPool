#include "renderer.hpp"
#include "utilization.hpp"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <string_view>

namespace fs=std::filesystem;
namespace pool::native {
struct Options {
    unsigned depth=3,frames=32,blocks=12;
    bool debug=false,present=false,on11=false,local=false,recoveryTest=false;
    UINT iterations=1024,lights=512;
};
struct Stats {
    std::vector<double> intervals;
    double wall=0;
    unsigned remote=0;
    void print(std::ostream& out,const char* label) {
        if(intervals.empty()) return;
        std::sort(intervals.begin(),intervals.end());
        auto pct=[&](size_t p) { return intervals[(intervals.size()*p+99)/100-1]/1000; };
        auto slow=(intervals.size()+99)/100;
        auto tail=std::accumulate(intervals.end()-slow,intervals.end(),0.);
        out<<std::fixed<<std::setprecision(3)<<label<<" frames="<<intervals.size()<<" rx_frames="<<remote
           <<" wall_fps="<<double(intervals.size())*1e6/wall
           <<" gpu_interval_1pct_low="<<double(slow)*1e6/tail<<" p50_ms="<<pct(50)
           <<" p95_ms="<<pct(95)<<" p99_ms="<<pct(99)<<'\n';
    }
};
struct Removed:std::runtime_error { using std::runtime_error::runtime_error; };
void run(const fs::path& dir,Options opt) {
    if(!fs::create_directory(dir)) throw std::runtime_error("use a fresh output directory");
    std::ofstream raw(dir/"frames.csv"),blocks(dir/"blocks.csv"),report(dir/"summary.txt");
    for(auto* stream:{&raw,&blocks,&report}) stream->exceptions(std::ios::failbit|std::ios::badbit);
    raw<<"block,mode,frame,route,reason,pending_rx,ready_after_draw_submit,draw_us,lighting_us,send_us,receive_us,gtx_join_gap_us,compose_us,interval_us,host_retire_us,verified_pixels\n";
    blocks<<"block,mode,frames,rx_frames,wall_us,gtx_engine_pct,rx_engine_pct,gtx_usage,gtx_budget,rx_usage,rx_budget\n";
    raw<<std::setprecision(10);
    blocks<<std::setprecision(10);
    Gpu g(0x10de,L"1660 SUPER");
    std::unique_ptr<Gpu> rx;
    try {
        if(!g.room(scene.bytes()*(opt.frames+opt.depth+2))) throw std::runtime_error("GTX budget too low");
        Reference reference(opt.frames,opt.iterations,opt.lights);
        std::vector<Buffer> outputs;
        for(UINT i=0;i<opt.frames;++i) outputs.push_back(g.buffer(scene.bytes(),D3D12_HEAP_TYPE_READBACK));
        std::vector<UINT> pixels(scene.count());
        std::unique_ptr<Display> display;
        if(opt.present) display=std::make_unique<Display>(g);
        Renderer renderer(g,opt.depth,opt.on11);
        if(!opt.local) {
            try {
                rx=std::make_unique<Gpu>(0x1002,L"RX 580",D3D12_COMMAND_LIST_TYPE_COMPUTE);
                renderer.attach(*rx);
            } catch(const std::exception& e) {
                std::cerr<<"worker disabled: "<<e.what()<<'\n';
                report<<"worker disabled: "<<e.what()<<'\n';
                rx.reset();
            }
        }
        report<<"Owned synthetic rendering only. depth="<<opt.depth<<" lights="<<opt.lights
              <<" iterations="<<opt.iterations<<" present="<<opt.present<<" D3D11="<<opt.on11
              <<" debug="<<opt.debug<<" input_latency=unmeasured\n";
        Policy policy;
        Utilization util;
        std::array<Stats,3> results;
        constexpr std::array names{"gtx","mixed","adaptive"};
        Inbox inbox(1);
        std::vector<Sample> samples;
        samples.reserve(opt.frames);
        for(unsigned block=0;block<=opt.blocks;++block) {
            const unsigned modes=rx?3:1;
            for(unsigned pos=0;pos<modes;++pos) {
                unsigned mode=(pos+block)%modes;
                auto label=names[mode];
                samples.clear();
                const auto busy=rx?util.busy(*rx):-1;
                util.sample();
                const auto start=Clock::now();
                for(UINT first=0;first<opt.frames;first+=opt.depth) {
                    auto limit=std::min(first+opt.depth,opt.frames);
                    for(UINT i=first;i<limit;++i) {
                        Frame description{i,opt.iterations,opt.lights};
                        if(record12(inbox,description)!=Status::ok)
                            throw std::logic_error("rejected benchmark frame");
                    }
                    while(auto job=inbox.pop()) {
                        if(renderer.full()) samples.push_back(renderer.retire());
                        auto choice=mode==2?policy.choose(*job,renderer.load(busy)):
                            Decision{mode==1?Route::remote:Route::local,"control"};
                        renderer.issue(*job,choice,outputs[job->sequence],display.get());
                    }
                }
                while(!renderer.empty()) samples.push_back(renderer.retire());
                const double wall=elapsed(start);
                util.sample();
                auto gm=g.memory(),rm=rx?rx->memory():DXGI_QUERY_VIDEO_MEMORY_INFO{};
                unsigned offloaded=0;
                std::vector<double> intervals;
                for(UINT i=0;i<opt.frames;++i) {
                    auto& s=samples.at(i);
                    if(s.frame.sequence!=i) throw std::logic_error("out of order completion");
                    read(outputs[i],pixels.data(),scene.bytes());
                    reference.verify(i,pixels);
                    bool mixed=s.decision.route==Route::remote;
                    if(mixed) ++offloaded;
                    s.interval=delta(g,i?samples[i-1].endTick:s.startTick,s.endTick);
                    intervals.push_back(s.interval);
                    raw<<block<<','<<label<<','<<i<<','<<(mixed?"RX":"GTX")<<','<<s.decision.reason<<','
                       <<s.pending<<','<<s.ready<<','<<s.draw<<','<<s.work<<','<<s.send<<','<<s.receive<<','
                       <<s.gap<<','<<s.compose<<','<<s.interval<<','<<s.hostWait<<','<<pixels.size()<<'\n';
                    if(mixed) {
                        policy.transfer.update(s.send+s.receive);
                        policy.worker.update(s.work);
                        policy.stall.update(s.gap);
                    }
                }
                blocks<<block<<','<<label<<','<<opt.frames<<','<<offloaded<<','<<wall<<','<<util.busy(g)
                      <<','<<(rx?util.busy(*rx):-1)<<','<<gm.CurrentUsage<<','<<gm.Budget
                      <<','<<rm.CurrentUsage<<','<<rm.Budget<<'\n';
                if(opt.recoveryTest && mode==1) {
                    // Application-local removal, after all owned lists retired.
                    ComPtr<ID3D12Device5> device;
                    DX(rx->dev.As(&device));
                    device->RemoveDevice();
                    DX(rx->dev->GetDeviceRemovedReason());
                    throw std::runtime_error("runtime did not mark device removed");
                }
                if(!block) continue;
                if(mode==1 && offloaded!=opt.frames) {
                    report<<"mixed control excluded due to fallback, block "<<block<<'\n';
                    continue;
                }
                auto& result=results[mode];
                result.intervals.insert(result.intervals.end(),intervals.begin(),intervals.end());
                result.wall+=wall;
                result.remote+=offloaded;
                if(!offloaded || offloaded==opt.frames) {
                    std::sort(intervals.begin(),intervals.end());
                    (offloaded?policy.mixed:policy.local).update(wall/opt.frames);
                    (offloaded?policy.mixedTail:policy.localTail).update(intervals[(intervals.size()*95+99)/100-1]);
                }
            }
        }
        if(opt.debug) { renderer.check11(); g.checkMessages(); if(rx) rx->checkMessages(); }
        for(size_t i=0;i<names.size();++i) {
            results[i].print(report,names[i]);
            results[i].print(std::cout,names[i]);
        }
        raw.close();
        blocks.close();
        report<<"PASS\n";
        report.close();
        std::cout<<"PASS\n";
    } catch(const std::exception& e) {
        auto a=g.dev->GetDeviceRemovedReason(),b=rx?rx->dev->GetDeviceRemovedReason():S_OK;
        report<<"FAIL: "<<e.what()<<" GTX=0x"<<std::hex<<a<<" RX=0x"<<b<<std::endl;
        if(FAILED(a)||FAILED(b)) throw Removed(e.what());
        throw;
    }
}
}
int main(int argc,char** argv) try {
    using namespace pool::native;
    if(argc<3) throw std::invalid_argument("pool_render bench|check|present|interop|recovery NEW_DIR [2|3|4] [local] [heavy]");
    Options opt;
    std::string_view mode=argv[1];
    opt.on11=mode=="interop";
    opt.present=mode=="present" || opt.on11;
    opt.recoveryTest=mode=="recovery";
    opt.debug=mode=="check" || opt.present || opt.recoveryTest;
    if(!opt.debug && mode!="bench") throw std::invalid_argument("unknown mode");
    for(int i=3;i<argc;++i) {
        std::string_view arg=argv[i];
        if(arg=="local") opt.local=true;
        else if(arg=="heavy") { opt.lights=1024; opt.iterations=2048; }
        else if(arg=="2" || arg=="3" || arg=="4") opt.depth=unsigned(arg[0]-'0');
        else throw std::invalid_argument("invalid option");
    }
    if(opt.debug) {
        opt.frames=8;
        opt.blocks=2;
        pool::ComPtr<ID3D12Debug> debug;
        DX(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        debug->EnableDebugLayer();
    }
    try {
        run(argv[2],opt);
        if(opt.recoveryTest) throw std::runtime_error("no worker device for recovery test");
    }
    catch(const Removed& e) {
        std::cerr<<"device removed: "<<e.what()<<"; retrying fresh GTX-only session\n";
        const bool expected=opt.recoveryTest;
        opt.recoveryTest=false;
        opt.local=true;
        run(std::string(argv[2])+"-recovered",opt);
        return expected?0:2;
    }
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
