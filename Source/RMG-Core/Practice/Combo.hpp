#pragma once

#include "Model.hpp"
#include <algorithm>

namespace practice::combo
{
// IDs 1..13 follow the common status attack IDs. The game records the
// damaging move and its instance on the victim, even for a projectile.
enum Move
{
    Any, Jab, Dash, FTilt, UTilt, DTilt, FSmash, USmash, DSmash,
    Nair, Fair, Bair, Uair, Dair, FThrow, BThrow, UpB, NeutralB, DownB,
    Grab, Continue, Other
};

constexpr Move attack(int id)
{
    if (id >= 1 && id <= 13) return Move(id);
    if (id >= 14 && id <= 16) return Jab;
    if (id == 17) return UpB;
    if (id >= 18 && id <= 29) return NeutralB;
    if (id == 30) return DownB;
    if (id == 35) return FThrow;
    if (id == 36) return BThrow;
    return Other;
}

constexpr Move action(int a)
{
    if (a == 0xbe || a == 0xbf) return Jab;
    if (a == 0xc0) return Dash;
    if (a >= 0xc1 && a <= 0xc5) return FTilt;
    if (a >= 0xc6 && a <= 0xc8) return UTilt;
    if (a == 0xc9) return DTilt;
    if (a >= 0xca && a <= 0xce) return FSmash;
    if (a >= 0xcf && a <= 0xd5) return Move(USmash + a - 0xcf);
    if (a >= 0xa6 && a <= 0xa8) return Grab;
    if (a == 0xa9) return FThrow;
    if (a == 0xaa) return BThrow;
    return Other;
}
constexpr bool isThrow(Move m) { return m == FThrow || m == BThrow; }
constexpr bool matches(Move goal, Move m) { return goal == Any || goal == m || (goal == Grab && isThrow(m)); }
constexpr bool tech(int a) { return a == 0x49 || a == 0x4a || a == 0x51; }
constexpr bool miss(int a) { return a == 0x43 || a == 0x44; }
constexpr bool captured(int a) { return a >= 0xab && a <= 0xbc; }
constexpr bool stunned(int a) { return a >= 0x25 && a <= 0x38; }

constexpr bool locked(const Fighter& d)
{
    // Hitstun is decremented before interrupts. A tap at stun == 1 can
    // already escape. A landing on that tick can still offer a tech choice.
    return (stunned(d.action) && (d.stun > 1 || d.hitlag > 1)) ||
           captured(d.action) || tech(d.action) || miss(d.action);
}

constexpr Tech landed(const Fighter& d)
{
    if (miss(d.action)) return Tech::Miss;
    if (d.action == 0x51) return Tech::InPlace;
    if (!tech(d.action)) return Tech::Recorded;
    return (d.action == 0x49) == (d.facing > 0) ? Tech::Right : Tech::Left;
}

constexpr uint32_t A = 0x80000000, B = 0x40000000, Z = 0x20000000, R = 0x00100000, C = 0x00080000;
constexpr uint32_t stick(int x, int y) { return (uint32_t(uint8_t(x)) << 8) | uint8_t(y); }

// Additional live-only fields. A long replay need not retain these at
// every frame just to search from one checkpoint.
struct Detail
{
    int ticks = 0, jumps = 0;
    float vx = 0;
    int damagePlayer = -1, damageCount = 0, damageId = 0, instance = 0;
    int x = 0, y = 0;
    float dashSpeed = 0, runSpeed = 0, squat = 0, jumpX = 0, jumpMul = 0, jumpBase = 0;
    float doubleX = 0, doubleY = 0, accel = 0, drift = 0, gravity = 0, fall = 0, fast = 0;
    float animation = -1, walk = 0, traction = 0, brake = 0, friction = 0;
    float launchX = 0, launchY = 0;
    uint32_t sinceZ = 65536;
    bool landingLag = false; // current aerial's non-autocancel window
};

// A planning hint sampled at a checkpoint. Moving and sloped surfaces
// are still resolved by the game on every attempted input.
struct Floor
{
    float left, right, y, slope;
    float height(float x) const { return y + (x-left)*slope; }
};

struct Arena
{
    std::vector<Floor> floors;
    float left = -32768, right = 32767, bottom = -32768, top = 32767;
};

struct Options
{
    Move first = Continue, second = Any, finish = Any;
    int limit = 3; // 0 means unrestricted
    int reaction = 18;
    int direction = -1; // -1 is neutral; otherwise a practice::Direction
    int after = 0, strength = 80, taps = 1; // 0 taps means every possible tap

    // A move already in progress is just as fixed as a requested one.
    size_t fixedPrefix() const { return first == Any ? 0 : second == Any ? 1 : 2; }
};

// Used by the search and by the sparring partner during a live attempt.
// Hits of one drill/projectile share an ordinal. Each impact gets its own
// direction and fresh stick taps, even if the attacker crosses over.
constexpr int maxMoves = 9;
struct TargetInput
{
    struct Use { int instance, count; Move move; };
    std::array<Use,maxMoves> uses{};
    int moves = 0, index = 0, tick = 0, x = 0, y = 0;
    int techTicks = 0;
    size_t responses = 0;
    bool chased = false;

