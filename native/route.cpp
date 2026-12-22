#include "activity.hpp"
#include <iomanip>
using pool::Handle;
using namespace pool::routing;

namespace {
void help() {
    std::wcout<<LR"(AccelPool | Background GPU routing
  scan              Sample desktop processes; no changes (default)
  inspect PID       Show one running app and its GPU group
  monitor           Sample managed apps and desktop for 10 seconds; no changes
  verify            Verify default, Radeon, GTX and restoration in new processes
  apply             Set next-launch preferences for eligible background apps
  watch             Repeat automatic decisions until Ctrl+C; no startup service
  stop              Stop the watcher in this session, keeping GPU preferences
  rx PID | gtx PID  Set an ordinary desktop app's next-launch preference
  status            List preferences owned by AccelPool
  undo [PID]        Restore one running app or all managed paths, including closed apps
Existing user choices and core Windows processes are left alone. This does not
move running processes, change audio routing, close programs or restart Windows.
)";
}
DWORD pidFrom(const Text& text) {
    if(text.empty() || text.size()>10 || text.find_first_not_of(L"0123456789")!=Text::npos)
        throw std::invalid_argument("expected a numeric PID");
    auto id=std::stoul(text);
    if(!id || id==GetCurrentProcessId()) throw std::invalid_argument("invalid target");
    return id;
}
bool watcher(bool signal) {
    Handle event;
    event.value=OpenEventW(signal?EVENT_MODIFY_STATE:SYNCHRONIZE,FALSE,watchEvent);
    if(!event.value) {
        if(GetLastError()!=ERROR_FILE_NOT_FOUND) wincheck(GetLastError());
        return false;
    }
    if(signal && !SetEvent(event.value)) wincheck(GetLastError());
    return true;
}
void list(bool undo,DWORD pid) {
    if(watcher(false)) {
        if(undo) throw std::runtime_error("stop the watcher before undoing preferences");
        Handle ready;
        ready.value=OpenEventW(SYNCHRONIZE,FALSE,readyEvent);
        std::wcout<<(ready.value && WaitForSingleObject(ready.value,0)==WAIT_OBJECT_0 ?
                     L"Watcher running; scan completed.\n":L"Watcher starting or retrying.\n");
    } else std::wcout<<L"Watcher stopped.\n";
    Text filter;
    if(pid) {
        filter=lower(inspect(pid,L"").path);
        if(filter.empty()) throw std::runtime_error("PID unavailable");
    }
    unsigned matched=0,conflicts=0;
    for(auto& path:owned()) {
        if(pid && lower(path)!=filter) continue;
        ++matched;
        auto value=get(journal,path);
        if(!value) continue;
        bool automatic=value->starts_with(L"auto:");
        auto pref=automatic?value->substr(5):*value;
        auto current=get(settings,path);
        std::wcout<<basename(path)<<L" "<<(automatic?L"auto ":L"manual ")<<pref;
        if(undo && restore(path)) std::wcout<<L" RESTORED\n";
        else if(current!=pref || undo) { std::wcout<<L" CHANGED externally; untouched\n"; ++conflicts; }
        else std::wcout<<L" configured\n";
    }
    std::wcout<<matched<<L" managed preference(s), "<<conflicts<<L" conflict(s)\n";
    if(conflicts && undo) throw std::runtime_error("some preferences changed outside AccelPool");
}
void report(const App& app,const Text& reason) {
    const auto& p=app.representative;
    const auto& a=app.profile;
    std::wcout<<std::left<<std::setw(26)<<p.name<<std::right<<std::setw(7)<<p.pid<<std::setw(4)<<app.pids.size()
        <<std::fixed<<std::setprecision(1)<<std::setw(8)<<a.gtxMiB<<std::setw(8)<<a.rxMiB
        <<std::setprecision(2)<<std::setw(8)<<app.mean[0]<<std::setw(8)<<app.mean[1]<<std::setw(8);
    if(a.stable) std::wcout<<a.cpu;
    else std::wcout<<L"-";
    std::wcout<<L"  "<<reason<<L'\n';
}
void monitor(const Pair& pair) {
    std::wcout<<L"Use the app or move a control for 10 seconds. Graphics activity only.\n"<<std::flush;
    const auto apps=measure(pair,10);
    if(stopping()) return;
    std::wcout<<L"App                          PID   N GTX MiB  RX MiB   GTX %    RX %   CPU %  Measured activity\n";
    auto show=[](const App& app) {
        const bool gtx=app.mean[0]>=.005,rx=app.mean[1]>=.005;
        report(app,!app.profile.valid?L"no GPU counters":gtx && rx?L"both adapters":
              gtx?L"GTX activity":rx?L"RX activity":L"idle / inconclusive");
    };
    for(const auto& [key,app]:apps) if(lower(app.representative.name)==L"dwm.exe") show(app);
    for(const auto& path:owned()) {
        auto it=apps.find(lower(path));
        if(it!=apps.end()) show(it->second);
        else std::wcout<<basename(path)<<L"  not detected\n";
    }
}
void cycle(const Pair& pair,bool automatic,DWORD pid,const Text& mode,std::set<Text>& protectedPaths) {
    const bool manual=mode==L"gtx" || mode==L"rx";
    auto apps=measure(pair,automatic?12:5);
    if(stopping()) return;
    std::optional<Lock> guard;
    if(automatic || manual) guard.emplace();
    std::wcout<<L"App                          PID   N GTX MiB  RX MiB   GTX %    RX %   CPU %  Decision\n";
    unsigned changed=0;
    auto n=owned().size();
    bool found=false;
    for(auto& [key,app]:apps) {
        if(stopping()) break;
        if(pid && !app.pids.contains(pid)) continue;
        const auto& p=app.representative;
        auto& a=app.profile;
        if(protectedPaths.contains(key)) a.game=true;
        if(!pid && !a.valid && !a.window) continue;
        found=true;
        auto decision=plan(a);
        if(decision.action==Action::primary && automatic) {
            if(protectedPaths.size()>=4096) throw std::runtime_error("routing history full");
            protectedPaths.insert(key);
        }
        Text reason=decision.reason;
        if(!a.supported || !a.stable) {
            report(app,reason);
            if(manual) throw std::runtime_error("process protected, packaged or changed during sample");
            continue;
        }
        auto current=get(settings,p.path);
        auto managed=get(journal,p.path);
        bool isAuto=managed && managed->starts_with(L"auto:");
        bool conflict=managed && current!=(isAuto?managed->substr(5):*managed);
        if(conflict) reason=L"changed externally; skipped";
        else if(current) {
            reason=managed?(isAuto?L"managed auto ":L"managed manual "):L"user preference; skipped";
            if(managed) reason+=*current==preference(pair.rx)?L"RX":L"GTX";
            if(isAuto && decision.action==Action::primary) {
                reason=L"return to GTX default";
                if(automatic && restore(p.path)) { ++changed; --n; reason=L"restored GTX default"; }
            }
        } else if(manual || decision.action==Action::background) {
            bool gtx=mode==L"gtx";
            reason=gtx?L"candidate GTX":L"candidate RX";
            if(automatic || manual) {
                if(n>=128) throw std::runtime_error("managed preference limit");
                auto now=inspect(p.pid,p.name);
                DWORD focus=0;
                GetWindowThreadProcessId(GetForegroundWindow(),&focus);
                if(!now.supported || now.born!=p.born || now.path!=p.path ||
                    (automatic && app.pids.contains(focus))) reason=L"changed or focused; skipped";
                else if(assign(p.path,preference(gtx?pair.gtx:pair.rx),automatic)) {
                    ++n;
                    ++changed;
                    reason=gtx?L"GTX next launch":L"RX next launch";
                } else reason=L"preference changed; skipped";
            }
        }
        report(app,reason);
    }
    if(pid && !found) throw std::runtime_error("PID not found in current session");
    if(automatic || manual) std::wcout<<changed<<L" next-launch change(s); no apps restarted.\n";
    if(manual && !changed) throw std::runtime_error("preference left unchanged");
    std::wcout<<std::flush;
}

