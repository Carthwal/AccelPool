#include "submission.hpp"
#include <atomic>
#include <iostream>
#include <thread>
using namespace pool;
using namespace pool::native;

void require(bool value) { if(!value) throw std::runtime_error("submission contract failed"); }
int main() try {
    verifyCallbacks();
    Inbox q(1);
    Frame f;
    f.tableVersion=2;
    require(record12(q,f)==Status::stale);
    f={};
    f.commands[2].output=1;
    require(record12(q,f)==Status::invalid && !independent(f));
    f={};
    std::atomic_uint accepted=0;
    std::array<std::jthread,8> threads;
    for(unsigned i=0;i<threads.size();++i)
        threads[i]=std::jthread([&,i]{ if(record12(q,Frame{i})==Status::ok) ++accepted; });
    for(auto& t:threads) t.join();
    require(accepted==4 && q.submit(f)==Status::full);
    std::set<unsigned> ids;
    while(auto next=q.pop()) ids.insert(next->sequence);
    require(ids.size()==4);
    Policy p;
    Load load{true,true,0,3,10};
    require(p.choose(f,load).route==Route::local);
    for(int i=0;i<4;++i) { p.local.update(1000); p.mixed.update(800); }
    require(p.choose(f,load).route==Route::remote);
    f.independent=false;
    require(p.choose(f,load).route==Route::local);
    f.independent=true;
    require(p.choose(f,{true,false,0,3}).route==Route::local);
    require(p.choose(f,{true,true,2,3}).route==Route::local);
    require(p.choose(f,{true,true,1,3,99}).route==Route::local);
    p.stall.update(300);
    require(p.choose(f,load).route==Route::local);
    p.stall={};
    for(int i=0;i<12;++i) p.mixed.update(1100);
    require(p.choose(f,load).route==Route::local);
    std::cout<<"PASS offline DDI recording, submission, concurrency and placement\n";
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
