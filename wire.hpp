#pragma once
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace pool {
// Offline subset of accel-virt's little-endian submission stream.
// Other records are opaque ordering boundaries, never executable commands.
constexpr uint32_t dispatch12 = 0x00041514;
struct Record {
    uint32_t id, list, x, y, z;
};
inline std::vector<Record> inspect(std::span<const uint8_t> bytes) {
    std::vector<Record> result;
    while (!bytes.empty()) {
        if (bytes.size()<8 || result.size()>=65536) throw std::runtime_error("bad record count or header");
        auto word = [&](size_t at) {
            uint32_t v=0;
            for (unsigned k=0;k<4;++k) v |= uint32_t(bytes[at+k]) << (k*8);
            return v;
        };
        const uint32_t id=word(0), header=word(4), length=header & 0xffffffu;
        if (length<8 || length>bytes.size() || (header>>24)>3) throw std::runtime_error("bad record size or flags");
        if (id == dispatch12) {
            if (length!=24) throw std::runtime_error("bad Dispatch12 payload");
            result.push_back({id,word(8),word(12),word(16),word(20)});
        } else result.push_back({id,0,0,0,0});
        bytes=bytes.subspan(length);
    }
    return result;
}
}
