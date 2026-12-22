#pragma once
#include <array>
#include <algorithm>
#include <stdexcept>
#include <cstdint>
namespace display {
class Ring {
    unsigned head=0,used=0;
    uint64_t next=1;
    std::array<uint64_t,3> tickets{};
public:
    unsigned peak=0;
    bool full() const { return used==tickets.size(); }
    unsigned count() const { return used; }
    unsigned front() const {
        if (!used) throw std::logic_error("empty frame queue");
        return head;
    }
    unsigned available() const {
        if (full()) throw std::logic_error("all display slots busy");
        return (head+used)%3;
    }
    uint64_t commit() {
        auto i=available();
        tickets[i]=next++;
        peak=std::max(peak,++used);
        return tickets[i];
    }
    void retire(uint64_t ticket) {
        if (tickets[front()]!=ticket) throw std::logic_error("out-of-order frame completion");
        head=(head+1)%3;
        --used;
    }
};
}
