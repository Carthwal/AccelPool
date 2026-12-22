#pragma once
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace pool {
using Microsoft::WRL::ComPtr;
using Buffer = ComPtr<ID3D12Resource>;
using List = ID3D12GraphicsCommandList;
using Clock = std::chrono::steady_clock;
inline double elapsed(Clock::time_point start) {
    return std::chrono::duration<double,std::micro>(Clock::now()-start).count();
}
inline void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char code[16];
        std::snprintf(code,sizeof code,"0x%08lX",static_cast<unsigned long>(hr));
        throw std::runtime_error(std::string(operation)+" failed "+code);
    }
}
#define DX(call) ::pool::check((call), #call)
struct Handle {
    HANDLE value = nullptr;
    Handle()=default;
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    ~Handle() { if(value) CloseHandle(value); }
};

inline D3D12_RESOURCE_DESC bufferDesc(UINT64 bytes, D3D12_RESOURCE_FLAGS flags) {
    return {D3D12_RESOURCE_DIMENSION_BUFFER,0,bytes,1,1,1,DXGI_FORMAT_UNKNOWN,
            {1,0},D3D12_TEXTURE_LAYOUT_ROW_MAJOR,flags};
}
inline D3D12_HEAP_PROPERTIES properties(D3D12_HEAP_TYPE type) {
    return {type,D3D12_CPU_PAGE_PROPERTY_UNKNOWN,D3D12_MEMORY_POOL_UNKNOWN,1,1};
}
struct Gpu {
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> done;
    Handle wake;
    UINT64 serial=0, hz=0;
    Gpu(UINT vendor, const wchar_t* model,D3D12_COMMAND_LIST_TYPE type=D3D12_COMMAND_LIST_TYPE_DIRECT) {
        ComPtr<IDXGIFactory4> factory;
        DX(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        DXGI_ADAPTER_DESC1 desc{};
        for (UINT i=0;i<64;++i) {
            ComPtr<IDXGIAdapter1> candidate;
            HRESULT hr=factory->EnumAdapters1(i,&candidate);
            if (hr==DXGI_ERROR_NOT_FOUND) break;
            DX(hr);
            DX(candidate->GetDesc1(&desc));
            if (desc.VendorId==vendor && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) &&
                std::wcsstr(desc.Description,model)) {
                DX(candidate.As(&adapter));
                break;
            }
        }
        if (!adapter) throw std::runtime_error(vendor==0x1002 ? "RX 580 unavailable" : "GTX 1660 SUPER unavailable");
        DX(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&dev)));
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type=type;
        DX(dev->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)));
        DX(queue->GetTimestampFrequency(&hz));
        if (!hz) throw std::runtime_error("zero timestamp frequency");
        DX(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&done)));
        wake.value=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if (!wake.value) DX(HRESULT_FROM_WIN32(GetLastError()));
        auto mem=memory();
        char name[512]{};
        if (!WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof name,nullptr,nullptr))
            DX(HRESULT_FROM_WIN32(GetLastError()));
        std::cout<<name<<" dedicated_MiB="<<(desc.DedicatedVideoMemory>>20)
                 <<" local_budget_MiB="<<(mem.Budget>>20)<<" usage_MiB="<<(mem.CurrentUsage>>20)
                 <<" timestamp_Hz="<<hz<<std::endl;
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO memory() const {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        DX(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info));
        return info;
    }
    bool room(UINT64 bytes) const {
        auto m=memory();
        return m.Budget>m.CurrentUsage && (m.Budget-m.CurrentUsage)>bytes+(64ull<<20);
    }
    void checkMessages() const {
        ComPtr<ID3D12InfoQueue> info;
        DX(dev.As(&info));
        UINT64 count=info->GetNumStoredMessages();
        unsigned issues=0;
        for (UINT64 i=0;i<count;++i) {
            SIZE_T size=0;
            DX(info->GetMessage(i,nullptr,&size));
            std::vector<unsigned char> storage(size);
            auto message=reinterpret_cast<D3D12_MESSAGE*>(storage.data());
            DX(info->GetMessage(i,message,&size));
            if(message->Severity<=D3D12_MESSAGE_SEVERITY_WARNING) {
                if(issues<5) std::cerr<<"D3D12 #"<<message->ID<<": "<<message->pDescription<<'\n';
                ++issues;
            }
        }
        std::cout<<"debug messages="<<count<<" warnings_or_worse="<<issues<<std::endl;
        if(issues || info->GetNumMessagesDiscardedByMessageCountLimit()) throw std::runtime_error("debug layer validation failed");
    }
    Buffer buffer(UINT64 bytes, D3D12_HEAP_TYPE type=D3D12_HEAP_TYPE_DEFAULT,
                  D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE) const {
        auto desc=bufferDesc(bytes,flags);
        auto hp=properties(type);
        auto state=type==D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ :
            type==D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON;
        Buffer resource;
        DX(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&resource)));
        return resource;
    }
    void finish() {
        DX(queue->Signal(done.Get(),++serial));
        if(done->GetCompletedValue()<serial) {
            DX(done->SetEventOnCompletion(serial,wake.value));
            if (WaitForSingleObject(wake.value,10000)!=WAIT_OBJECT_0)
                throw std::runtime_error("GPU fence wait failed or exceeded 10 seconds");
        }
        if (done->GetCompletedValue()==UINT64_MAX) {
            DX(dev->GetDeviceRemovedReason());
            throw std::runtime_error("GPU fence invalidated");
        }
    }
};

