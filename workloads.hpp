#pragma once
#include "gpu.hpp"
#include "scheduler.hpp"
#include <array>

namespace pool {
constexpr UINT width=1024, height=576;
constexpr UINT rounds=12288;
constexpr int radius=16;
constexpr char shaders[]=R"(
cbuffer Config : register(b0) { uint w, h, cycles, seed; };
StructuredBuffer<uint> image : register(t0);
RWStructuredBuffer<uint> result : register(u0);

uint stepNoise(uint v) {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    return v * 0x846ca68bu;
}
float4 vs(uint i:SV_VertexID):SV_Position {
    return float4(i==2 ? 3 : -1, i==1 ? 3 : -1, 0, 1);
}
uint ps(float4 pos:SV_Position):SV_Target {
    uint v=uint(pos.x)+w*uint(pos.y)+seed;
    [loop] for(uint i=0;i<cycles;++i) v=stepNoise(v+i);
    return v & 255;
}
[numthreads(64,1,1)]
void noise(uint3 tid:SV_DispatchThreadID) {
    uint p=tid.x;
    if(p>=w*h) return;
    uint v=image[p]+p*17;
    [loop] for(uint i=0;i<cycles;++i) v=stepNoise(v+i);
    result[p]=v;
}
[numthreads(64,1,1)]
void field(uint3 tid:SV_DispatchThreadID) {
    uint p=tid.x;
    uint v=p+seed;
    [loop] for(uint i=0;i<cycles;++i)
        v=stepNoise(v+image[p+i*w*h]);
    result[p]=v&255;
}
[numthreads(64,1,1)]
void composite(uint3 tid:SV_DispatchThreadID) {
    uint p=tid.x;
    uint tile=(p%w)%128+128*((p/w)%128);
    result[p]=(result[p]*3+image[tile]+2)>>2;
}
[numthreads(64,1,1)]
void bilateral(uint3 tid:SV_DispatchThreadID) {
    uint p=tid.x;
    if(p>=w*h) return;
    int center=int(image[p]), x=int(p%w), y=int(p/w);
    uint sum=0, weights=0;
    int r=int(cycles);
    [loop] for(int dy=-r;dy<=r;++dy) {
        uint row=uint(clamp(y+dy,0,int(h)-1))*w;
        [loop] for(int dx=-r;dx<=r;++dx) {
            uint v=image[row+uint(clamp(x+dx,0,int(w)-1))];
            uint weight=uint(max(1,64-abs(int(v)-center))) * uint(2*r+1-abs(dx)-abs(dy));
            sum+=v*weight;
            weights+=weight;
        }
    }
    result[p]=sum/weights;
}
)";
inline ComPtr<ID3DBlob> compile(const char* name,const char* profile) {
    ComPtr<ID3DBlob> code,errors;
    HRESULT hr=D3DCompile(shaders,sizeof(shaders)-1,"AccelPool",nullptr,nullptr,name,profile,
        D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&errors);
    if (errors) std::cerr<<static_cast<const char*>(errors->GetBufferPointer());
    DX(hr);
    return code;
}
inline D3D12_SHADER_BYTECODE bytecode(ID3DBlob* b) {
    return {b->GetBufferPointer(),b->GetBufferSize()};
}
inline ComPtr<ID3D12RootSignature> signature(Gpu& g,bool compute) {
    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants={0,0,4};
    params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
    D3D12_ROOT_SIGNATURE_DESC desc{compute?3u:1u,params,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> bytes,error;
    HRESULT hr=D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,&error);
    if(error) std::cerr<<static_cast<const char*>(error->GetBufferPointer());
    DX(hr);
    ComPtr<ID3D12RootSignature> root;
    DX(g.dev->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),IID_PPV_ARGS(&root)));
    return root;
}
inline void transition(List* cmd,ID3D12Resource* res,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition={res,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    cmd->ResourceBarrier(1,&barrier);
}

struct Raster {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12DescriptorHeap> rtv;
    Buffer target;
    explicit Raster(Gpu& g,bool shared=false) : root(signature(g,false)) {
        auto vs=compile("vs","vs_5_0"), ps=compile("ps","ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root.Get();
        d.VS=bytecode(vs.Get());
        d.PS=bytecode(ps.Get());
        d.SampleMask=UINT_MAX;
        d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable=TRUE;
        d.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets=1;
        d.RTVFormats[0]=DXGI_FORMAT_R32_UINT;
        d.SampleDesc={1,0};
        DX(g.dev->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pso)));
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1,D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
        DX(g.dev->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtv)));
        auto hp=properties(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC texture{D3D12_RESOURCE_DIMENSION_TEXTURE2D,0,width,height,1,1,DXGI_FORMAT_R32_UINT,
            {1,0},D3D12_TEXTURE_LAYOUT_UNKNOWN,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
        if(shared) texture.Flags|=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        DX(g.dev->CreateCommittedResource(&hp,shared?D3D12_HEAP_FLAG_SHARED:D3D12_HEAP_FLAG_NONE,&texture,
            shared?D3D12_RESOURCE_STATE_COMMON:D3D12_RESOURCE_STATE_RENDER_TARGET,
            nullptr,IID_PPV_ARGS(&target)));
        g.dev->CreateRenderTargetView(target.Get(),nullptr,rtv->GetCPUDescriptorHandleForHeapStart());
    }
    void draw(List* cmd,UINT cycles,UINT seed) const {
        D3D12_VIEWPORT viewport{0,0,float(width),float(height),0,1};
        D3D12_RECT rect{0,0,width,height};
        auto handle=rtv->GetCPUDescriptorHandleForHeapStart();
        UINT parameters[]={width,height,cycles,seed};
        cmd->SetGraphicsRootSignature(root.Get());
        cmd->SetGraphicsRoot32BitConstants(0,4,parameters,0);
        cmd->SetPipelineState(pso.Get());
        cmd->RSSetViewports(1,&viewport);
        cmd->RSSetScissorRects(1,&rect);
        cmd->OMSetRenderTargets(1,&handle,FALSE,nullptr);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmd->DrawInstanced(3,1,0,0);
    }
    void history(List* cmd,const Buffer& dst,UINT w,UINT h,
                 D3D12_RESOURCE_STATES rest=D3D12_RESOURCE_STATE_RENDER_TARGET) const {
        if (w%64 || w>width || h>height) throw std::invalid_argument("history crop");
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.pResource=target.Get();
        from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource=dst.Get();
        to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,w,h,1,w*4};
        D3D12_BOX crop{0,0,0,w,h,1};
        transition(cmd,target.Get(),rest,D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd->CopyTextureRegion(&to,0,0,0,&from,&crop);
        transition(cmd,target.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,rest);
    }
};
struct Work {
    Kind kind;
    UINT w,h;
    size_t count() const { return size_t(w)*h; }
    size_t bytes() const { return count()*4; }
    const char* name() const { return kind==Kind::compute ? "noise" : "bilateral"; }
};
struct ComputeProgram {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    ComputeProgram(Gpu& g,const char* entry) : root(signature(g,true)) {
        auto cs=compile(entry,"cs_5_0");
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root.Get();
        d.CS=bytecode(cs.Get());
        DX(g.dev->CreateComputePipelineState(&d,IID_PPV_ARGS(&pso)));
    }
    void run(List* cmd,Work work,const Buffer& src,const Buffer& dst,UINT cycles,UINT seed) const {
        UINT params[]={work.w,work.h,cycles,seed};
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetComputeRoot32BitConstants(0,4,params,0);
        cmd->SetComputeRootShaderResourceView(1,src->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(2,dst->GetGPUVirtualAddress());
        cmd->SetPipelineState(pso.Get());
        cmd->Dispatch((work.w*work.h+63)/64,1,1);
    }
};

struct Kernel {
    ComputeProgram program;
    Buffer input,output;
    Kernel(Gpu& g,Work work) : program(g,work.name()),input(g.buffer(work.bytes())),
        output(g.buffer(work.bytes(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) {}
    void dispatch(List* cmd,Work work) const {
        dispatch(cmd,work,input,output);
    }
    void dispatch(List* cmd,Work work,const Buffer& src,const Buffer& dst) const {
        program.run(cmd,work,src,dst,work.kind==Kind::compute ? rounds : UINT(radius),0);
    }
};

inline UINT noise(UINT v,UINT cycles) {
    for(UINT i=0;i<cycles;++i) {
        v+=i;
        v^=v>>16;
        v*=0x7feb352du;
        v^=v>>15;
        v*=0x846ca68bu;
    }
    return v;
}
inline std::vector<UINT> reference(Work work,const std::vector<UINT>& input) {
    std::vector<UINT> output(work.count());
    for (UINT p=0;p<work.count();++p) {
        if (work.kind==Kind::compute) {
            output[p]=noise(input[p]+p*17,rounds);
            continue;
        }
        UINT sum=0,weights=0;
        for (int dy=-radius;dy<=radius;++dy) {
            auto row=UINT(std::clamp(int(p/work.w)+dy,0,int(work.h)-1))*work.w;
            for (int dx=-radius;dx<=radius;++dx) {
                UINT v=input[row+UINT(std::clamp(int(p%work.w)+dx,0,int(work.w)-1))];
                auto weight=UINT(std::max(1,64-std::abs(int(v)-int(input[p])))*(2*radius+1-std::abs(dx)-std::abs(dy)));
                sum+=v*weight;
                weights+=weight;
            }
        }
        output[p]=sum/weights;
    }
    return output;
}
}