int watch() {
    watchStop.value=CreateEventW(nullptr,TRUE,FALSE,watchEvent);
    if(!watchStop.value) wincheck(GetLastError());
    if(GetLastError()==ERROR_ALREADY_EXISTS) {
        std::wcout<<L"AccelPool GPU watcher is already running.\n";
        return 0;
    }
    Handle ready;
    ready.value=CreateEventW(nullptr,TRUE,FALSE,readyEvent);
    if(!ready.value) wincheck(GetLastError());
    std::set<Text> protectedPaths;
    std::optional<Pair> verified;
    unsigned failures=0;
    while(!stopping()) {
        try {
            Pair pair;
            if(!verified || !same(verified->rx.AdapterLuid,pair.rx.AdapterLuid) ||
               !same(verified->gtx.AdapterLuid,pair.gtx.AdapterLuid)) {
                Lock lock;
                verify(pair);
                verified=pair;
            }
            if(stopping()) break;
            cycle(pair,true,0,L"watch",protectedPaths);
            if(stopping()) break;
            if(!SetEvent(ready.value)) wincheck(GetLastError());
            failures=0;
        } catch(const std::exception& e) {
            ResetEvent(ready.value);
            std::cerr<<"Watcher: "<<e.what()<<'\n';
            if(++failures>=4) throw;
        }
        // The desktop and GPU counters can be unavailable during sign-in.
        for(unsigned i=0;i<18 && !stopping();++i) Sleep(1000);
    }
    return 0;
}
}

