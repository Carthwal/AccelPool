#include "routing_policy.hpp"
#include <stdexcept>
#include <iostream>
using namespace pool::routing;
void expect(Profile p,Action action) {
    if(plan(p).action!=action) throw std::runtime_error("incorrect background classification");
}
int main() {
    Profile light;
    light.supported=light.window=light.stable=light.valid=true;
    light.gtxMiB=35;
    light.rxMiB=4;
    light.cpu=6.5;
    expect(light,Action::background);
    for(auto flag:{&Profile::supported,&Profile::window,&Profile::stable,&Profile::valid}) {
        auto p=light;
        p.*flag=false;
        expect(p,Action::skip);
    }
    auto p=light;
    p.game=true;
    expect(p,Action::primary);
    p=light;
    p.foreground=true;
    expect(p,Action::skip);
    p.fullscreen=true;
    expect(p,Action::primary);
    p=light;
    p.compute=true;
    expect(p,Action::primary);
    p=light;
    p.peak=15;
    expect(p,Action::primary);
    p=light;
    p.cpu=12.5;
    expect(p,Action::primary);
    p=light;
    p.gtxMiB=508;
    expect(p,Action::primary);
    p=light;
    p.rxMiB=40;
    expect(p,Action::skip);
    p.gtxMiB=3;
    p.rxMiB=0;
    expect(p,Action::skip);
    std::cout<<"PASS background classification\n";
}