inline void read(const Buffer& src, void* data, size_t bytes) {
    D3D12_RANGE range{0,bytes}, none{};
    void* mapped=nullptr;
    DX(src->Map(0,&range,&mapped));
    std::memcpy(data,mapped,bytes);
    src->Unmap(0,&none);
}

// The owner waits for completion before resetting or reusing the
// list, query slots, or any resources it references.
struct Batch {
    Gpu& gpu;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<List> list;
    ComPtr<ID3D12QueryHeap> queries;
    Buffer stamps;
    template<class F> Batch(Gpu& g,F record) : gpu(g), stamps(g.buffer(16,D3D12_HEAP_TYPE_READBACK)) {
        D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,2,0};
        DX(g.dev->CreateQueryHeap(&desc,IID_PPV_ARGS(&queries)));
        const auto type=g.queue->GetDesc().Type;
        DX(g.dev->CreateCommandAllocator(type,IID_PPV_ARGS(&allocator)));
        DX(g.dev->CreateCommandList(0,type,allocator.Get(),nullptr,IID_PPV_ARGS(&list)));
        encode(record);
    }
    template<class F> void rerecord(F record) {
        DX(allocator->Reset());
        DX(list->Reset(allocator.Get(),nullptr));
        encode(record);
    }
    template<class F> void encode(F record) {
        list->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        record(list.Get());
        list->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
        list->ResolveQueryData(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,stamps.Get(),0);
        DX(list->Close());
    }
    void submit() const {
        ID3D12CommandList* commands[]={list.Get()};
        gpu.queue->ExecuteCommandLists(1,commands);
    }
    double us() const {
        UINT64 t[2];
        read(stamps,t,sizeof t);
        if (t[1]<t[0]) throw std::runtime_error("invalid GPU timestamps");
        return static_cast<double>(t[1]-t[0])*1e6/static_cast<double>(gpu.hz);
    }
};
struct Copy : Batch {
    Copy(Gpu& g,const Buffer& src,const Buffer& dst,UINT64 bytes)
        : Batch(g,[&](List* cmd){cmd->CopyBufferRegion(dst.Get(),0,src.Get(),0,bytes);}) {}
};

inline void writeUpload(const Buffer& src,const std::vector<UINT>& data) {
    size_t bytes=data.size()*sizeof(UINT);
    void* mapped=nullptr;
    D3D12_RANGE none{};
    DX(src->Map(0,&none,&mapped));
    std::memcpy(mapped,data.data(),bytes);
    src->Unmap(0,nullptr);
}
inline void upload(Gpu& gpu,const Buffer& dst,const std::vector<UINT>& data) {
    size_t bytes=data.size()*sizeof(UINT);
    auto src=gpu.buffer(bytes,D3D12_HEAP_TYPE_UPLOAD);
    writeUpload(src,data);
    Copy batch(gpu,src,dst,bytes);
    batch.submit();
    gpu.finish();
}
inline std::vector<UINT> download(Gpu& gpu,const Buffer& src,size_t count) {
    size_t bytes=count*sizeof(UINT);
    auto dst=gpu.buffer(bytes,D3D12_HEAP_TYPE_READBACK);
    Copy batch(gpu,src,dst,bytes);
    batch.submit();
    gpu.finish();
    std::vector<UINT> data(count);
    read(dst,data.data(),bytes);
    return data;
}

template<class T> ComPtr<T> share(Gpu& from,Gpu& to,T* object) {
    Handle h;
    DX(from.dev->CreateSharedHandle(object,nullptr,GENERIC_ALL,nullptr,&h.value));
    ComPtr<T> opened;
    DX(to.dev->OpenSharedHandle(h.value,IID_PPV_ARGS(&opened)));
    return opened;
}

// One writer and one timeline per direction. The two views represent the
// same shared system-memory allocation, never a vendor VRAM address.
struct Link {
    Gpu &from, &to;
    ComPtr<ID3D12Heap> local, peer;
    Buffer out, in;
    ComPtr<ID3D12Fence> signal, wait;
    UINT64 value=0;
    Link(Gpu& a,Gpu& b,UINT64 bytes) : from(a),to(b) {
        D3D12_HEAP_DESC heap{};
        heap.SizeInBytes=(bytes+65535)&~65535ull;
        heap.Properties=properties(D3D12_HEAP_TYPE_DEFAULT);
        heap.Flags=D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER;
        DX(a.dev->CreateHeap(&heap,IID_PPV_ARGS(&local)));
        peer=share(a,b,local.Get());
        auto desc=bufferDesc(bytes,D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER);
        DX(a.dev->CreatePlacedResource(local.Get(),0,&desc,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&out)));
        DX(b.dev->CreatePlacedResource(peer.Get(),0,&desc,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&in)));
        DX(a.dev->CreateFence(0,D3D12_FENCE_FLAG_SHARED | D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER,IID_PPV_ARGS(&signal)));
        wait=share(a,b,signal.Get());
    }
    UINT64 publish() {
        DX(from.queue->Signal(signal.Get(),++value));
        return value;
    }
    void consume(UINT64 ticket) {
        if(!ticket || ticket!=value) throw std::logic_error("stale cross-adapter ticket");
        DX(to.queue->Wait(wait.Get(),ticket));
    }
    void handoff() {
        consume(publish());
    }
};
struct Transfer {
    Link& link;
    Copy send, receive;
    Transfer(Link& l,const Buffer& src,const Buffer& dst,size_t bytes) :
        link(l),send(l.from,src,l.out,bytes),receive(l.to,l.in,dst,bytes) {}
    double run() {
        auto start=Clock::now();
        send.submit();
        link.handoff();
        receive.submit();
        link.to.finish();
        return elapsed(start);
    }
};
}
