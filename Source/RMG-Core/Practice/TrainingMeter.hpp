#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace rmgk::replay::smash64 { enum class RomVariant : std::uint8_t; }

namespace practice
{
// Training Mode leaves each value visible for 90 game frames after
// the corresponding counter clears. A new hit replaces it immediately.
struct TrainingMeter
{
    struct Counter
    {
        int value = 0, remaining = 0;
        void update(uint32_t reading, uint32_t limit)
        {
            if (reading)
            {
                value = int(std::min(reading,limit));
                remaining = 90;
            }
            else if (remaining) --remaining;
            else value = 0;
        }
    };
    Counter hits, damage;
    void update(uint32_t count, uint32_t percent)
    {
        hits.update(count,99);
        damage.update(percent,999);
    }
};

// IA8 texels, in display order, from the local Training Mode HUD.
struct TrainingSprites
{
    struct Glyph
    {
        int width = 0;
        std::vector<uint8_t> pixels;
    };
    Glyph damage, combo, percent;
    std::array<Glyph,10> digits;
};

std::shared_ptr<const TrainingSprites> trainingSprites(rmgk::replay::smash64::RomVariant variant);
}
