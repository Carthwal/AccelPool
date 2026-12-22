#include "live_queue.hpp"
#include "auto_rules.hpp"
#include <map>
#include <windows.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wrl/client.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <memory>
#include <cmath>
#include <set>
#include <string_view>

namespace display {
using namespace winrt::Windows::Graphics::Capture;
using Device=winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using Pixel=winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using Access=Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;
using Microsoft::WRL::ComPtr;
using winrt::check_hresult;
using winrt::check_bool;
using Clock=std::chrono::steady_clock;
using Texture=ComPtr<ID3D11Texture2D>;
using View=ComPtr<ID3D11RenderTargetView>;
constexpr auto format=DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr wchar_t className[]=L"AccelPoolDisplay";
constexpr unsigned sourceW=320, sourceH=180;
constexpr unsigned targetW=640, targetH=360;
constexpr UINT stopKey=119, toggleKey=120;
double ms(Clock::time_point start) {
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
struct Window {
    HWND hwnd;
    Window(const wchar_t* title,RECT bounds,bool transparent) {
        DWORD flags=WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW;
        if (transparent) flags|=WS_EX_LAYERED|WS_EX_TRANSPARENT;
        hwnd=CreateWindowExW(flags,className,title,WS_POPUP,bounds.left,bounds.top,
            bounds.right-bounds.left,bounds.bottom-bounds.top,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        check_bool(hwnd!=nullptr);
        if (transparent) check_bool(SetLayeredWindowAttributes(hwnd,0,255,LWA_ALPHA));
    }
    void show(bool top) const {
        check_bool(SetWindowPos(hwnd,top?HWND_TOPMOST:HWND_TOP,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW));
    }
    void hide() const { if(IsWindowVisible(hwnd)) ShowWindow(hwnd,SW_HIDE); }
    ~Window() { if (IsWindow(hwnd)) DestroyWindow(hwnd); }
};
struct Key {
    UINT id;
    Key(UINT token,UINT key):id(token) {
        if (!RegisterHotKey(nullptr,static_cast<int>(id),MOD_ALT|MOD_CONTROL|MOD_NOREPEAT,key))
            throw std::runtime_error("Ctrl+Alt+F9 or F10 is already in use. Close the other display first.");
    }
    ~Key(){ UnregisterHotKey(nullptr,static_cast<int>(id)); }
};
struct Target {
    std::set<DWORD> ids;
    std::string name,reason;
    HWND hwnd=nullptr;
    DWORD pid=0;
    long long area=0;
    static BOOL CALLBACK consider(HWND h,LPARAM param) {
        auto& t=*reinterpret_cast<Target*>(param);
        DWORD pid=0;
        GetWindowThreadProcessId(h,&pid);
        RECT rc{};
        if(!t.ids.contains(pid) || !IsWindowVisible(h) || GetWindow(h,GW_OWNER) ||
           !GetClientRect(h,&rc) || rc.right<320 || rc.bottom<180) return TRUE;
        const auto pixels=1LL*rc.right*rc.bottom;
        if(pixels>t.area) { t.hwnd=h; t.pid=pid; t.area=pixels; }
        return TRUE;
    }
    void find(bool rust) {
        winrt::handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0)};
        if (!snapshot) winrt::throw_last_error();
        PROCESSENTRY32W entry{};
        entry.dwSize=sizeof entry;
        check_bool(Process32FirstW(snapshot.get(),&entry));
        do {
            auto is=[&](const wchar_t* name){return _wcsicmp(name,entry.szExeFile)==0;};
            if (rust ? is(L"RustClient.exe") :
                (is(L"Bodycam-Win64-Shipping.exe") || is(L"Bodycam.exe"))) ids.insert(entry.th32ProcessID);
        } while(Process32NextW(snapshot.get(),&entry));
        check_bool(EnumWindows(consider,reinterpret_cast<LPARAM>(this)));
        if(!hwnd) throw std::runtime_error("No matching game window. Open the selected game in borderless mode first.");
    }
    bool exists() const {
        DWORD actual=0;
        return GetWindowThreadProcessId(hwnd,&actual) && actual==pid;
    }
};

struct Discovery {
    std::map<DWORD,std::string> processes;
    std::set<DWORD> withSurface;
    std::vector<HWND> windows;
    std::map<HWND,Target> matches;
    std::set<std::string> previous;
    std::set<HWND> fixtures;
    bool testing=false,overflow=false;
    static BOOL CALLBACK collect(HWND h,LPARAM p) noexcept {
        auto& self=*reinterpret_cast<Discovery*>(p);
        if(!IsWindowVisible(h) || IsIconic(h) || h==GetConsoleWindow()) return TRUE;
        DWORD pid=0;
        GetWindowThreadProcessId(h,&pid);
        if(self.testing) {
            if(pid!=GetCurrentProcessId() || !self.fixtures.contains(h)) return TRUE;
        } else if(pid==GetCurrentProcessId()) return TRUE;
        if(self.windows.size()>=4096) { self.overflow=true; return FALSE; }
        self.windows.push_back(h);
        return TRUE;
    }
    void scan() {
        windows.clear();
        windows.reserve(4096);
        overflow=false;
        if(!EnumWindows(collect,reinterpret_cast<LPARAM>(this))) {
            if(overflow) throw std::runtime_error("too many visible windows");
            winrt::throw_last_error();
        }
        processes.clear();
        withSurface.clear();
        winrt::handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0)};
        if(!snapshot) winrt::throw_last_error();
        PROCESSENTRY32W e{};
        e.dwSize=sizeof e;
        check_bool(Process32FirstW(snapshot.get(),&e));
        do {
            if(!testing || e.th32ProcessID==GetCurrentProcessId())
                processes.emplace(e.th32ProcessID,winrt::to_string(e.szExeFile));
        } while(Process32NextW(snapshot.get(),&e));
        if(GetLastError()!=ERROR_NO_MORE_FILES) winrt::throw_last_error();
        matches.clear();
        std::set<std::string> current;
        for(HWND h:windows) {
            DWORD pid=0;
            GetWindowThreadProcessId(h,&pid);
            if(!pid) continue;
            DWORD cloaked=0;
            if(FAILED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof cloaked)) || cloaked) continue;
            RECT client{};
            if(!GetClientRect(h,&client)) continue;
            wchar_t cls[256]{};
            GetClassNameW(h,cls,256);
            // Exclude desktop furniture, not Explorer file windows or other
            // apps sharing a process with a system surface.
            const bool desktop=h==GetDesktopWindow() || h==GetShellWindow() ||
                !wcscmp(cls,L"Shell_TrayWnd") || !wcscmp(cls,L"Shell_SecondaryTrayWnd") ||
                !wcscmp(cls,L"WorkerW") || !wcscmp(cls,L"#32768") || !wcscmp(cls,L"tooltips_class32");
            WindowState state{!testing && pid==GetCurrentProcessId(),desktop,IsWindowVisible(h)!=0,
                              IsIconic(h)!=0,cloaked!=0,client.right,client.bottom};
            if(!state.hasSurface()) continue;
            withSurface.insert(pid);
            std::string name=processes.contains(pid)?processes.at(pid):"PID "+std::to_string(pid);
            const char* why=testing?"local test":"window";
            Target t;
            t.hwnd=h;
            t.pid=pid;
            t.name=name;
            t.reason=why;
            matches.emplace(h,t);
            current.insert(name+" ("+why+")");
        }
        if(current!=previous) {
            for(const auto& name:current) if(!previous.contains(name)) std::cout<<"Detected "<<name<<std::endl;
            for(const auto& name:previous) if(!current.contains(name)) std::cout<<"No longer visible: "<<name<<std::endl;
            previous=std::move(current);
        }
    }
};

