#pragma once
#include "../gpu.hpp"
#include <pdh.h>
#include <pdhmsg.h>
#include <map>
#include <algorithm>
#include <cwctype>

namespace pool::native {
// PDH instances are per-process; sum them per physical engine, then take
// the busiest engine. A missing or unprimed counter is distinct from idle.
class Utilization {
    PDH_HQUERY query=nullptr;
    PDH_HCOUNTER counter=nullptr;
    std::map<std::wstring,double> engines;
public:
    Utilization() {
        if(PdhOpenQueryW(nullptr,0,&query)!=ERROR_SUCCESS ||
           PdhAddEnglishCounterW(query,L"\\GPU Engine(*)\\Utilization Percentage",0,&counter)!=ERROR_SUCCESS)
            std::cerr<<"GPU Engine counters unavailable\n";
        else sample();
    }
    ~Utilization() { if(query) PdhCloseQuery(query); }
    void sample() {
        engines.clear();
        if(!counter || PdhCollectQueryData(query)!=ERROR_SUCCESS) return;
        DWORD size=0,count=0;
        constexpr auto format=PDH_FMT_DOUBLE|PDH_FMT_NOCAP100;
        if(PdhGetFormattedCounterArrayW(counter,format,&size,&count,nullptr)!=PDH_MORE_DATA ||
           !size || size>8*1024*1024) return;
        std::vector<unsigned char> data(size);
        auto items=reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(data.data());
        if(PdhGetFormattedCounterArrayW(counter,format,&size,&count,items)!=ERROR_SUCCESS) return;
        for(DWORD i=0;i<count;++i) {
            const auto& value=items[i].FmtValue;
            if(value.CStatus!=PDH_CSTATUS_VALID_DATA && value.CStatus!=PDH_CSTATUS_NEW_DATA) continue;
            std::wstring name=items[i].szName;
            for(auto& c:name) c=std::towlower(c);
            auto start=name.find(L"_luid_"),end=name.find(L"_engtype_");
            if(start!=name.npos && end!=name.npos && end>start)
                engines[name.substr(start,end-start)]+=value.doubleValue;
        }
    }
    double busy(const Gpu& g) const {
        auto id=g.dev->GetAdapterLuid();
        wchar_t key[64]{};
        swprintf_s(key,L"_luid_0x%08x_0x%08x_",UINT(id.HighPart),UINT(id.LowPart));
        double value=-1;
        for(const auto& [engine,percent]:engines)
            if(engine.starts_with(key)) value=std::max(value,std::min(100.,percent));
        return value;
    }
};
}
