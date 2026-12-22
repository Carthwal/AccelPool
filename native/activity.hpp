#pragma once
#include "preferences.hpp"
#include "routing_policy.hpp"
#include <wtsapi32.h>
#include <appmodel.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <dwmapi.h>
#include <algorithm>
#include <map>
#include <set>
#include <cwctype>

namespace pool::routing {
inline Text lower(Text text) {
    for(auto& c:text) c=std::towlower(c);
    return text;
}
inline Text basename(const Text& path) { return path.substr(path.find_last_of(L"\\/")+1); }
inline Text luidKey(const DXGI_ADAPTER_DESC1& desc) {
    wchar_t key[64]{};
    swprintf_s(key,L"_luid_0x%08x_0x%08x_phys_0",UINT(desc.AdapterLuid.HighPart),UINT(desc.AdapterLuid.LowPart));
    return key;
}
struct Usage {
    std::array<double,2> memory{},engine{};
    bool compute=false;
};
class Counters {
    struct Query {
        PDH_HQUERY value=nullptr;
        ~Query() { if(value) PdhCloseQuery(value); }
    } query;
    PDH_HCOUNTER busy=nullptr,memory=nullptr;
    std::array<Text,2> ids;
    static void checkPdh(PDH_STATUS code) {
        if(code!=ERROR_SUCCESS) throw std::runtime_error("PDH GPU counters unavailable: "+std::to_string(code));
    }
    void readCounter(PDH_HCOUNTER counter,std::map<DWORD,Usage>& result) {
        constexpr DWORD format=PDH_FMT_DOUBLE|PDH_FMT_NOCAP100;
        DWORD bytes=0,count=0;
        auto rc=PdhGetFormattedCounterArrayW(counter,format,&bytes,&count,nullptr);
        if(rc!=PDH_MORE_DATA || !bytes || bytes>16*1024*1024) throw std::runtime_error("invalid GPU counter array");
        std::vector<BYTE> data(bytes);
        auto items=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(data.data());
        checkPdh(PdhGetFormattedCounterArrayW(counter,format,&bytes,&count,items));
        size_t matches=0;
        for(DWORD i=0;i<count;++i) {
            auto& value=items[i].FmtValue;
            if(value.CStatus!=PDH_CSTATUS_VALID_DATA && value.CStatus!=PDH_CSTATUS_NEW_DATA) continue;
            auto name=lower(items[i].szName);
            if(!name.starts_with(L"pid_")) continue;
            wchar_t* tail=nullptr;
            auto pid=wcstoul(name.c_str()+4,&tail,10);
            if(!pid || pid==ULONG_MAX || *tail!=L'_') continue;
            const std::wstring_view rest(tail);
            size_t card=rest.starts_with(ids[0])?0:rest.starts_with(ids[1])?1:2;
            if(card==2) continue;
            ++matches;
            auto& usage=result[pid];
            double v=std::max(0.,value.doubleValue);
            if(counter==memory) usage.memory[card]+=v/1048576.;
            else {
                usage.engine[card]=std::max(usage.engine[card],v);
                if(v>=0.1 && (rest.find(L"engtype_compute")!=rest.npos ||
                   rest.find(L"engtype_videoencode")!=rest.npos)) usage.compute=true;
            }
        }
        if(!matches) throw std::runtime_error("no GPU samples matching adapter LUIDs");
    }
public:
    explicit Counters(const Pair& pair):ids{luidKey(pair.gtx),luidKey(pair.rx)} {
        checkPdh(PdhOpenQueryW(nullptr,0,&query.value));
        checkPdh(PdhAddEnglishCounterW(query.value,L"\\GPU Engine(*)\\Utilization Percentage",0,&busy));
        checkPdh(PdhAddEnglishCounterW(query.value,L"\\GPU Process Memory(*)\\Dedicated Usage",0,&memory));
        checkPdh(PdhCollectQueryData(query.value));
    }
    std::map<DWORD,Usage> sample() {
        checkPdh(PdhCollectQueryData(query.value));
        std::map<DWORD,Usage> data;
        readCounter(memory,data);
        readCounter(busy,data);
        return data;
    }
};

struct WindowInfo { bool visible=false,fullscreen=false; };
using Windows=std::map<DWORD,WindowInfo>;
inline BOOL CALLBACK addWindow(HWND h,LPARAM param) {
    if(!IsWindowVisible(h) || GetWindow(h,GW_OWNER) || (GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))
        return TRUE;
    DWORD pid=0,cloaked=0;
    GetWindowThreadProcessId(h,&pid);
    if(!pid || FAILED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof cloaked)) || cloaked) return TRUE;
    auto& entry=(*reinterpret_cast<Windows*>(param))[pid];
    entry.visible=true;
    if(IsIconic(h)) {
        // A minimized borderless game can look idle for the entire sample.
        if(!(GetWindowLongPtrW(h,GWL_STYLE)&WS_CAPTION)) entry.fullscreen=true;
        return TRUE;
    }
    RECT r{};
    MONITORINFO m{};
    m.cbSize=sizeof(m);
    if(GetClientRect(h,&r) && GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&m))
        entry.fullscreen|=r.right>=m.rcMonitor.right-m.rcMonitor.left-2 &&
                          r.bottom>=m.rcMonitor.bottom-m.rcMonitor.top-2;
    return TRUE;
}
inline UINT64 stamp(FILETIME t) { return (UINT64(t.dwHighDateTime)<<32)|t.dwLowDateTime; }
struct Process {
    DWORD pid=0;
    Text name,path;
    UINT64 born=0,time=0;
    bool supported=false;
};
inline bool tokenUser(HANDLE token,std::array<BYTE,512>& data) {
    DWORD size=0;
    return GetTokenInformation(token,TokenUser,data.data(),DWORD(data.size()),&size)!=FALSE;
}
inline bool ordinary(HANDLE process,const Text& path) {
    if(path.size()<7 || path.size()>16000 || path[1]!=L':' || path[2]!=L'\\') return false;
    const auto normalized=lower(path);
    wchar_t windows[MAX_PATH]{};
    UINT length=GetWindowsDirectoryW(windows,MAX_PATH);
    if(!length || length>=MAX_PATH || normalized.starts_with(lower(windows)+L"\\") ||
       !normalized.ends_with(L".exe") || normalized.find(L"\\windowsapps\\")!=Text::npos ||
       normalized.find(L"\\nvidia corporation\\")!=Text::npos ||
       normalized.find(L"\\temp\\")!=Text::npos) return false;
    UINT32 packageSize=0;
    if(GetPackageFullName(process,&packageSize,nullptr)!=APPMODEL_ERROR_NO_PACKAGE) return false;
    Handle mine,theirs;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&mine.value) ||
       !OpenProcessToken(process,TOKEN_QUERY,&theirs.value)) return false;
    alignas(TOKEN_USER) std::array<BYTE,512> a{},b{};
    TOKEN_ELEVATION elevation{};
    DWORD size=0;
    return tokenUser(mine.value,a) && tokenUser(theirs.value,b) &&
        EqualSid(reinterpret_cast<TOKEN_USER*>(a.data())->User.Sid,reinterpret_cast<TOKEN_USER*>(b.data())->User.Sid) &&
        GetTokenInformation(theirs.value,TokenElevation,&elevation,sizeof elevation,&size) && !elevation.TokenIsElevated;
}
inline Process inspect(DWORD pid,const Text& name) {
    Process p{pid,name,{}};
    Handle proc;
    proc.value=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!proc.value) return p;
    FILETIME born{},exit{},kernel{},user{};
    if(!GetProcessTimes(proc.value,&born,&exit,&kernel,&user)) return p;
    p.born=stamp(born);
    p.time=stamp(kernel)+stamp(user);
    p.path=pathOf(proc.value);
    p.supported=ordinary(proc.value,p.path);
    return p;
}
inline std::map<DWORD,Process> snapshot() {
    DWORD session=0;
    if(!ProcessIdToSessionId(GetCurrentProcessId(),&session)) wincheck(GetLastError());
    WTS_PROCESS_INFOW* list=nullptr;
    DWORD count=0;
    if(!WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE,0,1,&list,&count)) wincheck(GetLastError());
    struct Release {
        WTS_PROCESS_INFOW* items;
        ~Release() { WTSFreeMemory(items); }
    } release{list};
    std::map<DWORD,Process> result;
    for(DWORD i=0;i<count;++i) {
        DWORD pid=list[i].ProcessId;
        if(pid!=GetCurrentProcessId() && list[i].SessionId==session) {
            if(result.size()>=8192) throw std::runtime_error("too many processes");
            result.emplace(pid,inspect(pid,list[i].pProcessName?list[i].pProcessName:L"?"));
        }
    }
    return result;
}
inline std::set<Text> windowsGames() {
    std::set<Text> paths;
    constexpr auto root=LR"(System\GameConfigStore\Children)";
    HKEY key=nullptr;
    auto rc=RegOpenKeyExW(HKEY_CURRENT_USER,root,0,KEY_ENUMERATE_SUB_KEYS,&key);
    if(rc==ERROR_FILE_NOT_FOUND) return paths;
    wincheck(rc);
    struct Close { HKEY key; ~Close(){RegCloseKey(key);} } close{key};
    for(DWORD i=0;i<4096;++i) {
        wchar_t name[256]{};
        DWORD length=DWORD(std::size(name));
        rc=RegEnumKeyExW(key,i,name,&length,nullptr,nullptr,nullptr,nullptr);
        if(rc==ERROR_NO_MORE_ITEMS) return paths;
        wincheck(rc);
        auto path=get((Text(root)+L"\\"+name).c_str(),L"MatchedExeFullPath");
        if(path) paths.insert(lower(*path));
    }
    throw std::runtime_error("Windows game index too large");
}
struct App {
    Process representative;
    std::set<DWORD> pids;
    Profile profile;
    std::array<double,2> mean{};
};
using Apps=std::map<Text,App>;
inline volatile LONG stop=0;
inline constexpr wchar_t watchEvent[]=L"Local\\AccelPool.Watcher.Stop";
inline constexpr wchar_t readyEvent[]=L"Local\\AccelPool.Watcher.Ready";
inline Handle watchStop;
inline bool stopping() {
    return stop || (watchStop.value && WaitForSingleObject(watchStop.value,0)==WAIT_OBJECT_0);
}
inline BOOL WINAPI requestStop(DWORD type) {
    if(type!=CTRL_C_EVENT && type!=CTRL_BREAK_EVENT) return FALSE;
    InterlockedExchange(&stop,1);
    return TRUE;
}
inline Apps measure(const Pair& pair,unsigned seconds) {
    const auto before=snapshot();
    std::map<DWORD,WindowInfo> windows;
    std::set<DWORD> foreground;
    std::map<DWORD,Usage> peaks;
    std::map<DWORD,std::array<double,2>> sum;
    auto start=Clock::now();
    Counters counters(pair);
    for(unsigned step=0;step<=seconds;++step) {
        if(step) {
            Sleep(1000);
            if(stopping()) return {};
            for(auto& [pid,u]:counters.sample()) {
                auto& high=peaks[pid];
                for(unsigned c=0;c<2;++c) {
                    high.memory[c]=std::max(high.memory[c],u.memory[c]);
                    high.engine[c]=std::max(high.engine[c],u.engine[c]);
                    sum[pid][c]+=u.engine[c]/seconds;
                }
                high.compute|=u.compute;
            }
        }
        DWORD focus=0;
        GetWindowThreadProcessId(GetForegroundWindow(),&focus);
        foreground.insert(focus);
        if(!EnumWindows(addWindow,reinterpret_cast<LPARAM>(&windows)))
            throw std::runtime_error("window enumeration failed");
    }
    auto after=snapshot();
    auto games=windowsGames();
    const auto elapsedTicks=elapsed(start)*10*GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    Apps apps;
    for(const auto& [pid,p]:after) {
        auto key=p.path.empty()?L"#"+std::to_wstring(pid):lower(p.path);
        auto& app=apps[key];
        auto& a=app.profile;
        if(app.pids.empty()) {
            app.representative=p;
            a.supported=true;
            a.stable=true;
            a.game=games.contains(key) || key.find(L"\\steamapps\\common\\")!=Text::npos ||
                   key.find(L"\\xboxgames\\")!=Text::npos;
        }
        app.pids.insert(pid);
        auto it=before.find(pid);
        bool stable=it!=before.end() && it->second.born==p.born && it->second.path==p.path &&
                    p.time>=it->second.time && p.born;
        a.stable&=stable;
        a.supported&=p.supported;
        if(stable) a.cpu+=100.*double(p.time-it->second.time)/elapsedTicks;
        a.foreground|=foreground.contains(pid);
        if(windows[pid].visible) {
            app.representative=p;
            a.window=true;
            a.fullscreen|=windows[pid].fullscreen;
        }
        a.valid|=peaks.contains(pid);
        auto& u=peaks[pid];
        a.compute|=u.compute;
        a.gtxMiB+=u.memory[0];
        a.rxMiB+=u.memory[1];
        a.peak+=std::max(u.engine[0],u.engine[1]);
        for(unsigned c=0;c<2;++c) app.mean[c]+=sum[pid][c];
    }
    std::wcout<<L"Sample "<<seconds<<L"s: "<<after.size()<<L" session processes, "<<apps.size()<<L" groups\n";
    return apps;
}
}
