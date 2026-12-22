#include "gpu.hpp"
#include "wire.hpp"
#include "scheduler.hpp"
#include "frames.hpp"
#include "pipeline.hpp"
#include "split.hpp"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string_view>

using namespace pool;
namespace fs=std::filesystem;
int live(std::string_view mode,const fs::path& dir);
constexpr size_t MiB=1u<<20;
constexpr unsigned samples=21;
static double percentile(std::vector<double> values,unsigned percent) {
    std::sort(values.begin(),values.end());
    if (percent==50 && values.size()%2==0) {
        size_t mid=values.size()/2;
        return (values.at(mid-1)+values.at(mid))*0.5;
    }
    return values.at((values.size()*percent+99)/100-1);
}
static std::ofstream report(const fs::path& path) {
    std::ofstream file;
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(path);
    file<<std::fixed<<std::setprecision(3);
    return file;
}
static std::vector<UINT> pattern(size_t bytes, UINT seed) {
    std::vector<UINT> data(bytes/4);
    for (UINT& v:data) {
        seed ^= seed<<13;
        seed ^= seed>>17;
        seed ^= seed<<5;
        v=seed;
    }
    return data;
}
static void benchmark(Link& link,const char* direction,size_t bytes,std::ofstream& file) {
    auto src=link.from.buffer(bytes),dst=link.to.buffer(bytes);
    Transfer path(link,src,dst,bytes);
    auto staging=link.from.buffer(bytes,D3D12_HEAP_TYPE_UPLOAD);
    auto checkBuffer=link.to.buffer(bytes,D3D12_HEAP_TYPE_READBACK);
    Copy load(link.from,staging,src,bytes);
    Copy save(link.to,dst,checkBuffer,bytes);
    std::vector<UINT> checkData(bytes/4);
    std::vector<double> wall;
    for (unsigned i=0;i<samples+3;++i) {
        auto ref=pattern(bytes,0x324fa3u+i);
        writeUpload(staging,ref);
        load.submit();
        link.from.finish();
        double us=path.run();
        save.submit();
        link.to.finish();
        read(checkBuffer,checkData.data(),bytes);
        if (checkData!=ref) throw std::runtime_error("transfer mismatch");
        if (i<3) continue;
        wall.push_back(us);
        file<<direction<<','<<bytes<<','<<i-3<<','<<path.send.us()<<','<<path.receive.us()<<','<<us<<",pass\n";
    }
    double median=percentile(wall,50);
    std::cout<<direction<<" bytes="<<bytes<<" median_us="<<median<<" p95_us="<<percentile(wall,95)
             <<" effective_GBps="<<static_cast<double>(bytes)/median/1000<<" verified="<<wall.size()<<std::endl;
}