    bool hit(const Options& opt, const Fighter& p, const Fighter& d, const Detail& info)
    {
        const auto m = attack(info.damageId);
        index = 0;
        while (index < moves && (uses[index].instance != info.instance || uses[index].move != m)) ++index;
        if (index == moves)
        {
            if (moves == maxMoves) return false;
            uses[moves++] = {info.instance,0,m};
        }
        ++uses[index].count;
        x = y = tick = techTicks = 0;
        chased = false;
        if (opt.direction >= 0 && index >= opt.after && !isThrow(m))
        {
            const int away = d.x == p.x ? p.facing : (d.x > p.x ? 1 : -1);
            switch (Direction(opt.direction))
            {
            case Direction::Away:   x = away * opt.strength; break;
            case Direction::Toward: x = -away * opt.strength; break;
            case Direction::Left:   x = -opt.strength; break;
            case Direction::Right:  x = opt.strength; break;
            case Direction::Up:     y = opt.strength; break;
            case Direction::Down:   y = -opt.strength; break;
            default: break;
            }
            // A tap in the same direction requires a release first.
            if ((x && info.x * (x > 0 ? 1 : -1) >= 20) ||
                (y && info.y * (y > 0 ? 1 : -1) >= 20)) tick = -1;
        }
        return true;
    }

    uint32_t input(const Options& opt, const Fighter& d, Tech choice)
    {
        // Consume one response on the actual landing, even if the
        // player was early or late. Stay on it for the entire roll.
        if (moves && !chased && landed(d) != Tech::Recorded)
        {
            ++responses;
            chased = true;
        }
        if (stunned(d.action) && d.hitlag > 1)
        {
            const int n = tick++;
            return n >= 0 && n % 2 == 0 && (!opt.taps || n/2 < opt.taps) ? stick(x,y) : 0;
        }
        if (!chased && choice != Tech::Recorded && choice != Tech::Miss &&
            stunned(d.action) && d.stun && d.air)
        {
            const int dir = choice == Tech::Right ? 80 : choice == Tech::Left ? -80 : 0;
            return stick(dir,0) | (techTicks++ % 4 ? 0 : Z);
        }
        return 0;
    }
};

struct Pads
{
    uint32_t player = 0, opponent = 0;
    bool operator==(const Pads& p) const { return player == p.player && opponent == p.opponent; }
};
struct Hit
{
    Move move;
    int frame; // relative to handoff, 0 for an already connected opener
    int damage;
    bool newMove;
};

enum class Recovery { Unknown, Recovered, Failed };

constexpr std::array<Tech,4> techChoices{Tech::InPlace,Tech::Left,Tech::Right,Tech::Miss};
struct Chase
{
    Tech choice;
    int frame;
    bool conditional = false; // The target can interrupt before touching down.
    int decision = 0; // first different attacker input, zero if shared
};

struct Line
{
    std::vector<Pads> inputs;
    std::vector<Hit> hits;
    std::vector<Chase> chases;
    int lastLanding() const { return chases.empty() ? -1 : chases.back().frame; }
    Tech response(size_t i) const { return i < chases.size() ? chases[i].choice : Tech::Recorded; }
    bool ko = false;
    bool returned = false; // attacker on a floor at the end of a verified KO
    bool won = false; // match ended before a return was necessary
    int koFrame = 0;

    // Positive values mean the target must recover. Negative values indicate
    // how much stage is left before the nearest edge. A low launch adds the
    // vertical climb. Height above the stage doesn't count as separation.
    int distance = 0;
    Recovery recovery = Recovery::Unknown;
    int attempts = 0;
    bool attackerAtRisk = false; // lost the attacking stock during the offstage test

    bool safeKO() const { return ko && (returned || won); }
    bool returnUnconfirmed() const { return (ko && !safeKO()) || attackerAtRisk; }
    static constexpr int onstage = 65536;
    static constexpr int offstage = 200000;
    static constexpr int likelyKO = 400000;

    // Keep the outcome tiers disjoint. A KO takes at most 900 frames,
    // and measured stage distances are bounded to 65535 game units.
    static constexpr int koScore(bool safe, int frame = 0)
    {
        return (safe ? 3000000 : 2000000) - frame*1000;
    }

    int placement() const
    {
        if (ko) return koScore(safeKO());
        if (distance > 0)
        {
            if (attackerAtRisk) return 130000 + distance;
            return (recovery == Recovery::Failed ? likelyKO : offstage) + distance;
        }
        return onstage + distance;
    }

    int score() const
    {
        return ko ? koScore(safeKO(),koFrame) : placement();
    }
};
struct Lesson
{
    Line line;
    Options options;
    int slowdown = 1;
    std::string description{};
};

constexpr int maxLength = 900;
constexpr int recoveryLength = 210; // extra polls allowed for a defender recovery test
using Route = std::vector<Line>;
}
