#pragma once
#include "../workloads.hpp"
#include "submission.hpp"

namespace pool::native {
constexpr Work tile{Kind::compute,128,128}, scene{Kind::consume,width,height};
static_assert(tile.w*tile.h==layout[1].groups*64 && width*height==layout[3].groups*64);
constexpr char lighting[]=R"(
cbuffer Constants : register(b0) { uint w,h,n,frame; };
StructuredBuffer<uint> src : register(t0);
RWStructuredBuffer<uint> dst : register(u0);
[numthreads(64,1,1)]
void lights(uint p:SV_DispatchThreadID) {
    int2 pixel=int2(p%w,p/w);
    uint sum=0;
    [loop] for(uint i=0;i<n;++i) {
        uint l=src[i];
        int2 center=int2((l+frame*7)&127,((l>>8)+frame*3)&127);
        int2 d=pixel-center;
        uint distance2=d.x*d.x+d.y*d.y;
        uint radius2=64+((l>>16)&511);
        sum+=(radius2-min(radius2,distance2))*(1+(l>>25));
    }
    dst[p]=sum;
}
[numthreads(64,1,1)]
void resolve(uint p:SV_DispatchThreadID) {
    uint energy=src[p]>>4;
    dst[p]=(255*energy)/(energy+12000);
}
[numthreads(64,1,1)]
void compose(uint p:SV_DispatchThreadID) {
    uint l=src[((p%w)&127)+128*((p/w)&127)];
    uint a=dst[p];
    dst[p]=0xff000000u | (a*l/255) | (((a+l)/2)<<8) | (((a+frame)&255)<<16);
}
)";
struct Program {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> state;
    Program(Gpu& g,const char* name):root(signature(g,true)) {
        ComPtr<ID3DBlob> code,errors;
        HRESULT hr=D3DCompile(lighting,sizeof lighting-1,"lighting",nullptr,nullptr,name,"cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_WARNINGS_ARE_ERRORS,0,&code,&errors);
        if(errors) std::cerr<<static_cast<const char*>(errors->GetBufferPointer());
        DX(hr);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=root.Get();
        desc.CS=bytecode(code.Get());
        DX(g.dev->CreateComputePipelineState(&desc,IID_PPV_ARGS(&state)));
    }
    void run(List* cmd,const Frame& f,Work shape,const Buffer& in,const Buffer& out) const {
        UINT values[]{shape.w,shape.h,f.lightCount,f.sequence};
        cmd->SetComputeRootSignature(root.Get());
        cmd->SetComputeRoot32BitConstants(0,4,values,0);
        cmd->SetComputeRootShaderResourceView(1,in->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(2,out->GetGPUVirtualAddress());
        cmd->SetPipelineState(state.Get());
        cmd->Dispatch(shape.w*shape.h/64,1,1);
    }
};
inline std::vector<UINT> lightTable() {
    std::vector<UINT> data(1024);
    for(UINT i=0;i<data.size();++i) data[i]=noise(i+713,3);
    return data;
}
struct Worker {
    Gpu& gpu;
    Program lights,resolve;
    Buffer table;
    Worker(Gpu& g,const std::vector<UINT>& data):gpu(g),lights(g,"lights"),resolve(g,"resolve"),table(g.buffer(4096)) {
        if(data.size()!=1024) throw std::invalid_argument("expected 1024 packed lights");
        upload(g,table,data);
    }
};
inline Buffer writable(Gpu& g,Work shape) {
    return g.buffer(shape.bytes(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}

// Independent integer oracle, evaluated once per benchmark input outside timing.
struct Reference {
    std::vector<UINT> base;
    std::vector<std::vector<UINT>> maps;
    Reference(UINT frames,UINT iterations,UINT count,const std::vector<UINT>& table=lightTable())
        :base(scene.count()+frames),maps(frames) {
        if(count>table.size()) throw std::invalid_argument("light table too short");
        for(UINT i=0;i<base.size();++i) base[i]=noise(i+57,iterations)&255;
        for(UINT f=0;f<frames;++f) {
            auto& map=maps[f];
            map.resize(tile.count());
            for(UINT i=0;i<count;++i) {
                auto l=table[i];
                int x=(l+7*f)&127,y=((l>>8)+3*f)&127;
                int radius2=64+((l>>16)&511);
                for(int j=std::max(0,y-24);j<=std::min(127,y+24);++j)
                    for(int k=std::max(0,x-24);k<=std::min(127,x+24);++k) {
                        int intensity=radius2-(x-k)*(x-k)-(y-j)*(y-j);
                        if(intensity>0) map[j*128+k]+=UINT(intensity)*(1+(l>>25));
                    }
            }
            for(auto& value:map) { value/=16; value=255*value/(value+12000); }
        }
    }
    void verify(UINT f,const std::vector<UINT>& pixels) const {
        auto& map=maps.at(f);
        if(pixels.size()!=scene.count()) throw std::runtime_error("invalid readback size");
        for(UINT p=0;p<pixels.size();++p) {
            UINT a=base[p+f],l=map[(p%width)%128+128*((p/width)%128)];
            UINT expected=0xff000000u|(a*l/255)|(((a+l)/2)<<8)|(((a+f)%256)<<16);
            if(pixels[p]!=expected)
                throw std::runtime_error("pixel mismatch frame="+std::to_string(f)+" pixel="+std::to_string(p));
        }
    }
};
}