constexpr char hlsl[]=R"(
Texture2D<float4> tex:register(t0);
SamplerState linearClamp:register(s0);
cbuffer Control:register(b0) { float4 control; }
struct V { float4 pos:SV_Position; float2 uv:TEXCOORD0; };
V vs(uint id:SV_VertexID) {
    V v;
    v.uv=float2((id<<1)&2,id&2);
    v.pos=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);
    return v;
}
float4 pattern(V v):SV_Target {
    uint2 p=(uint2)v.pos.xy;
    return float4(((p.x/40)%2)*0.5+0.25,((p.y/30)%2)*0.5+0.25,control.x,1);
}
float4 sharpen(V v):SV_Target {
    float2 d=control.xy;
    float3 c=tex.Sample(linearClamp,v.uv).rgb;
    float3 a=tex.Sample(linearClamp,v.uv+float2(d.x,0)).rgb;
    float3 b=tex.Sample(linearClamp,v.uv-float2(d.x,0)).rgb;
    float3 e=tex.Sample(linearClamp,v.uv+float2(0,d.y)).rgb;
    float3 f=tex.Sample(linearClamp,v.uv-float2(0,d.y)).rgb;
    float3 delta=c-(a+b+e+f)*0.25;
    return float4(saturate(c+clamp(delta*0.65,-0.08,0.08)),1);
}
)";
ComPtr<ID3DBlob> compile(const char* entry,const char* profile) {
    ComPtr<ID3DBlob> code,diag;
    HRESULT hr=D3DCompile(hlsl,sizeof hlsl-1,"display",nullptr,nullptr,entry,profile,
        D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&diag);
    if (diag) std::cerr<<static_cast<const char*>(diag->GetBufferPointer());
    check_hresult(hr);
    return code;
}
struct Renderer {
    ComPtr<IDXGIFactory1> factory;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants;
    explicit Renderer(bool source) {
        check_hresult(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIAdapter1> adapter;
        for(UINT i=0;i<64;++i) {
            ComPtr<IDXGIAdapter1> candidate;
            HRESULT hr=factory->EnumAdapters1(i,&candidate);
            if(hr==DXGI_ERROR_NOT_FOUND) break;
            check_hresult(hr);
            DXGI_ADAPTER_DESC1 desc{};
            check_hresult(candidate->GetDesc1(&desc));
            if(desc.VendorId==(source ? 0x10deu : 0x1002u) &&
               wcsstr(desc.Description,source?L"1660 SUPER":L"RX 580")) {
                adapter=candidate;
                std::cout<<(source?"Source: ":"Post-processing: ")<<winrt::to_string(desc.Description)<<std::endl;
                break;
            }
        }
        if(!adapter) throw std::runtime_error(source?"GTX 1660 SUPER unavailable":"RX 580 unavailable");
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check_hresult(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,&level,1,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
        auto v=compile("vs","vs_5_0"),p=compile(source?"pattern":"sharpen","ps_5_0");
        check_hresult(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs));
        check_hresult(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&ps));
        D3D11_SAMPLER_DESC sm{};
        sm.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sm.AddressU=sm.AddressV=sm.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sm.ComparisonFunc=D3D11_COMPARISON_NEVER;
        sm.MaxAnisotropy=1;
        check_hresult(dev->CreateSamplerState(&sm,&sampler));
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth=16;
        cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check_hresult(dev->CreateBuffer(&cb,nullptr,&constants));
    }
    Texture texture(UINT w,UINT h,UINT flags) const {
        D3D11_TEXTURE2D_DESC td{};
        td.Width=w; td.Height=h; td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=format;
        td.BindFlags=flags;
        if(!flags) { td.Usage=D3D11_USAGE_STAGING; td.CPUAccessFlags=D3D11_CPU_ACCESS_READ; }
        Texture t;
        check_hresult(dev->CreateTexture2D(&td,nullptr,&t));
        return t;
    }
    void draw(const View& dst,const D3D11_VIEWPORT& vp,float x,float y,ID3D11ShaderResourceView* tex=nullptr) {
        float params[4]{x,y,0,0};
        ctx->UpdateSubresource(constants.Get(),0,nullptr,params,0,0);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.Get(),nullptr,0);
        ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
        ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->PSSetShaderResources(0,1,&tex);
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetRenderTargets(1,dst.GetAddressOf(),nullptr);
        const float black[]{0,0,0,1};
        ctx->ClearRenderTargetView(dst.Get(),black);
        ctx->Draw(3,0);
        tex=nullptr;
        ctx->PSSetShaderResources(0,1,&tex);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
    }
};
struct Screen {
    ComPtr<IDXGISwapChain> swap;
    Texture buffer;
    View view;
    Screen(Renderer& r,HWND window,UINT w,UINT h) {
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width=w;
        desc.BufferDesc.Height=h;
        desc.BufferDesc.Format=format;
        desc.SampleDesc.Count=1;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow=window;
        desc.Windowed=TRUE;
        desc.BufferCount=2;
        desc.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
        check_hresult(r.factory->CreateSwapChain(r.dev.Get(),&desc,&swap));
        check_hresult(r.factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER));
        check_hresult(swap->GetBuffer(0,IID_PPV_ARGS(&buffer)));
        check_hresult(r.dev->CreateRenderTargetView(buffer.Get(),nullptr,&view));
    }
    void present(){ check_hresult(swap->Present(0,0)); }
};
struct Capture {
    Device device{nullptr};
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession session{nullptr};
    winrt::Windows::Graphics::SizeInt32 size{};
    static constexpr auto pixel=Pixel::B8G8R8A8UIntNormalized;
    std::shared_ptr<winrt::handle> ready;
    winrt::event_token onFrame{};
    Capture(Renderer& r,HWND source) {
        if(!GraphicsCaptureSession::IsSupported()) throw std::runtime_error("Windows Graphics Capture is unavailable");
        ComPtr<IDXGIDevice> dxgi;
        check_hresult(r.dev.As(&dxgi));
        winrt::com_ptr<IInspectable> inspectable;
        check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(),inspectable.put()));
        device=inspectable.as<Device>();
        auto factory=winrt::get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
        check_hresult(factory->CreateForWindow(source,winrt::guid_of<GraphicsCaptureItem>(),winrt::put_abi(item)));
        size=item.Size();
        validate(size);
        pool=Direct3D11CaptureFramePool::CreateFreeThreaded(device,pixel,3,size);
        ready=std::make_shared<winrt::handle>(CreateEventW(nullptr,FALSE,FALSE,nullptr));
        check_bool(bool(*ready));
        onFrame=pool.FrameArrived([signal=ready](auto const&,auto const&) noexcept { SetEvent(signal->get()); });
        session=pool.CreateCaptureSession(item);
        session.IsCursorCaptureEnabled(false);
        session.StartCapture();
    }
    static void validate(winrt::Windows::Graphics::SizeInt32 s) {
        if(s.Width<1 || s.Height<1 || s.Width>8192 || s.Height>8192 || 1LL*s.Width*s.Height>16777216)
            throw std::runtime_error("window size outside supported range");
    }
    ~Capture() {
        try { pool.FrameArrived(onFrame); session.Close(); pool.Close(); }
        catch(const winrt::hresult_error& e) { std::cerr<<"Capture shutdown: "<<winrt::to_string(e.message())<<'\n'; }
    }
};
struct Slot {
    Texture input,output;
    ComPtr<ID3D11ShaderResourceView> srv;
    View view;
    uint64_t ticket=0;
    Clock::time_point start{};
    void init(Renderer& r,UINT w,UINT h,UINT ow,UINT oh) {
        input=r.texture(w,h,D3D11_BIND_SHADER_RESOURCE);
        output=r.texture(ow,oh,D3D11_BIND_RENDER_TARGET);
        check_hresult(r.dev->CreateShaderResourceView(input.Get(),nullptr,srv.ReleaseAndGetAddressOf()));
        check_hresult(r.dev->CreateRenderTargetView(output.Get(),nullptr,view.ReleaseAndGetAddressOf()));
    }
};
struct Proof {
    Renderer gtx{true};
    Window source{L"AccelPool - GTX source",{48,64,48+sourceW,64+sourceH},false};
    Screen screen{gtx,source.hwnd,sourceW,sourceH};
    Texture staging;
    unsigned sent=0,checked=0,recaptured=0;
    std::unique_ptr<Capture> monitor;
    std::set<unsigned> codes;
    Clock::time_point last{};
    explicit Proof(Renderer& rx):staging(rx.texture(targetW,targetH,0)) {
        source.show(false);
        update();
    }
    void update() {
        if(ms(last)<16) return;
        last=Clock::now();
        float level=float(50+((sent++*3)%150))/255.0f;
        gtx.draw(screen.view,{0,0,float(sourceW),float(sourceH),0,1},level,0);
        screen.present();
    }
    static float stripe(float p,int step,int limit) {
        auto channel=[=](int x) { return (std::clamp(x,0,limit-1)/step)%2 ? 191.f : 64.f; };
        int x=static_cast<int>(std::floor(p));
        float f=p-float(x);
        return (1-f)*channel(x)+f*channel(x+1);
    }
    static int filtered(int dst,int step,int limit) {
        const float p=(float(dst)+0.5f)*0.5f-0.5f;
        const float c=stripe(p,step,limit);
        return int(std::round(c+0.65f*(2*c-stripe(p-1,step,limit)-stripe(p+1,step,limit))*0.25f));
    }
    void verify(Renderer& r,ID3D11Texture2D* frame) {
        r.ctx->CopyResource(staging.Get(),frame);
        D3D11_MAPPED_SUBRESOURCE map{};
        check_hresult(r.ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
        const auto* data=static_cast<const BYTE*>(map.pData);
        const int code=data[map.RowPitch*100+400];
        unsigned errors=0;
        for(unsigned y=0;y<targetH;++y) {
            int green=filtered(int(y),30,sourceH);
            for(unsigned x=0;x<targetW;++x) {
                const auto* px=data+y*map.RowPitch+4*x;
                if(std::abs(px[2]-filtered(int(x),40,sourceW))>3 ||
                   std::abs(px[1]-green)>3 || std::abs(px[0]-code)>2) ++errors;
            }
        }
        r.ctx->Unmap(staging.Get(),0);
        if(errors || code<48 || code>201)
            throw std::runtime_error("local pixel check failed: mismatches="+std::to_string(errors)+" blue="+std::to_string(code));
        codes.insert(unsigned(code));
        ++checked;
    }
    void checkWindow(Renderer& r,HWND hwnd) {
        if (!monitor) monitor=std::make_unique<Capture>(r,hwnd);
        auto frame=monitor->pool.TryGetNextFrame();
        if (!frame) return;
        auto access=frame.Surface().as<Access>();
        Texture tex;
        check_hresult(access->GetInterface(IID_PPV_ARGS(&tex)));
        auto sz=frame.ContentSize();
        if(sz.Width!=int(targetW) || sz.Height!=int(targetH)) throw std::runtime_error("display size changed");
        verify(r,tex.Get());
        --checked;
        ++recaptured;
        frame.Close();
    }
};
struct Session {
    Renderer rx{false};
    winrt::handle completed{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    ComPtr<ID3D11DeviceContext4> timeline;
    ComPtr<ID3D11Fence> fence;
    std::unique_ptr<Proof> proof;
    Target target;
    std::unique_ptr<Window> output;
    std::unique_ptr<Screen> screen;
    std::unique_ptr<Capture> capture;
    Ring ring;
    std::array<Slot,3> slots{};
    D3D11_VIEWPORT vp{};
    UINT ow=0,oh=0;
    uint64_t shown=0,discarded=0,skipped=0,accepted=0;
    bool paused=false,fixture=false,follow=false;
    RECT placement{};
    static RECT boundsOf(HWND h) {
        RECT r{};
        if(FAILED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof r)))
            check_bool(GetWindowRect(h,&r));
        return r;
    }
    bool moved() const {
        RECT r{};
        if(FAILED(DwmGetWindowAttribute(target.hwnd,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof r)) &&
           !GetWindowRect(target.hwnd,&r)) return true;
        return !EqualRect(&placement,&r);
    }
    Texture sample;
    int expectedBlue=0;
    double total=0,maxAge=0;
    Clock::time_point lastFrame=Clock::now();
    void configure() {
        const auto w=UINT(capture->size.Width),h=UINT(capture->size.Height);
        const float scale=std::min(float(ow)/float(w),float(oh)/float(h));
        const float vw=float(w)*scale,vh=float(h)*scale;
        vp={(float(ow)-vw)*0.5f,(float(oh)-vh)*0.5f,vw,vh,0,1};
        for(auto& slot:slots) slot.init(rx,w,h,ow,oh);
    }
    explicit Session(std::string_view mode,const Target* selected=nullptr) {
        check_bool(bool(completed));
        ComPtr<ID3D11Device5> dev5;
        check_hresult(rx.dev.As(&dev5));
        check_hresult(rx.ctx.As(&timeline));
        check_hresult(dev5->CreateFence(0,D3D11_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
        RECT bounds{};
        if(mode=="display-test") {
            proof=std::make_unique<Proof>(rx);
            target.hwnd=proof->source.hwnd;
            target.pid=GetCurrentProcessId();
            bounds={384,64,384+targetW,64+targetH};
        } else if (mode=="auto-test" && selected) {
            target=*selected;
            fixture=true;
            bounds={384,64,384+targetW,64+targetH};
            sample=rx.texture(targetW,targetH,0);
        } else {
            if(selected) target=*selected;
            else target.find(mode=="rust");
            MONITORINFO mon{};
            mon.cbSize=sizeof mon;
            check_bool(GetMonitorInfoW(MonitorFromWindow(target.hwnd,MONITOR_DEFAULTTONEAREST),&mon));
            follow=selected!=nullptr;
            bounds=follow?boundsOf(target.hwnd):mon.rcMonitor;
            placement=bounds;
        }
        ow=UINT(bounds.right-bounds.left);
        oh=UINT(bounds.bottom-bounds.top);
        Capture::validate({int(ow),int(oh)});
        output=std::make_unique<Window>(L"AccelPool - RX display",bounds,true);
        screen=std::make_unique<Screen>(rx,output->hwnd,ow,oh);
        if(!target.exists() || (selected && !active())) throw std::runtime_error("window changed during capture setup");
        capture=std::make_unique<Capture>(rx,target.hwnd);
        configure();
        lastFrame=Clock::now();
        std::cout<<"Source "<<capture->size.Width<<" x "<<capture->size.Height
                 <<"  |  RX output "<<ow<<" x "<<oh<<"  |  3 slots"<<std::endl;
    }
    ~Session() {
        // The verifier also captures our output HWND. Disconnect both producers
        // while both HWNDs and their graphics devices are still alive.
        if(proof) proof->monitor.reset();
        capture.reset();
    }
    bool active() const {
        return proof || fixture || (!paused && !IsIconic(target.hwnd) && GetForegroundWindow()==target.hwnd);
    }
    bool complete(const Slot& slot) {
        auto value=fence->GetCompletedValue();
        if(value==UINT64_MAX) throw std::runtime_error("RX 580 device lost");
        return value>=slot.ticket;
    }
    void drain() {
        const auto start=Clock::now();
        while(ring.count()) {
            auto& s=slots[ring.front()];
            if(!complete(s)) {
                if(ms(start)>3000) throw std::runtime_error("Radeon queue drain timed out");
                Sleep(1);
                continue;
            }
            ring.retire(s.ticket);
            ++discarded;
        }
    }
    void acquire() {
        Direct3D11CaptureFrame newest{nullptr};
        for(unsigned i=0;i<3;++i) {
            auto f=capture->pool.TryGetNextFrame();
            if(!f) break;
            if(newest) { newest.Close(); ++skipped; }
            newest=std::move(f);
        }
        if(!newest) return;
        if(!active() || ring.full()) { newest.Close(); ++skipped; return; }
        auto size=newest.ContentSize();
        if(size.Width!=capture->size.Width || size.Height!=capture->size.Height) {
            newest.Close();
            ++skipped;
            if(size.Width<1 || size.Height<1) return;
            output->hide();
            drain();
            Capture::validate(size);
            capture->pool.Recreate(capture->device,Capture::pixel,3,size);
            capture->size=size;
            configure();
            return;
        }
        auto& s=slots[ring.available()];
        s.start=Clock::now();
        auto access=newest.Surface().as<Access>();
        Texture tex;
        check_hresult(access->GetInterface(IID_PPV_ARGS(&tex)));
        D3D11_TEXTURE2D_DESC td{};
        tex->GetDesc(&td);
        if(td.Width!=UINT(size.Width) || td.Height!=UINT(size.Height) || td.Format!=format)
            throw std::runtime_error("capture texture changed unexpectedly");
        rx.ctx->CopyResource(s.input.Get(),tex.Get());
        rx.draw(s.view,vp,1.f/float(td.Width),1.f/float(td.Height),s.srv.Get());
        s.ticket=ring.commit();
        check_hresult(timeline->Signal(fence.Get(),s.ticket));
        rx.ctx->Flush();
        check_hresult(fence->SetEventOnCompletion(s.ticket,completed.get()));
        ++accepted;
        newest.Close();
        lastFrame=s.start;
    }
    void present() {
        // The test delays its first consumption to exercise all three slots.
        if(proof && accepted<3 && ms(lastFrame)<500) return;
        Slot* latest=nullptr;
        while(ring.count()) {
            auto& s=slots[ring.front()];
            if(!complete(s)) {
                if(ms(s.start)>3000) throw std::runtime_error("Radeon post-processing timeout");
                break;
            }
            if(proof) proof->verify(rx,s.output.Get());
            if(latest) ++discarded;
            latest=&s;
            ring.retire(s.ticket);
        }
        if(!latest) return;
        if(!active()) { ++discarded; return; }
        if(fixture) {
            rx.ctx->CopyResource(sample.Get(),latest->output.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check_hresult(rx.ctx->Map(sample.Get(),0,D3D11_MAP_READ,0,&mapped));
            const int code=static_cast<BYTE*>(mapped.pData)[mapped.RowPitch*100+400];
            rx.ctx->Unmap(sample.Get(),0);
            if(std::abs(code-expectedBlue)>3) throw std::runtime_error("wrong source after window switch");
        }
        rx.ctx->CopyResource(screen->buffer.Get(),latest->output.Get());
        if(!IsWindowVisible(output->hwnd)) output->show(!proof && !fixture);
        screen->present();
        auto age=ms(latest->start);
        total+=age;
        maxAge=std::max(age,maxAge);
        ++shown;
        if(proof && shown>=4) proof->checkWindow(rx,output->hwnd);
    }
};

// The test changes a synthetic foreground handle so it never takes keyboard
// focus from the desktop. Enumeration and capture still use real HWNDs.
struct TestWindows {
    Renderer gtx{true};
    Window a{L"AccelPool A",{32,64,352,244},false};
    Window b{L"AccelPool B",{32,264,352,444},false};
    Screen first{gtx,a.hwnd,320,180},second{gtx,b.hwnd,320,180};
    unsigned step=0;
    Clock::time_point last{};
    HWND foreground() const {
        if(step==1 || step==5) return a.hwnd;
        if(step>=2 && step<=4) return b.hwnd;
        return nullptr;
    }
    void draw() {
        if(ms(last)<16) return;
        last=Clock::now();
        for(auto* screen:{&first,&second}) {
            gtx.draw(screen->view,{0,0,320,180,0,1},screen==&first?0.25f:0.75f,0);
            screen->present();
        }
    }
};

int automatic(bool test,const std::filesystem::path& dir) {
    Discovery discovery;
    discovery.testing=test;
    std::unique_ptr<TestWindows> fixture;
    if(test) {
        fixture=std::make_unique<TestWindows>();
        discovery.fixtures={fixture->a.hwnd,fixture->b.hwnd};
    }
    if(!GraphicsCaptureSession::IsSupported()) throw std::runtime_error("Windows Graphics Capture is unavailable");
    std::ofstream log;
    log.exceptions(std::ios::failbit|std::ios::badbit);
    log.open(dir/"auto.txt");
    std::cout<<"AccelPool 0.5 | Any application - external display only\n"
             <<"External filtering only. Capture can add latency and reduce game FPS.\n"
             <<"Ctrl+Alt+F10 pause/resume    Ctrl+Alt+F9 stop\n"
             <<"Following the foreground app. No internal rendering jobs are redirected.\n"<<std::flush;
    bool quit=false,paused=false;
    HWND lastWindow=nullptr;
    Focus focus;
    RECT lastBounds{};
    std::unique_ptr<Session> app;
    const auto start=Clock::now();
    auto stepStart=start,report=start;
    uint64_t scanAt=0,retryAt=0,frames=0;
    unsigned starts=0;
    auto detach=[&] {
        if(!app) return;
        app->output->hide();
        app->drain();
        if(app->accepted!=app->shown+app->discarded) throw std::runtime_error("automatic frame accounting mismatch");
        log<<"session="<<starts<<" presented="<<app->shown<<" submitted="<<app->accepted
           <<" discarded="<<app->discarded<<" skipped="<<app->skipped<<" peak_slots="<<app->ring.peak<<std::endl;
        frames+=app->shown;
        app.reset();
        std::cout<<"Capture stopped. "<<(paused?"Paused.":"Watching for an app.")<<std::endl;
    };
    while(!quit) {
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if(msg.message==WM_QUIT || (msg.message==WM_HOTKEY && msg.wParam==stopKey)) quit=true;
            if(msg.message==WM_HOTKEY && msg.wParam==toggleKey && !test) {
                paused=!paused;
                std::cout<<(paused?"Auto paused":"Auto resumed")<<std::endl;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if(quit) break;
        if(test) {
            if(ms(start)>20000) throw std::runtime_error("automatic switching timeout");
            const unsigned phase=fixture->step;
            const bool idle=phase==0 || phase==3 || phase==6;
            if((idle && !app && ms(stepStart)>250) || (!idle && app && app->shown>=8 && app->target.hwnd==fixture->foreground())) {
                if(phase==6) break;
                ++fixture->step;
                stepStart=Clock::now();
                paused=fixture->step==3;
                if(fixture->step==1) { fixture->a.show(false); fixture->b.show(false); }
                if(fixture->step==6) { fixture->a.hide(); fixture->b.hide(); }
                scanAt=0;
            }
            fixture->draw();
        }
        const uint64_t now=GetTickCount64();
        HWND fg=test?fixture->foreground():GetForegroundWindow();
        if(app && (paused || fg!=app->target.hwnd || !app->target.exists() ||
            !IsWindowVisible(fg) || IsIconic(fg) || !IsWindow(app->output->hwnd))) detach();
        if(now>=scanAt || fg!=lastWindow) {
            discovery.scan();
            scanAt=now+1500;
            if(fg!=lastWindow) retryAt=0;
            lastWindow=fg;
        }
        const auto match=discovery.matches.find(fg);
        const Target* selected=!paused && match!=discovery.matches.end() && match->second.exists() ?
            &match->second : nullptr;
        if(app && (!selected || selected->pid!=app->target.pid ||
           (app->follow && app->moved()))) {
            detach();
            focus={};
        }
        // Avoid rebuilding the Radeon device during every step of a drag.
        if(selected && !app) {
            RECT bounds{};
            if(!GetWindowRect(fg,&bounds)) selected=nullptr;
            else if(!EqualRect(&lastBounds,&bounds)) {
                lastBounds=bounds;
                focus={};
            }
        }
        const bool stable=focus.stable(reinterpret_cast<uintptr_t>(selected?fg:nullptr),now);
        auto recover=[&] {
            if(app) { app->output->hide(); app.reset(); }
            retryAt=GetTickCount64()+5000;
            scanAt=0;
            std::cerr<<"Waiting 5 seconds before retrying this window. Switch apps or press Ctrl+Alt+F9 to exit."<<std::endl;
        };
        try {
            if(!app && stable && now>=retryAt && selected) {
                std::cout<<"Starting "<<selected->name<<" ("<<selected->reason<<")"<<std::endl;
                app=std::make_unique<Session>(test?"auto-test":"auto",selected);
                if(test) app->expectedBlue=fg==fixture->a.hwnd?64:191;
                ++starts;
                report=Clock::now();
            }
            if(app) {
                const bool first=app->shown==0;
                app->acquire();
                app->present();
                if(first && app->shown && !test) std::cout<<"First frame displayed."<<std::endl;
                if(ms(app->lastFrame)>1000) app->output->hide();
                if(!app->shown && ms(app->lastFrame)>5000) throw std::runtime_error("no frames from selected window");
                if(ms(report)>5000) {
                    std::cout<<app->target.name<<"  presented="<<app->shown
                             <<"  skipped="<<app->skipped+app->discarded<<std::endl;
                    report=Clock::now();
                }
            }
        } catch(const winrt::hresult_error& e) {
            if(test) throw;
            std::cerr<<"Capture unavailable: "<<winrt::to_string(e.message())<<std::endl;
            recover();
        } catch(const std::runtime_error& e) {
            if(test) throw;
            std::cerr<<"Capture unavailable: "<<e.what()<<std::endl;
            recover();
        }
        HANDLE events[2]{};
        if(app) { events[0]=app->capture->ready->get(); events[1]=app->completed.get(); }
        if(MsgWaitForMultipleObjectsEx(app?2:0,events,test?8u:app?40u:100u,QS_ALLINPUT,MWMO_INPUTAVAILABLE)==WAIT_FAILED)
            winrt::throw_last_error();
    }
    detach();
    if(test && (fixture->step!=6 || starts!=4 || frames<32 || !discovery.matches.empty()))
        throw std::runtime_error("incomplete automatic switching test");
    log<<"sessions="<<starts<<" total_presented="<<frames<<std::endl;
    log.close();
    std::cout<<"Stopped after "<<starts<<" sessions and "<<frames<<" presentations."<<std::endl;
    return 0;
}

int runDisplay(std::string_view mode,const std::filesystem::path& dir) {
    if(mode=="list") {
        Discovery discovery;

        discovery.scan();
        std::cout<<"\nRunning processes (PID, visible surface, executable)\n";
        for(const auto& [pid,name]:discovery.processes)
            std::cout<<pid<<"  "<<(discovery.withSurface.contains(pid)?"window  ":"--      ")<<name<<'\n';
        std::cout<<"Processes: "<<discovery.processes.size()<<"  |  App windows: "<<discovery.matches.size()
                 <<". No capture started."<<std::endl;
        return 0;
    }
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=className;
    wc.lpfnWndProc=DefWindowProcW;
    check_bool(RegisterClassW(&wc)!=0);
    Key stop(stopKey,VK_F9),toggle(toggleKey,VK_F10);
    if(mode=="auto" || mode=="auto-test") return automatic(mode=="auto-test",dir);
    Session app(mode);
    std::cout<<"Ctrl+Alt+F9 stops. Ctrl+Alt+F10 pauses or resumes. Return to the game for live output."<<std::endl;
    auto start=Clock::now(),report=start;
    bool quit=false;
    while(!quit && app.target.exists() && IsWindow(app.output->hwnd)) {
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if(msg.message==WM_QUIT || (msg.message==WM_HOTKEY && msg.wParam==stopKey)) quit=true;
            if(msg.message==WM_HOTKEY && msg.wParam==toggleKey && !app.proof) app.paused=!app.paused;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if(quit || !app.target.exists() || !IsWindow(app.output->hwnd)) break;
        if(app.proof) {
            if(app.shown>=60) break;
            if(ms(start)>15000) throw std::runtime_error("display test timed out");
            app.proof->update();
        }
        if(!app.active() || ms(app.lastFrame)>1000) app.output->hide();
        app.acquire();
        app.present();
        if(ms(report)>3000) {
            std::cout<<(app.active()?"Live":"Hidden")<<"  presented="<<app.shown
                     <<"  skipped="<<app.skipped+app.discarded<<"  peak queue="<<app.ring.peak<<std::endl;
            report=Clock::now();
        }
        HANDLE events[]{app.capture->ready->get(),app.completed.get()};
        const DWORD delay=app.proof?8u:50u;
        if(MsgWaitForMultipleObjectsEx(2,events,delay,QS_ALLINPUT,MWMO_INPUTAVAILABLE)==WAIT_FAILED)
            winrt::throw_last_error();
    }
    app.drain();
    if(app.proof) app.proof->monitor.reset();
    app.capture.reset();
    app.output->hide();
    if(app.accepted!=app.shown+app.discarded) throw std::runtime_error("display accounting mismatch");
    if(app.proof && (app.shown<60 || app.proof->codes.size()<10 || app.ring.peak!=3 || app.proof->recaptured<10))
        throw std::runtime_error("incomplete local display verification");
    std::ofstream log;
    log.exceptions(std::ios::failbit|std::ios::badbit);
    log.open(dir/"display.txt");
    log<<"mode="<<mode<<"\nsubmitted="<<app.accepted<<"\npresented="<<app.shown<<"\npeak_slots="<<app.ring.peak
       <<"\ndiscarded="<<app.discarded<<"\nskipped="<<app.skipped<<"\n";
    if(app.shown) log<<"mean_submit_to_present_ms="<<app.total/double(app.shown)<<"\nmax_submit_to_present_ms="<<app.maxAge<<"\n";
    if(app.proof) log<<"pixel_checked="<<app.proof->checked<<"\ndistinct_colors="<<app.proof->codes.size()<<"\n";
    if(app.proof) log<<"window_checks="<<app.proof->recaptured<<"\n";
    log.close();
    std::cout<<"Submitted "<<app.accepted<<"  presented "<<app.shown<<"  peak slots "<<app.ring.peak<<std::endl;
    if(app.proof) std::cout<<"Checked "<<app.proof->checked<<" GPU frames and "<<app.proof->recaptured<<" displayed frames"<<std::endl;
    if(!app.shown) throw std::runtime_error("no frames presented");
    return 0;
}
}
int live(std::string_view mode,const std::filesystem::path& dir) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        winrt::check_bool(SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2));
        int result=display::runDisplay(mode,dir);
        winrt::uninit_apartment();
        if(mode=="display-test") std::cout<<"PASS - local DirectX display test"<<std::endl;
        if(mode=="auto-test") std::cout<<"PASS - automatic window switching"<<std::endl;
        return result;
    } catch(const winrt::hresult_error& e) {
        std::cerr<<"Windows display error 0x"<<std::hex<<unsigned(e.code().value)<<": "<<winrt::to_string(e.message())<<std::endl;
        return 1;
    }
}
