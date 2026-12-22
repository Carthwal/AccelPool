#include "pages.hpp"
using namespace pool;
using namespace pool::native;
using Result=PageStore::Result;
void expect(bool value) {
    if(!value) throw std::runtime_error("page invariant failed");
}
int main() try {
    ComPtr<ID3D12Debug> debug;
    DX(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    debug->EnableDebugLayer();
    Gpu g(0x10de,L"1660 SUPER"),rx(0x1002,L"RX 580",D3D12_COMMAND_LIST_TYPE_COMPUTE);
    {
        PageStore store(g,rx);
        std::array<std::vector<UINT>,5> data;
        expect(store.prefetch(0)==Result::missing);
        for(UINT i=0;i<data.size();++i) {
            data[i].resize(PageStore::bytes/4);
            for(UINT j=0;j<data[i].size();++j) data[i][j]=noise(i*101+j,7);
            expect(store.write(i,data[i])==Result::complete && store.state(i).dirty());
        }
        auto start=Clock::now();
        for(UINT i=0;i<4;++i) expect(store.evict(i)==Result::pending);
        expect(store.write(0,data[0])==Result::busy && store.evict(4)==Result::busy);
        for(UINT i=0;i<4;++i) store.retire(i,true);
        std::cout<<"4x64KiB eviction_us="<<elapsed(start)<<'\n';
        for(UINT i=0;i<4;++i)
            expect(!store.state(i).primary && !store.state(i).dirty() && store.readPage(i,true)==data[i]);
        start=Clock::now();
        for(UINT i=0;i<4;++i) expect(store.prefetch(i)==Result::pending);
        for(UINT i=0;i<4;++i) if(!store.retire(i)) store.retire(i,true);
        std::cout<<"4x64KiB prefetch_us="<<elapsed(start)<<'\n';
        for(UINT i=0;i<4;++i) expect(store.readPage(i)==data[i]);
        expect(store.evict(1)==Result::complete && !store.state(1).primary);
        expect(store.prefetch(1)==Result::pending && store.cancel(1));
        store.retire(1,true);
        expect(!store.state(1).primary && store.readPage(1,true)==data[1]);
        data[0][71]^=0x75;
        expect(store.write(0,data[0])==Result::complete && store.state(0).dirty());
        expect(store.evict(0)==Result::pending && store.cancel(0));
        store.retire(0,true);
        expect(store.state(0).dirty() && store.readPage(0)==data[0]);
        expect(store.evict(0)==Result::pending);
        store.retire(0,true);
        expect(store.state(0).backed==2 && store.readPage(0,true)==data[0]);
        expect(store.prefetch(0)==Result::pending);
        store.retire(0,true);
        expect(store.readPage(0)==data[0]);
        expect(store.trim(g.memory().Budget)==Result::pending && store.state(4).pending);
        store.retire(4,true);
        expect(store.readPage(4,true)==data[4]);
    }
    g.checkMessages();
    rx.checkMessages();
    std::cout<<"PASS page versions, dirty writes, cancellation, LRU, eviction and restore\n";
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
