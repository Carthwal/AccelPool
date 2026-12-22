#pragma once
#include "../gpu.hpp"
#include <d3d11.h>
#include <optional>
#include <string>
#include <array>
#include <system_error>

namespace pool::routing {
using Text=std::wstring;
constexpr wchar_t settings[]=LR"(Software\Microsoft\DirectX\UserGpuPreferences)";
constexpr wchar_t journal[]=LR"(Software\AccelPool\Routes)";
inline void wincheck(LSTATUS error) {
    if(error!=ERROR_SUCCESS) throw std::system_error(error,std::system_category());
}
inline Text pathOf(HANDLE process) {
    Text path(32768,L'\0');
    DWORD size=DWORD(path.size());
    if(!QueryFullProcessImageNameW(process,0,path.data(),&size)) return {};
    path.resize(size);
    return path;
}
inline Text self() {
    auto path=pathOf(GetCurrentProcess());
    if(path.empty()) throw std::runtime_error("missing program path");
    return path;
}
inline bool same(LUID a,LUID b) { return a.HighPart==b.HighPart && a.LowPart==b.LowPart; }
inline Text preference(const DXGI_ADAPTER_DESC1& a) {
    wchar_t value[128]{};
    swprintf_s(value,L"SpecificAdapter=%X&%X&%X;GpuPreference=1073741824;",
               a.VendorId,a.DeviceId,a.SubSysId);
    return value;
}
struct Pair {
    DXGI_ADAPTER_DESC1 gtx{},rx{};
    Pair() {
        ComPtr<IDXGIFactory1> factory;
        DX(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        for(UINT i=0;i<64;++i) {
            ComPtr<IDXGIAdapter1> a;
            auto hr=factory->EnumAdapters1(i,&a);
            if(hr==DXGI_ERROR_NOT_FOUND) break;
            DX(hr);
            DXGI_ADAPTER_DESC1 d{};
            DX(a->GetDesc1(&d));
            if(d.Flags&(DXGI_ADAPTER_FLAG_SOFTWARE|DXGI_ADAPTER_FLAG_REMOTE)) continue;
            auto* target=d.VendorId==0x10de && wcsstr(d.Description,L"1660 SUPER")?&gtx:
                         d.VendorId==0x1002 && wcsstr(d.Description,L"RX 580")?&rx:nullptr;
            if(!target || target->VendorId) throw std::runtime_error("unexpected adapter topology; routing disabled");
            *target=d;
        }
        if(!gtx.VendorId || !rx.VendorId || same(gtx.AdapterLuid,rx.AdapterLuid))
            throw std::runtime_error("need both the GTX 1660 SUPER and RX 580");
    }
};

inline std::optional<Text> get(const wchar_t* key,const Text& name) {
    std::array<wchar_t,4096> data{};
    DWORD size=sizeof(data);
    auto rc=RegGetValueW(HKEY_CURRENT_USER,key,name.c_str(),RRF_RT_REG_SZ,nullptr,data.data(),&size);
    if(rc==ERROR_FILE_NOT_FOUND || rc==ERROR_PATH_NOT_FOUND) return {};
    wincheck(rc);
    if(size!=(wcslen(data.data())+1)*sizeof(wchar_t)) throw std::runtime_error("malformed preference value");
    return data.data();
}
inline void put(const wchar_t* key,const Text& name,const Text& value) {
    wincheck(RegSetKeyValueW(HKEY_CURRENT_USER,key,name.c_str(),REG_SZ,value.c_str(),
                              DWORD((value.size()+1)*sizeof(wchar_t))));
    if(get(key,name)!=value) throw std::runtime_error("preference readback mismatch");
}
inline void erase(const wchar_t* key,const Text& name) {
    auto rc=RegDeleteKeyValueW(HKEY_CURRENT_USER,key,name.c_str());
    if(rc!=ERROR_FILE_NOT_FOUND) wincheck(rc);
}
struct Lock {
    Handle mutex;
    Lock() {
        mutex.value=CreateMutexW(nullptr,FALSE,L"Local\\AccelPoolRouting");
        if(!mutex.value) wincheck(GetLastError());
        auto rc=WaitForSingleObject(mutex.value,0);
        if(rc!=WAIT_OBJECT_0 && rc!=WAIT_ABANDONED)
            throw std::runtime_error("another routing operation is active");
    }
    ~Lock() { ReleaseMutex(mutex.value); }
};

// Only own previously absent values. Never merge into a user's preferences.
inline bool assign(const Text& path,const Text& value,bool automatic=false) {
    if(path.empty() || get(settings,path) || get(journal,path)) return false;
    put(journal,path,automatic?L"auto:"+value:value);
    if(get(settings,path)) {
        erase(journal,path);
        return false;
    }
    put(settings,path,value);
    return true;
}
inline bool restore(const Text& path) {
    const auto ours=get(journal,path);
    if(!ours) return false;
    const auto current=get(settings,path);
    const auto saved=ours->starts_with(L"auto:")?ours->substr(5):*ours;
    if(!saved.starts_with(L"SpecificAdapter=") || (current && *current!=saved)) return false;
    if(current) erase(settings,path);
    erase(journal,path);
    return true;
}
inline std::vector<Text> owned() {
    HKEY key=nullptr;
    auto rc=RegOpenKeyExW(HKEY_CURRENT_USER,journal,0,KEY_QUERY_VALUE,&key);
    if(rc==ERROR_FILE_NOT_FOUND) return {};
    wincheck(rc);
    struct Close { HKEY key; ~Close(){RegCloseKey(key);} } close{key};
    std::vector<Text> result;
    for(DWORD i=0;i<=256;++i) {
        wchar_t name[16384]{};
        DWORD length=DWORD(std::size(name));
        rc=RegEnumValueW(key,i,name,&length,nullptr,nullptr,nullptr,nullptr);
        if(rc==ERROR_NO_MORE_ITEMS) return result;
        wincheck(rc);
        result.emplace_back(name,length);
    }
    throw std::runtime_error("routing journal too large");
}

// A new process is required: DXGI can cache the selected adapter for life.
inline int childProbe() {
    Pair pair;
    ComPtr<ID3D11Device> d11;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> a;
    DX(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                          &d11,nullptr,nullptr));
    DX(d11.As(&dxgi));
    DX(dxgi->GetAdapter(&a));
    DXGI_ADAPTER_DESC d{};
    DX(a->GetDesc(&d));
    ComPtr<ID3D12Device> d12;
    DX(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&d12)));
    auto id=d12->GetAdapterLuid();
    std::wcout<<L"D3D11="<<d.Description<<L" D3D12="<<
        (same(id,pair.gtx.AdapterLuid)?pair.gtx.Description:same(id,pair.rx.AdapterLuid)?pair.rx.Description:L"unknown")
        <<std::endl;
    if(!same(id,d.AdapterLuid)) return 12;
    if(same(id,pair.rx.AdapterLuid)) return 11;
    if(same(id,pair.gtx.AdapterLuid)) return 10;
    return 13;
}
inline DWORD launchProbe(const Text& path) {
    Text args=L"\""+path+L"\" --default-device";
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(path.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi))
        wincheck(GetLastError());
    Handle process;
    process.value=pi.hProcess;
    CloseHandle(pi.hThread);
    if(WaitForSingleObject(process.value,20000)!=WAIT_OBJECT_0)
        throw std::runtime_error("default-device test timed out");
    DWORD result=0;
    if(!GetExitCodeProcess(process.value,&result)) wincheck(GetLastError());
    return result;
}
inline void verify(const Pair& pair) {
    const auto path=self();
    if(get(settings,path) || get(journal,path)) throw std::runtime_error("router itself already has a preference");
    std::wcout<<L"Default: "<<std::flush;
    if(launchProbe(path)!=10) throw std::runtime_error("GTX is not the default; automatic changes disabled");
    for(auto* target:{&pair.rx,&pair.gtx}) {
        auto pref=preference(*target);
        std::wcout<<pref<<L" "<<std::flush;
        DWORD result=0;
        try {
            if(!assign(path,pref)) throw std::runtime_error("probe preference already set");
            result=launchProbe(path);
        } catch(...) {
            if(get(journal,path)==pref) restore(path);
            throw;
        }
        if(!restore(path) || get(settings,path)) throw std::runtime_error("probe restoration failed");
        if(result!=(target==&pair.rx?11ul:10ul))
            throw std::runtime_error("Windows did not honor the exact adapter preference; automatic changes disabled");
    }
    std::wcout<<L"Restored: "<<std::flush;
    if(launchProbe(path)!=10) throw std::runtime_error("default GPU did not return to GTX");
}
}
