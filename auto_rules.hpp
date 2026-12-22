#pragma once
#include <cstdint>
namespace display {
// An executable name, engine, ownership style or resolution cannot establish
// whether Windows will deliver frames. Only an actual session can do that.
struct WindowState {
    bool self, shell, visible, minimized, cloaked;
    long width,height;
    bool hasSurface() const {
        return !self && !shell && visible && !minimized && !cloaked && width>0 && height>0;
    }
};

// Require stable focus before opening capture. Detach immediately on focus loss.
struct Focus {
    uintptr_t candidate=0;
    uint64_t since=0;
    bool stable(uintptr_t id,uint64_t now) {
        if(id!=candidate) {candidate=id; since=now;}
        return id!=0 && now-since>=250;
    }
};
}
