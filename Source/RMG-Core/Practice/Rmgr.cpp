#include "Model.hpp"
#include "../Library.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <zlib.h>

namespace practice
{
namespace
{
using Byte = unsigned char;
uint16_t u16(const Byte* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t u32(const Byte* p) { return u16(p) | uint32_t(u16(p + 2)) << 16; }
float f32(const Byte* p) { return std::bit_cast<float>(u32(p)); }
}

// RMGR v6, smash64 family. Consume only the analysis layer. Never execute
// embedded cheats, restore cartridge saves or trust a recording as a savestate.
CORE_EXPORT bool readRmgr(const std::string& bytes, Timeline& frames, std::string& error)
{
    // Prototype v5 files distributed with rmgr-viewer use a 108-byte
    // header. Both versions have the same first 50 bytes of StateFrame.
    const size_t header = bytes.size() >= 5 && bytes[4] == 5 ? 108 : 136;
    constexpr size_t limit = 128u << 20;
    auto fail = [&](const char* reason) { error = reason; return false; };
    const auto* h = reinterpret_cast<const Byte*>(bytes.data());
    if (bytes.size() < header || std::memcmp(h, "RMGR", 4) || (h[4] != 6 && h[4] != 5) ||
        (h[4] == 6 && !u16(h+5)) || std::memcmp(h+8, "smash64", 8))
        return fail("Select an RMGR v6 recording with Smash 64 state data.");
    uLongf size = u32(h+header-8);
    uLong source = u32(h+header-4);
    if (size < 2 || size > limit || source > limit || source != bytes.size() - header)
        return fail("Invalid replay length or recording larger than 128 MiB.");
    std::vector<Byte> data(size);
    if (uncompress2(data.data(), &size, h+header, &source) != Z_OK ||
        size != data.size() || source != bytes.size() - header)
        return fail("Damaged replay compression.");
    size_t pos = 2;
    std::array<uint16_t, 256> lengths{};
    if (data[0] != 1 || size < 2u + 3u * data[1]) return fail("Missing event table.");
    for (unsigned i = 0; i < data[1]; ++i, pos += 3)
    {
        int code = data[pos];
        if (code <= 1 || lengths[code] || !u16(&data[pos+1])) return fail("Invalid event table.");
        lengths[code] = u16(&data[pos+1]);
    }
    if (lengths[2] < 132 || lengths[4] < 50 || lengths[5] < 5)
        return fail("Missing match or fighter data.");
    Timeline parsed;
    std::array<Byte, 4> slots{};
    bool started = false, ended = false;
    while (pos < size)
    {
        int code = data[pos++];
        const size_t len = lengths[code];
        if (!len || len > size - pos || (!started && code != 2)) return fail("Invalid replay event.");
        const Byte* p = &data[pos];
        pos += len;
        if (code == 2)
        {
            if (started) return fail("Duplicate match start.");
            started = true;
            std::memcpy(slots.data(), p+128, 4);
            for (auto slot : slots) if (slot > 2) return fail("Invalid port type.");
        }
        else if (code == 4)
        {
            int32_t number = int32_t(u32(p));
            int port = p[4];
            if (port >= 4 || ended) return fail("Invalid fighter event.");
            if (number < 0) continue; // countdown
            if (parsed.empty() || parsed.back().number != number)
            {
                if (parsed.size() >= maxFrames || number >= int(maxFrames) ||
                    (!parsed.empty() && parsed.back().number > number))
                    return fail("Invalid frame order or recording too long.");
                parsed.emplace_back().number = number;
            }
            auto& f = parsed.back().ports[port];
            if (f.present) return fail("Duplicate fighter state.");
            f.present = true;
            f.human = slots[port] == 0;
            f.character = p[5];
            f.action = u16(p+6);
            f.x = f32(p+8);
            f.y = f32(p+12);
            f.facing = int32_t(u32(p+16));
            f.vy = f32(p+24);
            f.damage = u32(p+28);
            f.stocks = int8_t(p[32]);
            f.air = p[34] != 0;
            f.stun = u16(p+36);
            f.hits = u32(p+42);
            if (!std::isfinite(f.x) || !std::isfinite(f.y) || !std::isfinite(f.vy) ||
                f.damage > 99999 || f.hits > 99999)
                return fail("Invalid fighter state.");
        }
        else if (code == 5)
        {
            if (ended || (!parsed.empty() && int32_t(u32(p)) < parsed.back().number))
                return fail("Invalid match end.");
            ended = true;
        }
    }
    if (!ended || parsed.empty()) return fail("No completed replay data to search.");
    frames = std::move(parsed);
    error.clear();
    return true;
}
}
