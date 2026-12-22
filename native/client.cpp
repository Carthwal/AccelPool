#include "renderer.hpp"

// A cooperating renderer records its own GTX commands and keeps the result
// on that device. Only this test's final comparison requires a readback.
using namespace pool;
using namespace pool::native;
namespace {
void recordScene(List* cmd,ID3D12Resource* output,const Frame& frame,void* context) {
    auto* input=static_cast<ID3D12Resource*>(context);
    cmd->CopyBufferRegion(output,0,input,frame.sequence*scene.bytes(),scene.bytes());
}
void expect(bool valid) {
    if(!valid) throw std::runtime_error("client integration invariant failed");
}
}

int main() try {
    ComPtr<ID3D12Debug> debug;
    DX(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    debug->EnableDebugLayer();
    Gpu g(0x10de,L"1660 SUPER"),rx(0x1002,L"RX 580",D3D12_COMMAND_LIST_TYPE_COMPUTE);
    constexpr UINT frames=4,count=67;
    std::vector<UINT> lights(1024);
    for(UINT i=0;i<count;++i) lights[i]=noise(811+i,5);
    Reference expected(frames,1,count,lights);
    std::vector<UINT> source(scene.count()*frames);
    for(UINT i=0;i<expected.base.size();++i) expected.base[i]=(i*13+(i>>10))&255;
    for(UINT i=0;i<frames;++i)
        std::copy_n(expected.base.begin()+i,scene.count(),source.begin()+i*scene.count());
    auto input=g.buffer(source.size()*4);
    upload(g,input,source);
    std::array<Buffer,frames> outputs;
    for(auto& output:outputs) output=g.buffer(scene.bytes());
    {
        Renderer renderer(g,frames,false,lights,2);
        renderer.attach(rx);
        Inbox inbox(2);
        expect(inbox.submit({0,1,count,1})==Status::stale);
        for(UINT i=0;i<frames;++i) expect(inbox.submit({i,1,count,2,i!=2})==Status::ok);
        while(auto f=inbox.pop()) {
            auto route=f->sequence==0?Route::local:Route::remote;
            renderer.issue(*f,{route,"control"},outputs[f->sequence],nullptr,recordScene,input.Get());
        }
        expect(renderer.full());
        for(UINT i=0;i<frames;++i) {
            auto s=renderer.retire();
            expect(s.frame.sequence==i && s.decision.route==(i%2?Route::remote:Route::local));
        }
        for(UINT i=0;i<frames;++i) expected.verify(i,download(g,outputs[i],scene.count()));
    }
    g.checkMessages();
    rx.checkMessages();
    std::cout<<"PASS client GTX commands, custom light table, dependency fallback and GPU outputs\n";
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
