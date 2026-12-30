#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>

namespace practice
{
// The VS counter starts on hit two. Longer strings remain on screen
// longer, up to three seconds. Only game frames advance the countdown.
struct ComboMeter
{
    int hits = 0, remaining = 0;
    void update(uint32_t count)
    {
        if (count >= 2)
        {
            hits = int(std::min(count,999u));
            remaining = 30 + std::min(hits*4,150);
        }
        else if (remaining) --remaining;
        else hits = 0;
    }
};

// RGBA5551 in display order. Only populated from a local Remix cartridge.
struct ComboSprites
{
    std::array<uint16_t,64*16> label;
    std::array<std::array<uint16_t,16*16>,10> numbers;
};

std::shared_ptr<const ComboSprites> comboSprites(int player);
}
