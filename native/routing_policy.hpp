#pragma once
#include <cstdint>

namespace pool::routing {
struct Profile {
    bool supported=false,window=false,foreground=false,fullscreen=false,stable=false,valid=false;
    bool compute=false,game=false;
    double gtxMiB=0,rxMiB=0,peak=0,cpu=0;
};
enum class Action { skip, primary, background };
struct Plan {
    Action action;
    const wchar_t* reason;
};
inline Plan plan(const Profile& p) {
    if(!p.supported) return {Action::skip,L"system/packaged/protected"};
    if(p.game) return {Action::primary,L"game / previously demanding"};
    if(!p.valid || !p.stable) return {Action::skip,L"incomplete sample"};
    if(p.fullscreen || p.compute || p.peak>=15 || p.cpu>=12.5 || p.gtxMiB+p.rxMiB>=512)
        return {Action::primary,L"fullscreen or demanding"};
    if(!p.window) return {Action::skip,L"no desktop window"};
    if(p.foreground) return {Action::skip,L"foreground"};
    if(p.gtxMiB<4 || p.rxMiB>=p.gtxMiB) return {Action::skip,L"no GTX demand"};
    return {Action::background,L"light background app"};
}
}
