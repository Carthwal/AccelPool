#include "../gpu.hpp"
#include <d3d11_4.h>
#include <winternl.h>
#include <d3dkmthk.h>

using namespace pool;
namespace {
struct Adapter {
    D3DKMT_OPENADAPTERFROMLUID handle{};
    explicit Adapter(LUID luid) {
        handle.AdapterLuid=luid;
        if(auto rc=D3DKMTOpenAdapterFromLuid(&handle);rc<0)
            throw std::runtime_error("D3DKMTOpenAdapterFromLuid NTSTATUS "+std::to_string(rc));
    }
    ~Adapter() {
        D3DKMT_CLOSEADAPTER close{handle.hAdapter};
        if(D3DKMTCloseAdapter(&close)<0) std::cerr<<"D3DKMTCloseAdapter failed\n";
    }
    template<class T> T query(KMTQUERYADAPTERINFOTYPE info) const {
        T data{};
        D3DKMT_QUERYADAPTERINFO args{handle.hAdapter,info,&data,sizeof(data)};
        if(auto rc=D3DKMTQueryAdapterInfo(&args);rc<0)
            throw std::runtime_error("KMT query "+std::to_string(info)+" NTSTATUS "+std::to_string(rc));
        return data;
    }
};
void inspect(Gpu& g) {
    auto luid=g.dev->GetAdapterLuid();
    Adapter adapter(luid);
    auto type=adapter.query<D3DKMT_ADAPTERTYPE>(KMTQAITYPE_ADAPTERTYPE);
    auto version=adapter.query<D3DKMT_DRIVERVERSION>(KMTQAITYPE_DRIVERVERSION);
    auto physical=adapter.query<D3DKMT_PHYSICAL_ADAPTER_COUNT>(KMTQAITYPE_PHYSICALADAPTERCOUNT);
    D3D12_FEATURE_DATA_D3D12_OPTIONS caps{};
    DX(g.dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS,&caps,sizeof caps));
    ComPtr<ID3D11Device> d11;
    D3D_FEATURE_LEVEL level{};
    DX(D3D11CreateDevice(g.adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,
                          D3D11_SDK_VERSION,&d11,&level,nullptr));
    std::cout<<"LUID="<<std::hex<<luid.HighPart<<':'<<luid.LowPart<<" D3D11_FL=0x"<<level<<std::dec
             <<" WDDM_KMT="<<version<<" physical="<<physical.Count<<" D3D12_nodes="<<g.dev->GetNodeCount()
             <<" render="<<type.RenderSupported<<" display="<<type.DisplaySupported
             <<" indirect="<<type.IndirectDisplayDevice<<" paravirtual="<<type.Paravirtualized
             <<" compute_only="<<type.ComputeOnly<<" cross_node_tier="<<caps.CrossNodeSharingTier
             <<" cross_adapter_row_major="<<caps.CrossAdapterRowMajorTextureSupported<<'\n';
}
}
int main() try {
    Gpu gtx(0x10de,L"1660 SUPER"),rx(0x1002,L"RX 580",D3D12_COMMAND_LIST_TYPE_COMPUTE);
    inspect(gtx);
    inspect(rx);
    for(auto source:{&gtx,&rx}) {
        auto& dest=source==&gtx?rx:gtx;
        Link link(*source,dest,65536);
        auto src=source->buffer(65536),dst=dest.buffer(65536);
        std::vector<UINT> data(16384);
        for(UINT i=0;i<data.size();++i) data[i]=i^(source==&gtx?0x31415u:0x79123u);
        upload(*source,src,data);
        Transfer transfer(link,src,dst,65536);
        double us=transfer.run();
        if(download(dest,dst,data.size())!=data) throw std::runtime_error("bridge mismatch");
        std::cout<<(source==&gtx?"GTX->RX":"RX->GTX")<<" 65536 bytes fence+copy_us="<<us<<'\n';
    }
    std::cout<<"PASS\n";
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
