#include "Defense.hpp"
#include <algorithm>
#include <numeric>

namespace practice
{
namespace
{
// PIF order: two bytes of buttons, signed X, signed Y.
constexpr uint32_t A = 0x80000000, B = 0x40000000, Z = 0x20000000, CUp = 0x00080000;
constexpr uint32_t R = 0x00100000u;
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
    if (old.escape != settings.escape)
        holdingShield = neutral = false;
    if (pendingTech && old.techs != settings.techs) choice = chooseTech();
    if (previous.present && old.di != settings.di) di = chooseDI();
    if (previous.present && old.direction != settings.direction) direction = chooseDirection();
}

DI Defender::chooseDI()
{
    return settings.di == DI::Random ? DI(int(DI::Low) + int(random() % 4)) : settings.di;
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

uint32_t Defender::input(const Fighter& f, const Fighter& other, uint32_t recorded, uint32_t asFound)
{
    const Fighter before = previous;
    previous = f;
    const int a = f.action;
    const uint32_t ordinary = settings.playback ? recorded : 0;
    if (!f.present || a <= 9)
    {
        sequence = 0;
        armed = pendingTech = holdingShield = neutral = false;
        return ordinary;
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
    if (down) return settings.escape == Escape::Recorded ? ordinary : 0;
    if (!damaged(a)) pendingTech = false;
    // The search track and replay are distinct. Override each response
    // independently, so changing a roll keeps the solver's DI and vice versa.
    // The solver switches to the tech buffer on the last hitlag tick.
    // Its horizontal roll input isn't an extra DI tap.
    const bool searchTiming = choice == Tech::AsFound || di == DI::AsFound;
    if (damaged(a) && f.hitlag > (searchTiming ? 1u : 0u))
    {
        // R is a grab macro (A+Z). Preserve its tech press without the attack.
        const auto techPress = choice == Tech::Recorded && (recorded & (Z | R)) ? Z : 0u;
        if (di == DI::AsFound) return (asFound & 0xffffu) | techPress;
        const bool early = int(std::max(1u, f.hits)) < settings.firstHit;
        if (di == DI::Recorded || (settings.playback && di != DI::None && early))
        {
            if (!settings.playback) return (recorded & 0xffffu) | techPress;
            return choice == Tech::Recorded ? recorded : recorded & ~(Z | R);
        }
        if (di == DI::None || early) return techPress;
        // ftCommonDamageCommonProcLagUpdate consumes a fresh axis tap at
        // magnitude >= 53. Low keeps the old slow five-on/five-off rhythm.
        // Max alternates a perpendicular tap above the 20-unit threshold.
        const int tick = diTicks++;
        if ((di == DI::Low && tick % 10 >= 5) || (di == DI::Medium && tick % 3) ||
            (di == DI::High && tick % 2)) return techPress;
        // Keep the first tap at full range even during very short hitlag.
        const int power = di == DI::Medium && tick ? 68 : 80;
        const int side = di == DI::Max ? (tick % 2 ? -24 : 24) : 0;
        if (direction == Direction::Up || direction == Direction::Down)
            return stick(side, direction == Direction::Up ? power : -power) | techPress;
        const int away = f.x < other.x ? -power : power;
        const int x = direction == Direction::Away ? away : direction == Direction::Toward ? -away :
                      direction == Direction::Left ? -power : power;
        return stick(x, side) | techPress;
    }
    const bool customTech = pendingTech && choice != Tech::Recorded;
    const auto escape = settings.escape;
    const bool groundOnly = escape == Escape::UpTilt || escape == Escape::DownTilt ||
                            escape == Escape::Shield || escape == Escape::Jab;
    const bool airOnly = escape == Escape::Nair || escape == Escape::FastFall ||
                         (escape >= Escape::Fair && escape <= Escape::Dair);
    const bool available = (f.air ? !groundOnly : !airOnly) &&
                           (escape != Escape::FastFall || f.vy < 0);
    // Smash decrements hitstun before checking interrupts. On the last tick
    // an available action can beat landing. Otherwise keep the tech direction.
    const bool respond = armed && available && escape != Escape::Recorded && escape != Escape::Neutral;
    const bool techLanding = !respond && (customTech || (!settings.playback && pendingTech)) &&
                             (a == 0x39 || (a >= 0x33 && f.air));
    if (damaged(a) && (f.stun > 1 || techLanding))
    {
        if (customTech)
        {
            // Keep a fresh press in the game's tech buffer through descent.
            // Only advance the sequence when the game actually enters a tech/bounce.
            if (choice == Tech::AsFound) return asFound;
            if (choice == Tech::Miss) return 0;
            int x = choice == Tech::Left ? -80 : choice == Tech::Right ? 80 :
                    choice == Tech::Forward ? (f.facing > 0 ? 80 : -80) :
                    choice == Tech::Backward ? (f.facing > 0 ? -80 : 80) : 0;
            return stick(x, 0) | (ticks++ % 4 == 0 ? Z : 0);
        }
        if (!settings.playback)
        {
            const auto techPress = (recorded & (Z | R)) ? Z : 0u;
            return techPress | (recorded & 0xff00u);
        }
        return recorded;
    }
    if (holdingShield) return Z;
    if (neutral) return 0;
    if (escape == Escape::Recorded || !armed)
    {
        armed = false;
        return ordinary;
    }
    const bool actionable = groundedAction(a) || a == 0x1a || a == 0x1b || damaged(a);
    if (presses && !actionable)
    {
        armed = false;
        return ordinary;
    }
    if (!actionable || f.hitlag || f.stun > 1) return 0;
    pendingTech = false;
    if (!available)
    {
        if (!f.air) armed = false;
        return 0;
    }
    // A press can land just before the interrupt window. Release for one
    // poll, then try again only while still in a possible recovery state.
    if (release) { release = false; return 0; }
    release = true;
    armed = ++presses < 3;
    switch (escape)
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