#ifdef ACCELPOOL_BACKGROUND
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR args,int) try {
    if(wcscmp(args,L"--default-device")==0) return childProbe();
    if(*args) return 1;
    return watch();
} catch(const std::exception& e) {
    OutputDebugStringA(e.what());
    return 1;
}
#endif

int wmain(int argc,wchar_t** argv) try {
    Text mode=argc>1?argv[1]:L"scan";
    if(mode==L"--default-device" && argc==2) return childProbe();
    if(mode==L"--help") { help(); return 0; }
    if(mode==L"stop" && argc==2) {
        if(watcher(true)) {
            for(int i=0;i<100 && watcher(false);++i) Sleep(100);
            if(watcher(false)) throw std::runtime_error("watcher is still finishing its current operation");
        }
        std::wcout<<L"Watcher stopped. GPU preferences retained.\n";
        return 0;
    }
    if((mode==L"status" && argc==2) || (mode==L"undo" && argc<=3)) {
        Lock lock;
        list(mode==L"undo",argc==3?pidFrom(argv[2]):0);
        return 0;
    }
    bool single=mode==L"rx" || mode==L"gtx" || mode==L"inspect";
    if((single && argc!=3) || (!single && (argc>2 || (mode!=L"verify" && mode!=L"watch" && mode!=L"monitor" &&
        mode!=L"apply" && mode!=L"scan")))) { help(); return 1; }
    auto pid=single?pidFrom(argv[2]):0;
    if(!SetConsoleCtrlHandler(requestStop,TRUE)) wincheck(GetLastError());
    if(mode==L"watch") return watch();
    Pair pair;
    if(mode==L"monitor") { monitor(pair); return 0; }
    bool write=mode!=L"scan" && mode!=L"inspect";
    if(write) {
        Lock lock;
        verify(pair);
        std::wcout<<L"PASS exact GPU selection and rollback\n";
        if(mode==L"verify" || stop) return 0;
    }
    std::set<Text> protectedPaths;
    cycle(pair,mode==L"apply",pid,mode,protectedPaths);
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