// A single cold page. Only publish the new owner after a successful fence.
// The caller owns the allocation exclusively, with no outstanding GPU work.
class Page {
    Buffer primary,backing;
    size_t bytes;
public:
    Page(Gpu& gpu,const std::vector<UINT>& data) : primary(gpu.buffer(data.size()*4)),bytes(data.size()*4) {
        upload(gpu,primary,data);
    }
    double migrate(Link& link,bool evict) {
        Buffer& src=evict ? primary : backing;
        Buffer& dst=evict ? backing : primary;
        if (!src || dst || !link.to.room(bytes)) throw std::runtime_error("invalid page state or low budget");
        auto start=Clock::now();
        auto target=link.to.buffer(bytes);
        {
            Transfer path(link,src,target,bytes);
            path.run();
        }
        dst=std::move(target);
        src.Reset();
        return elapsed(start);
    }
    void verify(Gpu& gpu,bool evicted,const std::vector<UINT>& ref) const {
        const auto& buffer=evicted ? backing : primary;
        if (!buffer || download(gpu,buffer,bytes/4)!=ref) throw std::runtime_error("page mismatch");
    }
};
static void paging(Link& out,Link& back,const fs::path& dir) {
    auto file=report(dir/"paging.csv");
    file<<"bytes,iteration,evict_us,restore_us,verification\n";
    for (size_t bytes:{MiB,8*MiB}) {
        std::vector<double> evict,restore;
        for (unsigned i=0;i<10;++i) {
            auto data=pattern(bytes,452u+i);
            Page page(out.from,data);
            evict.push_back(page.migrate(out,true));
            page.verify(out.to,true,data);
            restore.push_back(page.migrate(back,false));
            page.verify(out.from,false,data);
            file<<bytes<<','<<i<<','<<evict.back()<<','<<restore.back()<<",pass\n";
        }
        std::cout<<"page bytes="<<bytes<<" median_evict_us="<<percentile(evict,50)
                 <<" median_restore_us="<<percentile(restore,50)<<" verified="<<restore.size()<<std::endl;
    }
}
static void inspectFile(const fs::path& path) {
    auto size=fs::file_size(path);
    if (size>16*MiB || !size) throw std::runtime_error("stream size outside 1 byte to 16 MiB");
    std::ifstream file(path,std::ios::binary);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if(!file.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(size)))
        throw std::runtime_error("stream read failed");
    for (auto r:inspect(bytes)) {
        if (r.id==dispatch12) std::cout<<"Dispatch12 list="<<r.list<<" groups="<<r.x<<','<<r.y<<','<<r.z<<" bindings=unknown\n";
        else std::cout<<"opaque id="<<r.id<<'\n';
    }
}
static int run(std::string_view mode,const fs::path& dir) {
    if(mode=="inspect") { inspectFile(dir); return 0; }
    if(mode=="list") return live(mode,{});
    const bool display=mode=="rust" || mode=="bodycam" || mode=="display-test" || mode=="auto" || mode=="auto-test";
    const bool cooperative=mode=="split" || mode=="split-check";
    if(!display && !cooperative && mode!="bench" && mode!="frames" && mode!="validate" && mode!="quick" && mode!="sustain") {
        std::cerr<<"Usage: accelpool split|split-check|auto|auto-test|rust|bodycam|display-test|quick|sustain|bench|frames|validate NEW_DIRECTORY | inspect STREAM\n";
        return 2;
    }
    if (!fs::create_directories(dir)) throw std::runtime_error("use a fresh output directory");
    std::cout<<"Results in "<<fs::absolute(dir)<<std::endl;
    if (display) return live(mode,dir);
    std::cout<<std::fixed<<std::setprecision(3);
    const bool validate=mode=="validate" || mode=="split-check";
    if (validate) {
        ComPtr<ID3D12Debug> debug;
        DX(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        debug->EnableDebugLayer();
    }
    Gpu gtx(0x10de,L"1660 SUPER"),rx(0x1002,L"RX 580");
    if(!gtx.room(64*MiB) || !rx.room(64*MiB)) throw std::runtime_error("low local memory budget");
    if(cooperative) {
        auto samplesFile=report(dir/"split.csv"),blocks=report(dir/"blocks.csv");
        auto summary=pool::split::measure(gtx,rx,samplesFile,blocks);
        samplesFile.close();
        blocks.close();
        if(validate) { gtx.checkMessages(); rx.checkMessages(); }
        auto file=report(dir/"split.txt");
        file<<summary;
        file.close();
        std::cout<<summary<<"PASS"<<std::endl;
        return 0;
    }
    Link out(gtx,rx,16*MiB), back(rx,gtx,16*MiB);
    if (mode!="frames") {
        auto csv=report(dir/"pipeline.csv");
        auto summary=pipeline(out,back,mode=="sustain" ? 1000 : 32,csv);
        csv.close();
        auto summaryFile=report(dir/"pipeline.txt");
        summaryFile<<summary;
        summaryFile.close();
        std::cout<<summary<<std::flush;
        if(mode=="quick" || mode=="sustain") {
            std::cout<<"PASS"<<std::endl;
            return 0;
        }
        auto file=report(dir/"transfer.csv");
        file<<"direction,bytes,iteration,source_gpu_us,dest_gpu_us,wall_us,verification\n";
        for (size_t bytes:{MiB/16,MiB/4,MiB,4*MiB,1920*1080*size_t(4),16*MiB}) {
            benchmark(out,"GTX-RX",bytes,file);
            benchmark(back,"RX-GTX",bytes,file);
        }
        file.close();
        paging(out,back,dir);
    }
    auto frameLog=report(dir/"frames.csv");
    frameLog<<"kernel,bytes,draw_cycles,iteration,reason,route,local_prediction_us,remote_prediction_us,local_p90_us,remote_p90_us,render_gpu_us,kernel_gpu_us,gtx_send_us,rx_receive_us,rx_send_us,gtx_receive_us,wall_us,verification\n";
    for (Work work:{Work{Kind::compute,128,128},Work{Kind::blur,256,144}})
        for (UINT cost:{8u,640u,4096u}) frames(out,back,work,cost,frameLog);
    frames(out,back,{Kind::compute,256,256},4096,frameLog);
    frames(out,back,{Kind::blur,448,192},4096,frameLog);
    frameLog.close();
    if (validate) {
        gtx.checkMessages();
        rx.checkMessages();
    }
    std::cout<<"PASS"<<std::endl;
    return 0;
}

static int timedRun(const std::string& mode) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char stamp[48];
    std::snprintf(stamp,sizeof stamp,"%04u%02u%02u-%02u%02u%02u-%03u",
        unsigned(now.wYear),unsigned(now.wMonth),unsigned(now.wDay),unsigned(now.wHour),
        unsigned(now.wMinute),unsigned(now.wSecond),unsigned(now.wMilliseconds));
    return run(mode,fs::path("runs")/(mode+"-"+stamp));
}

