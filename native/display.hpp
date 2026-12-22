#pragma once
#include "lighting.hpp"
#include <d3d11_4.h>

namespace pool::native {
// The two GTX devices alternate ownership: D3D11 publishes odd fence values,
// D3D12 returns the texture in COMMON and acknowledges with the next even value.
class Raster11 {
    Gpu& primary;
    ComPtr<ID3D11Device5> device;
    ComPtr<ID3D11DeviceContext4> ctx;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D11Fence> peer;
    UINT64 value=0;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11RasterizerState> rs;
    ComPtr<ID3D11DepthStencilState> depth;
public:
    Raster11(Gpu& g,Raster& raster):primary(g) {
        ComPtr<ID3D11Device> base;
        ComPtr<ID3D11DeviceContext> immediate;
        DX(D3D11CreateDevice(g.adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_DEBUG,
                              nullptr,0,D3D11_SDK_VERSION,&base,nullptr,&immediate));
        DX(base.As(&device));
        DX(immediate.As(&ctx));
        Handle resourceHandle,fenceHandle;
        DX(g.dev->CreateSharedHandle(raster.target.Get(),nullptr,GENERIC_ALL,nullptr,&resourceHandle.value));
        auto hr=device->OpenSharedResource1(resourceHandle.value,IID_PPV_ARGS(&target));
        if(FAILED(hr)) { check(); DX(hr); }
        DX(g.dev->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)));
        DX(g.dev->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&fenceHandle.value));
        DX(device->OpenSharedFence(fenceHandle.value,IID_PPV_ARGS(&peer)));
        DX(device->CreateRenderTargetView(target.Get(),nullptr,&rtv));
        auto v=compile("vs","vs_5_0"),p=compile("ps","ps_5_0");
        DX(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs));
        DX(device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps));
        D3D11_BUFFER_DESC desc{16,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        DX(device->CreateBuffer(&desc,nullptr,&constants));
        D3D11_RASTERIZER_DESC state{};
        state.FillMode=D3D11_FILL_SOLID;
        state.CullMode=D3D11_CULL_NONE;
        state.DepthClipEnable=TRUE;
        DX(device->CreateRasterizerState(&state,&rs));
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
        DX(device->CreateDepthStencilState(&ds,&depth));
    }
    void draw(const Frame& frame) {
        if(value) DX(ctx->Wait(peer.Get(),value));
        UINT params[]={width,height,frame.drawIterations,57+frame.sequence};
        ctx->UpdateSubresource(constants.Get(),0,nullptr,params,0,0);
        ctx->VSSetShader(vs.Get(),nullptr,0);
        ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};
        ctx->RSSetState(rs.Get());
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetDepthStencilState(depth.Get(),0);
        ctx->OMSetRenderTargets(1,rtv.GetAddressOf(),nullptr);
        ctx->Draw(3,0);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        DX(ctx->Signal(peer.Get(),++value));
        ctx->Flush();
        DX(device->GetDeviceRemovedReason());
        DX(primary.queue->Wait(fence.Get(),value));
    }
    void release() { DX(primary.queue->Signal(fence.Get(),++value)); }
    void check() const {
        ComPtr<ID3D11InfoQueue> info;
        DX(device.As(&info));
        UINT64 count=info->GetNumStoredMessages();
        for(UINT64 i=0;i<count;++i) {
            SIZE_T n=0;
            DX(info->GetMessage(i,nullptr,&n));
            std::vector<unsigned char> data(n);
            auto* message=reinterpret_cast<D3D11_MESSAGE*>(data.data());
            DX(info->GetMessage(i,message,&n));
            if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)
                throw std::runtime_error(message->pDescription);
        }
        if(info->GetNumMessagesDiscardedByMessageCountLimit()) throw std::runtime_error("D3D11 message overflow");
        std::cout<<"D3D11 debug messages="<<count<<" warnings_or_worse=0\n";
    }
};
class Display {
    struct Window {
        HWND hwnd=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"AccelPool 0.6 rendering check",
            WS_OVERLAPPED|WS_CAPTION|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,width,height,
            nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        ~Window() { if(hwnd) DestroyWindow(hwnd); }
    } window;
    ComPtr<IDXGISwapChain3> chain;
    Handle ready;
    std::array<Buffer,4> buffers;
public:
    explicit Display(Gpu& g) {
        if(!window.hwnd) DX(HRESULT_FROM_WIN32(GetLastError()));
        ComPtr<IDXGIFactory4> factory;
        DX(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=width;
        desc.Height=height;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count=1;
        desc.BufferCount=UINT(buffers.size());
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        ComPtr<IDXGISwapChain1> swap;
        DX(factory->CreateSwapChainForHwnd(g.queue.Get(),window.hwnd,&desc,nullptr,nullptr,&swap));
        DX(swap.As(&chain));
        DX(chain->SetMaximumFrameLatency(2));
        ready.value=chain->GetFrameLatencyWaitableObject();
        if(!ready.value) throw std::runtime_error("missing DXGI latency event");
        for(UINT i=0;i<buffers.size();++i) DX(chain->GetBuffer(i,IID_PPV_ARGS(&buffers[i])));
    }
    void beginFrame() {
        // Limit DXGI's backlog separately from the number of GPU resource slots.
        if(WaitForSingleObject(ready.value,2000)!=WAIT_OBJECT_0)
            throw std::runtime_error("DXGI presentation backlog timeout");
    }
    void copy(List* cmd,const Buffer& sceneBuffer) {
        auto* back=buffers.at(chain->GetCurrentBackBufferIndex()).Get();
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.pResource=sceneBuffer.Get();
        src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,width,height,1,width*4};
        dst.pResource=back;
        dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        transition(cmd,back,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_DEST);
        cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        transition(cmd,back,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PRESENT);
    }
    void present() {
        DX(chain->Present(0,0));
        MSG msg{};
        while(PeekMessageW(&msg,window.hwnd,0,0,PM_REMOVE)) DispatchMessageW(&msg);
    }
};
}
