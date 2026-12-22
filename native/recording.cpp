// Offline UMD recording test. Only the test runtime below issues private handles.
#include <windows.h>
#include <winternl.h>
#pragma warning(push)
#pragma warning(disable:4201)
#include <d3d12umddi.h>
#pragma warning(pop)
#include "submission.hpp"

namespace {
using namespace pool::native;
using pool::Id;
struct Recording {
    Frame frame{};
    size_t count=0;
    bool closed=false,bad=false;
    std::optional<Op> pipeline;
    Id srv=0,uav=0;
    void append(Binding binding) {
        if(closed || count>=layout.size()) { bad=true; return; }
        frame.commands[count++]=binding;
    }
    void dispatch(UINT x,UINT y,UINT z) {
        if(!pipeline || *pipeline==Op::raster || !srv || !uav || y!=1 || z!=1) bad=true;
        else append({*pipeline,srv,uav,x});
    }
    Status commit(Inbox& queue) const {
        if(!closed || bad || count!=layout.size()) return Status::invalid;
        return queue.submit(frame);
    }
};
struct Context {
    Inbox& inbox;
    Status last=Status::invalid;
};
template<class T> Recording& record(T h) { return *static_cast<Recording*>(h.pDrvPrivate); }
void APIENTRY state(D3D12DDI_HCOMMANDLIST h,D3D12DDI_HPIPELINESTATE p) {
    auto& r=record(h);
    if(r.closed || !p.pDrvPrivate) r.bad=true;
    else r.pipeline=*static_cast<Op*>(p.pDrvPrivate);
}
void APIENTRY view(D3D12DDI_HCOMMANDLIST h,UINT index,D3D12DDI_GPU_VIRTUAL_ADDRESS address) {
    auto& r=record(h);
    // This test address space has four 4 MiB ranges; only base views are supported.
    if(r.closed || address%0x400000 || address<0x400000 || address>0x1000000) r.bad=true;
    else if(index==1) r.srv=Id(address>>22);
    else if(index==2) r.uav=Id(address>>22);
    else r.bad=true;
}
void APIENTRY draw(D3D12DDI_HCOMMANDLIST h,UINT n,UINT instances,UINT start,UINT first) {
    auto& r=record(h);
    if(r.pipeline!=Op::raster || instances!=1 || first || start) r.bad=true;
    else r.append({Op::raster,0,1,n});
}
void APIENTRY dispatch12(D3D12DDI_HCOMMANDLIST h,UINT x,UINT y,UINT z) { record(h).dispatch(x,y,z); }
void APIENTRY close12(D3D12DDI_HCOMMANDLIST h) {
    auto& r=record(h);
    if(r.closed) r.bad=true;
    r.closed=true;
}
void APIENTRY execute(D3D12DDI_HCOMMANDQUEUE h,UINT n,const D3D12DDI_HCOMMANDLIST* lists) {
    auto& ctx=*static_cast<Context*>(h.pDrvPrivate);
    ctx.last=n==1 && lists && lists->pDrvPrivate?record(*lists).commit(ctx.inbox):Status::invalid;
}
void APIENTRY dispatch11(D3D10DDI_HDEVICE h,UINT x,UINT y,UINT z) { record(h).dispatch(x,y,z); }
void require(bool value) { if(!value) throw std::runtime_error("offline callback or submission contract failed"); }
void encode(Recording& r,const Frame& input) {
    PFND3D12DDI_SET_PIPELINE_STATE bind=state;
    PFND3D12DDI_SET_ROOT_BUFFER_VIEW root=view;
    PFND3D12DDI_DRAWINSTANCED raster=draw;
    PFND3D12DDI_DISPATCH compute=dispatch12;
    r.frame=input;
    r.frame.commands={};
    D3D12DDI_HCOMMANDLIST list{&r};
    for(auto cmd:input.commands) {
        bind(list,{&cmd.op});
        if(cmd.op==Op::raster) raster(list,cmd.groups,1,0,0);
        else {
            root(list,1,cmd.input*0x400000ull);
            root(list,2,cmd.output*0x400000ull);
            compute(list,cmd.groups,1,1);
        }
    }
}
}
namespace pool::native {
Status record12(Inbox& inbox,const Frame& description) {
    if(description.commands!=layout) return Status::invalid;
    Recording r;
    Context ctx{inbox};
    encode(r,description);
    D3D12DDI_HCOMMANDLIST list{&r};
    PFND3D12DDI_CLOSECOMMANDLIST close=close12;
    PFND3D12DDI_EXECUTECOMMANDLISTS submit=execute;
    close(list);
    submit({&ctx},1,&list);
    return ctx.last;
}
void verifyCallbacks() {
    PFND3D12DDI_DISPATCH compute=dispatch12;
    PFND3D12DDI_CLOSECOMMANDLIST close=close12;
    PFND3D12DDI_EXECUTECOMMANDLISTS submit=execute;
    PFND3D11DDI_DISPATCH immediate=dispatch11;
    Recording r;
    Inbox inbox(1);
    Context ctx{inbox};
    D3D12DDI_HCOMMANDLIST list{&r};
    D3D12DDI_HCOMMANDQUEUE queue{&ctx};
    encode(r,Frame{});
    submit(queue,1,&list);
    require(ctx.last==Status::invalid && !ctx.inbox.pop());
    close(list);
    submit(queue,1,&list);
    require(ctx.last==Status::ok);
    compute(list,256,1,1);
    submit(queue,1,&list);
    auto captured=ctx.inbox.pop();
    require(ctx.last==Status::invalid && captured && captured->commands==layout && !ctx.inbox.pop());
    Recording device;
    immediate({&device},256,1,1);
    require(device.bad);
    device={};
    device.pipeline=Op::lights;
    device.srv=2;
    device.uav=3;
    immediate({&device},256,1,1);
    require(!device.bad && device.count==1 && device.frame.commands[0]==layout[1]);
}
}