static int menu(bool& pause) {
    std::cout<<"\n  AccelPool 0.5  |  GTX 1660 SUPER + Radeon RX 580\n"
             <<"  Live display processes finished frames. It adds work and may lower game FPS.\n\n"
             <<"  [S] Native D3D12 split workload test (AccelPool frames only)\n"
             <<"  [A] External display for any active app      [D] Detection test\n"
             <<"  [L] List all processes and app windows without starting capture\n"
             <<"  [R] Rust     [B] Bodycam     [T] Local DirectX display test\n"
             <<"  Open the game in borderless mode first. Ctrl+Alt+F9 stops the display.\n\n"
             <<"  [1] Quick test - compare three filters on both GPUs\n"
             <<"  [2] Full suite - quick test, transfers, paging and frame scheduling\n"
             <<"  [3] Sustained test - 1,000 measurements per route\n"
             <<"  [Q] Quit\n\n  Choose a mode (Enter for auto): ";
    std::string selection;
    if (!std::getline(std::cin,selection) || selection=="q" || selection=="Q") return 0;
    pause=true;
    std::string mode;
    if (selection.empty() || selection=="a" || selection=="A") mode="auto";
    else if (selection=="s" || selection=="S") mode="split";
    else if (selection=="l" || selection=="L") return live("list",{});
    else if (selection=="d" || selection=="D") mode="auto-test";
    else if (selection=="1") mode="quick";
    else if (selection=="2") mode="bench";
    else if (selection=="3") mode="sustain";
    else if (selection=="r" || selection=="R") mode="rust";
    else if (selection=="b" || selection=="B") mode="bodycam";
    else if (selection=="t" || selection=="T") mode="display-test";
    else throw std::invalid_argument("choose S, A, L, D, R, B, T, 1, 2, 3 or Q");
    return timedRun(mode);
}
int main(int argc,char** argv) {
    int result=1;
    bool pause=false;
    try {
        if (argc==3) return run(argv[1],argv[2]);
        if (argc==1 || (argc==2 && std::string_view(argv[1])=="auto")) return timedRun("auto");
        if (argc==2 && std::string_view(argv[1])=="list") return live("list",{});
        if (argc!=2 || std::string_view(argv[1])!="menu") {
            std::cerr<<"Run without arguments for Auto, use menu or list, or supply a mode and a new output directory.\n";
            return 2;
        }
        result=menu(pause);
    } catch(const std::exception& e) {
        std::cerr<<"FAIL "<<e.what()<<std::endl;
    }
    if(pause) {
        std::cout<<"\nPress Enter to close.";
        std::string line;
        std::getline(std::cin,line);
    }
    return result;
}
