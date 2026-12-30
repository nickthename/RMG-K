#pragma once
#include "Model.hpp"
#include <random>

namespace practice
{
// Per-attempt state. Independent of the ROM's RNG, even across savestate loads.
class Defender
{
public:
    void reset(const Defense& config, uint32_t seed);
    void configure(const Defense& config);
    uint32_t input(const Fighter& self, const Fighter& other, uint32_t recorded, uint32_t asFound = 0);
    Tech chooseTech();

private:
    DI chooseDI();
    Direction chooseDirection();
    std::mt19937 random;
    Defense settings;
    Fighter previous;
    int sequence = 0, ticks = 0, diTicks = 0;
    int presses = 0;
    bool release = false;
    bool armed = false, pendingTech = false, holdingShield = false, neutral = false;
    Tech choice = Tech::Recorded;
    Direction direction = Direction::Away;
    DI di = DI::Recorded;
};
}
