#include "Defense.hpp"
#include <algorithm>
#include <numeric>

namespace practice
{
namespace
{
// PIF order: two bytes of buttons, signed X, signed Y.
constexpr uint32_t A = 0x80000000, B = 0x40000000, Z = 0x20000000, CUp = 0x00080000;
constexpr uint32_t stick(int x, int y)
{
    return (uint32_t(uint8_t(x)) << 8) | uint8_t(y);
}

bool damaged(int a) { return a >= 0x25 && a <= 0x39; }
bool groundedAction(int a) { return a == 0xa || (a >= 0xb && a <= 0x13) || (a >= 0x1c && a <= 0x1e); }
}

void Defender::reset(const Defense& config, uint32_t seed)
{
    *this = Defender{};
    random.seed(seed);
    configure(config);
}

// Keep the hit counters, input timing and random sequence across a menu pause.
// Only replace a response already in progress if its setting actually changed.
void Defender::configure(const Defense& config)
{
    const auto old = settings;
    settings = config;
    for (int& weight : settings.weights) weight = std::clamp(weight, 0, 100);
    if (pendingTech && old.techs != settings.techs) choice = chooseTech();
    if (previous.present && old.di != settings.di) di = chooseDI();
    if (previous.present && old.direction != settings.direction) direction = chooseDirection();
}

DI Defender::chooseDI()
{
    return settings.di == DI::Random ? (random() & 1 ? DI::Slide : DI::Smash) : settings.di;
}

Direction Defender::chooseDirection()
{
    return settings.direction == Direction::Random
        ? Direction(int(Direction::Left) + int(random() % 4)) : settings.direction;
}

Tech Defender::chooseTech()
{
    auto t = settings.techs[sequence];
    if (t != Tech::Random) return t;
    int total = std::accumulate(settings.weights.begin(), settings.weights.end(), 0);
    if (!total) return Tech::Miss;
    int roll = std::uniform_int_distribution<int>(0, total - 1)(random);
    constexpr Tech options[] = {Tech::Left, Tech::Right, Tech::InPlace, Tech::Miss};
    for (int i = 0; i < 4; ++i)
        if ((roll -= settings.weights[i]) < 0) return options[i];
    return Tech::Miss;
}

uint32_t Defender::input(const Fighter& f, const Fighter& other, uint32_t recorded)
{
    const Fighter before = previous;
    previous = f;
    const int a = f.action;
    if (!f.present || a <= 9)
    {
        sequence = 0;
        armed = pendingTech = holdingShield = neutral = false;
        return recorded;
    }
    const bool down = a >= 0x43 && a <= 0x51;
    const bool contact = (tech(a) || missed(a)) && !tech(before.action) && !missed(before.action);
    if (contact)
    {
        sequence = std::min(4, sequence + 1);
        pendingTech = false;
        armed = true;
        presses = ticks = 0;
        release = false;
    }
    const bool impact = damaged(a) && (!damaged(before.action) || f.damage > before.damage ||
                                       f.hits > before.hits || f.hitlag > before.hitlag);
    if (impact)
    {
        armed = true;
        holdingShield = neutral = false;
        // An additional hit before landing isn't a new tech opportunity.
        if (!pendingTech) choice = chooseTech();
        pendingTech = true;
        presses = ticks = diTicks = 0;
        release = false;
        if (!before.present || f.hits <= 1 || !before.hits)
        {
            di = chooseDI();
            direction = chooseDirection();
        }
    }
    if (pendingTech && choice != Tech::Recorded && f.hitlag)
        recorded &= ~(Z | 0x00100000u);
    if (down) return settings.escape == Escape::Recorded ? recorded : 0;
    if (f.hitlag && damaged(a) && int(std::max(1u, f.hits)) >= settings.firstHit && di != DI::Recorded)
    {
        // Smash DI returns to center. Slide DI alternates the perpendicular
        // component. Strength controls the interval between stick transitions.
        if (di == DI::None) return 0;
        const int phase = (diTicks++ / (1 + 2 * std::clamp(settings.strength, 0, 2))) % 4;
        if (di == DI::Smash && phase % 2) return 0;
        int side = di == DI::Slide && phase % 2 ? (phase == 1 ? -80 : 80) : 0;
        if (direction == Direction::Up || direction == Direction::Down)
            return stick(side, direction == Direction::Up ? 80 : -80);
        int away = f.x < other.x ? -80 : 80;
        int x = direction == Direction::Away ? away : direction == Direction::Toward ? -away :
                direction == Direction::Left ? -80 : 80;
        return stick(x, side);
    }
    const bool customTech = pendingTech && choice != Tech::Recorded;
    // Landing can coincide with the final tick of DamageFly. The game reads
    // the stick on impact, even if Z was buffered on a previous frame.
    const bool techLanding = customTech && (a == 0x39 || (a >= 0x33 && f.air));
    if (damaged(a) && (f.hitlag || f.stun > 1 || techLanding))
    {
        if (customTech && !f.hitlag)
        {
            // Keep a fresh press in the game's tech buffer through descent.
            // Only advance the sequence when the game actually enters a tech/bounce.
            if (choice == Tech::Miss) return 0;
            int x = choice == Tech::Left ? -80 : choice == Tech::Right ? 80 :
                    choice == Tech::Forward ? (f.facing > 0 ? 80 : -80) :
                    choice == Tech::Backward ? (f.facing > 0 ? -80 : 80) : 0;
            return stick(x, 0) | (ticks++ % 4 == 0 ? Z : 0);
        }
        return recorded;
    }
    if (holdingShield) return Z;
    if (neutral) return 0;
    if (!damaged(a)) pendingTech = false;
    if (settings.escape == Escape::Recorded || !armed) return recorded;
    // Give priority to the tech through tumble. Otherwise request an action
    // as hitstun ends, including during an actionable airborne tumble.
    const bool actionable = groundedAction(a) || a == 0x1a || a == 0x1b || damaged(a);
    if (presses && !actionable)
    {
        armed = false;
        return recorded;
    }
    if (!actionable || f.hitlag || f.stun > 1) return 0;
    pendingTech = false;
    const auto escape = settings.escape;
    if (f.air && (escape == Escape::UpTilt || escape == Escape::DownTilt ||
                  escape == Escape::Shield || escape == Escape::Jab)) return 0;
    if (!f.air && (escape == Escape::Nair || escape == Escape::FastFall ||
                   (escape >= Escape::Fair && escape <= Escape::Dair)))
    {
        armed = false;
        return 0;
    }
    if (escape == Escape::FastFall && f.vy >= 0) return 0;
    // A press can land just before the interrupt window. Release for one
    // poll, then try again only while still in a possible recovery state.
    if (release) { release = false; return 0; }
    release = true;
    armed = ++presses < 3;
    switch (settings.escape)
    {
    case Escape::Neutral: neutral = true; return 0;
    case Escape::Jump: return CUp;
    case Escape::Nair: return A;
    case Escape::Fair: return A | stick(f.facing > 0 ? 80 : -80, 0);
    case Escape::Bair: return A | stick(f.facing > 0 ? -80 : 80, 0);
    case Escape::Uair: return A | stick(0, 80);
    case Escape::Dair: return A | stick(0, -80);
    case Escape::NeutralB: return B;
    case Escape::UpB: return B | stick(0, 80);
    case Escape::DownB: return B | stick(0, -80);
    case Escape::FastFall: armed = false; return stick(0, -80);
    case Escape::Shield: holdingShield = true; return Z;
    case Escape::Jab: return A;
    case Escape::UpTilt: return A | stick(0, 40);
    case Escape::DownTilt: return A | stick(0, -40);
    default: return 0;
    }
}
}
