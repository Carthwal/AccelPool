#include "scheduler.hpp"
#include "live_queue.hpp"
#include "auto_rules.hpp"
#include "wire.hpp"
#include <iostream>
#include <string>
#include <limits>
#ifdef CHECK_AV_IDS
#include "proto/generated/d3d12/d3d12_protocol_ids.h"
#include "proto/wire/wire_writer.hpp"
static_assert(pool::dispatch12 == av::d3d12proto::kCmd_Dispatch12);
#endif
using namespace pool;
static unsigned checks;
void expect(bool ok) {
    ++checks;
    if (!ok) throw std::logic_error("failed case " + std::to_string(checks));
}
template<class E, class F> void rejects(F fn) {
    try { fn(); } catch (const E&) { expect(true); return; }
    expect(false);
}
int main() {
    display::WindowState app{false,false,true,false,false,1,1};
    expect(app.hasSurface());
    for(auto flag:{&display::WindowState::self,&display::WindowState::shell,
                   &display::WindowState::minimized,&display::WindowState::cloaked}) {
        auto other=app;
        other.*flag=true;
        expect(!other.hasSurface());
    }
    app.width=0;
    expect(!app.hasSurface());
    app.width=1920;
    app.visible=false;
    expect(!app.hasSurface());
    display::Focus focus;
    expect(!focus.stable(1,0) && !focus.stable(1,249) && focus.stable(1,250));
    expect(!focus.stable(2,251) && !focus.stable(0,1000) && !focus.stable(2,1001));
    display::Ring slots;
    rejects<std::logic_error>([&]{ (void)slots.front(); });
    auto first=slots.commit();
    auto second=slots.commit();
    auto third=slots.commit();
    expect(slots.full() && slots.peak==3);
    rejects<std::logic_error>([&]{ (void)slots.commit(); });
    rejects<std::logic_error>([&]{ slots.retire(second); });
    slots.retire(first);
    expect(slots.available()==0);
    auto fourth=slots.commit();
    slots.retire(second);
    slots.retire(third);
    rejects<std::logic_error>([&]{ slots.retire(first); });
    slots.retire(fourth);
    expect(!slots.count());
    Graph chain;
    auto draw=chain.add({Kind::draw,{}, {1},true});
    std::array<size_t,3> jobs{
        chain.add({Kind::blur,{2},{3},true}),
        chain.add({Kind::blur,{3},{4},true}),
        chain.add({Kind::blur,{4},{5},true})};
    chain.add({Kind::consume,{1,5},{2},true});
    expect(chain.canGroup(jobs,draw));
    expect(!chain.canGroup({},draw));
    expect(!chain.canGroup(std::array{jobs[0],jobs[2]},draw));
    chain.add({Kind::consume,{3},{6},true});
    expect(!chain.canGroup(jobs,draw));
    Graph linked;
    linked.add({Kind::draw,{},{2},true});
    linked.add({Kind::blur,{2},{3},true});
    linked.add({Kind::blur,{3},{4},true});
    expect(!linked.canGroup(std::array<size_t,2>{1,2},0));
    for(unsigned i=0;i<4;++i) {
        std::set<Trial> positions,routes;
        for(unsigned j=0;j<4;++j) {
            positions.insert(order(j,i));
            routes.insert(order(i,j));
        }
        expect(positions.size()==4 && routes.size()==4);
    }
    Graph g;
    auto a=g.add({Kind::draw,{}, {1},true});
    auto b=g.add({Kind::blur,{2},{3},true});
    auto c=g.add({Kind::compute,{1},{4},true});
    auto d=g.add({Kind::compute,{4},{5},true});
    auto e=g.add({Kind::compute,{2},{6},true});
    auto f=g.add({Kind::consume,{3},{2,1},true});
    expect(g.eligible(b,a));
    expect(!g.eligible(c,a) && !g.eligible(d,a));
    expect(!g.after(e,b));
    expect(g.after(f,b) && g.after(f,e) && g.after(f,c) && g.after(f,a));
    auto w=g.add({Kind::compute,{}, {3},true});
    expect(g.after(w,b) && g.after(w,f));
    auto rmw=g.add({Kind::compute,{3},{3},true});
    expect(g.after(rmw,w) && !g.after(rmw,rmw));
    auto opaque=g.add({Kind::compute,{}, {},false});
    auto next=g.add({Kind::compute,{8},{9},true});
    expect(g.after(next,opaque) && !g.eligible(next,a) && !g.eligible(opaque,a));
    Scheduler s;
    auto run=[&] { return s.choose(g,b,a,true,true).route; };
    expect(run()==Route::local);
    for (int i=0;i<5;++i) { s.observe(Route::local,1000); s.observe(Route::remote,700); }
    expect(run()==Route::remote);
    expect(s.choose(g,c,a,true,true).route==Route::local);
    expect(s.choose(g,b,a,false,true).route==Route::local);
    expect(s.choose(g,b,a,true,false).route==Route::local);
    for (int i=0;i<10;++i) s.observe(Route::remote,1400);
    expect(run()==Route::local);
    rejects<std::invalid_argument>([&]{ s.observe(Route::remote,std::numeric_limits<double>::quiet_NaN()); });
    Scheduler stable;
    for(int i=0;i<12;++i) {
        stable.observe(Route::local,1000);
        stable.observe(Route::remote,995);
    }
    stable.observe(Route::local,20000);
    expect(stable.choose(g,b,a,true,true).route==Route::local);
    for(int i=0;i<12;++i) stable.observe(Route::remote,i%3==0 ? 2200 : 800);
    expect(stable.choose(g,b,a,true,true).route==Route::local);
    rejects<std::invalid_argument>([&]{ s.observe(Route::local,-1); });
    std::vector<uint8_t> wire={20,21,4,0,24,0,0,0, 7,0,0,0, 2,0,0,0, 3,0,0,0, 1,0,0,0, 1,0,0,0,8,0,0,0};
#ifdef CHECK_AV_IDS
    std::vector<uint8_t> encoded(24);
    av::WireWriter avWriter(encoded.data(),encoded.size());
    avWriter.write_u32(av::d3d12proto::kCmd_Dispatch12);
    avWriter.write_u32(24);
    for(uint32_t field:{7u,2u,3u,1u}) avWriter.write_pod(field);
    expect(avWriter.status()==av::Status::ok && avWriter.offset()==24);
    expect(std::equal(encoded.begin(),encoded.end(),wire.begin()) && inspect(encoded).at(0).list==7);
#endif
    auto records=inspect(wire);
    expect(records.size()==2 && records[0].list==7 && records[0].x==2 && records[0].y==3 && records[0].z==1 && records[1].id==1);
    for (size_t i=1;i<24;++i) rejects<std::runtime_error>([&]{ inspect(std::span(wire).first(i)); });
    wire[7]=4;
    rejects<std::runtime_error>([&]{inspect(wire);});
    wire[7]=0; wire[4]=20;
    rejects<std::runtime_error>([&]{inspect(wire);});
    rejects<std::length_error>([&]{ for(int i=0;i<257;++i) g.add({Kind::draw,{},{},true}); });
    std::cout << checks << " checks passed\n";
}
