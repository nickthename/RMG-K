#include "ComboPlanner.hpp"
#include "ComboDifficulty.hpp"

#include <cmath>
#include <iterator>
#include <optional>
#include <set>
#include <tuple>

namespace KailleraExport::Combo
{
namespace
{
// Small numerical summaries of Launch Lab's US measurements. No motion
// scripts, character models or site runtime. These only order inputs.
struct Body { int x, y, flinchX, flinchY, tumbleX, tumbleY; };
struct Profile { int offset, count, duration; };
struct Window
{
    int first, last, x, y, rx, ry;
    int damage, angle, base, scaling, fixed;
};
#include "ComboProfiles.inc"
static_assert(std::size(diveReach) == dive.last-dive.first+1);

const Profile& profile(int character, Move m)
{
    // Use a middle-sized fighter as a hint for extra Remix characters.
    const int index = character >= 0 && character < 12 ? character : 0;
    return profiles[index][isThrow(m) ? 13 : m-Jab];
}

constexpr int direction(float delta) { return delta < 0 ? -1 : 1; }
constexpr bool aerial(Move m) { return m >= Nair && m <= Dair; }

// Approximate the remaining unopposed launch. Only used to prioritize
// a full check. A wall, slope, moving floor, DI or decaying velocity
// can all stop a putative KO before it reaches a blast line.
struct Launch
{
    float dx, dy, peak;
};

Launch travel(float vx, float vy, float fall, int stun, const Detail& victim)
{
    const float speed = std::hypot(vx,vy);
    const float decel = speed > 0 ? 1.7f/speed : 0;
    Launch result{};
    for (int i = 1; i < std::min(stun,135); ++i)
    {
        const float remaining = std::max(0.f,1-i*decel);
        fall = std::max(-victim.fall,fall-victim.gravity);
        result.dx += vx*remaining;
        result.dy += vy*remaining+fall;
        result.peak = std::max(result.peak,result.dy);
    }
    return result;
}
}

int stageDistance(const Arena& stage, float x, float y)
{
    if (stage.floors.empty() || !std::isfinite(x) || !std::isfinite(y)) return 0;
    float left = x, right = x, distance = 65535;
    for (const auto& f : stage.floors)
    {
        const auto near = std::clamp(x,f.left,f.right);
        const float climb = std::max(0.f,f.height(near)-y);
        distance = std::min(distance,std::hypot(x-near,climb));
        if (near == x && climb <= 1)
        {
            left = std::min(left,f.left);
            right = std::max(right,f.right);
        }
    }
    if (left == right) return int(std::round(distance));
    // Join the pieces of a sloped floor. A seam between two segments
    // isn't an edge. Neither is a side platform above the main floor.
    for (;;)
    {
        const auto before = right-left;
        for (const auto& f : stage.floors)
        {
            if (f.left > right || f.right < left || f.height(std::clamp(x,f.left,f.right)) > y+1) continue;
            left = std::min(left,f.left);
            right = std::max(right,f.right);
        }
        if (right-left == before) break;
    }
    return -int(std::min({65535.f,x-left,right-x}));
}

int projectedDistance(const Position& s, const Arena& stage, int* depth)
{
    const auto& d = s.d;
    if (depth) *depth = 0;
    if (!d.air) return stageDistance(stage,d.x,d.y);
    const auto v = stunned(d.action) && d.stun > 1 ?
        travel(s.victim.launchX,s.victim.launchY,d.vy,d.stun,s.victim) : Launch{};
    const float x = d.x+v.dx;
    float y = d.y+v.dy, lowest = 1e9f;
    // Don't prioritize a projected spike through the ground. Only
    // verification determines the real end of hitstun and collisions.
    for (const auto& floor : stage.floors)
    {
        lowest = std::min(lowest,floor.height(std::clamp(x,floor.left,floor.right)));
        if (x >= floor.left && x <= floor.right && d.y+v.peak >= floor.height(x))
            y = std::max(y,floor.height(x));
    }
    if (depth && !stage.floors.empty()) *depth = int(std::clamp(lowest-y,0.f,65535.f));
    return stageDistance(stage,x,y);
}

bool possibleKO(const Position& s, const Arena& arena)
{
    if (!s.d.air || !stunned(s.d.action) || s.d.stun <= 1) return false;
    const auto v = travel(s.victim.launchX,s.victim.launchY,s.d.vy,s.d.stun,s.victim);
    const float x = s.d.x+v.dx;
    return x < arena.left+180 || x > arena.right-180 ||
           v.peak+s.d.y > arena.top-180 || v.dy+s.d.y < arena.bottom+180;
}

// Earliest contact, not the frame damage is awarded. A command grab
// can keep the target locked through a much longer throw animation.
// Use the faster of the air and ground starts. Zero means we don't
// have a useful bound (copies, charged projectiles, extra fighters).
static int specialStart(int character, Move move)
{
    struct Starts { int up, neutral, down; };
    static constexpr Starts starts[] = {
        {2,0,1},  // Mario
        {0,0,1},  // Fox
        {3,10,0}, // Donkey Kong
        {4,0,0},  // Samus
        {2,0,1},  // Luigi
        {},       // Link
        {20,18,24}, // Yoshi (egg, tongue grab, airborne pound)
        {dive.first,42,12},
        {},       // Kirby
        {},       // Pikachu
        {28,12,1} // Jigglypuff
    };
    if (character < 0 || size_t(character) >= std::size(starts)) return 0;
    const auto& s = starts[character];
    return move == UpB ? s.up : move == NeutralB ? s.neutral : move == DownB ? s.down : 0;
}

int startup(int character, Move m)
{
    if ((m >= Jab && m <= Dair) || isThrow(m))
        return windows[profile(character,m).offset].first;
    if (const int first = specialStart(character,m)) return first;
    if (m == NeutralB) return 16;
    if (m == DownB) return 3;
    return 4;
}

bool canStart(const Position& s)
{
    const auto& p = s.p;
    if (p.hitlag || p.stun) return false;
    const int a = p.action;
    // Interrupt tests run after the clock advances. Light and heavy
    // landings allow input at animation frame 4, at different speeds.
    if (a == 0x1f || a == 0x20) return s.body.animation >= (a == 0x1f ? 3.f : 3.5f);
    const Move m = action(a);
    if (m >= Jab && m <= Dair && p.character < 12)
        return s.body.animation == profile(p.character,m).duration;
    return (a >= 0x0a && a <= 0x0d) || a == 0x0f || a == 0x10 ||
           (a >= 0x16 && a <= 0x1e) || a == 0x21 || a == 0x22 ||
           a == 0x23 || a == 0x39 || stunned(a);
}

namespace
{
uint32_t press(Move m, int face)
{
    switch (m)
    {
    case FTilt: return A | stick(35*face,0);
    case UTilt: return A | stick(0,35);
    case DTilt: return A | stick(0,-35);
    case FSmash: return A | stick(80*face,0);
    case Fair: return A | stick(72*face,0);
    case Bair: return A | stick(-72*face,0);
    case USmash: case Uair: return A | stick(0,80);
    case DSmash: case Dair: return A | stick(0,-80);
    case FThrow: case BThrow: return R;
    case UpB: return B | stick(0,80);
    case DownB: return B | stick(0,-80);
    case NeutralB: return B;
    default: return A;
    }
}

struct Point { float x, y, vx, vy; };
enum Hop { Ground, Air, Short, Full, Stick, Drop };

struct Arc
{
    Hop hop = Ground;
    int run = 0, approach = 0; // hold before the jump or grounded press
    int launch = 0, drift = 0;
    int jump = 0, after = 0; // optional double jump (one-based), new stick
    bool fast = false;
    bool fullWalk = false; // accelerate after two frames below the dash threshold
};

struct Trial
{
    Move move;
    Arc arc;
    int at, face, post, contact;
    float cost;
    int family;
    float pressure = 0;
};

struct Goal
{
    float x, y;
    bool air;
    bool off;
};

float drag(float v, float friction)
{
    return v - std::clamp(v,-friction,friction);
}

struct Physics
{
    const Detail& b;
    int character, knee, runAt;
    float dash, run, friction, accel, speed, gravity, fall;

    explicit Physics(const Position& s) : b(s.body), character(s.p.character)
    {
        static constexpr int thresholds[] = {14,12,18,14,14,16,16,16,14,13,14,16};
        knee = std::clamp(int(b.squat),2,10);
        runAt = character < 12 ? thresholds[character] : 14;
        dash = std::clamp(b.dashSpeed,20.f,110.f);
        run = std::clamp(b.runSpeed,20.f,100.f);
        friction = std::clamp(b.friction,0.f,2.f);
        accel = std::clamp(b.accel,.01f,.12f);
        speed = std::clamp(b.drift,15.f,75.f);
        gravity = std::clamp(b.gravity,.7f,6.f);
        fall = std::clamp(b.fall,20.f,110.f);
    }

    float steer(float vx, int x) const
    {
        if (std::abs(vx) > speed) return vx - direction(vx)*std::min(1.f,std::abs(vx)-speed);
        return drag(std::clamp(vx+x*accel,-speed,speed),friction);
    }

    void ground(Point& p, int t, int x, bool walking = false) const
    {
        if (!walking && std::abs(x) > 55)
        {
            if (t >= runAt) p.vx = direction(x)*run;
            else if (t == 1) p.vx = direction(x)*dash;
            else if (t >= 7) p.vx = drag(p.vx,b.brake);
        }
        else if (x)
            p.vx = direction(x)*std::max(std::abs(x)*b.walk,p.vx*direction(x)-b.traction);
        else p.vx = drag(p.vx,4*b.traction);
        p.x += p.vx;
    }

    // Yoshi and Ness have a scripted second jump. An aerial cancels it,
    // taking the *current* velocity into ordinary aerial physics. In
    // particular Yoshi moves down initially instead of immediately rising.
    float jumpVelocity(int age, bool backwards) const
    {
        static constexpr float yoshi[] = {
            0,-24.4f,-21,-17.4f,-13.8f,-10,-6.1f,-2.1f,8.2f,20.1f,30.8f,
            40.2f,48.3f,55.3f,60.9f,65.4f,68.6f,70.6f,71.3f
        };
        if (character == 6)
        {
            if (age < int(std::size(yoshi))) return yoshi[age];
            const float t = float(age-18);
            return 71.3f - .48f*t - .045f*t*t;
        }
        if (age == 0) return 0;
        const float peak = backwards ? 31 : 28;
        return age <= peak ? (backwards ? -1.f : 9.f) + age*(backwards ? 1.55f : 1.45f)
                            : 51.f - 1.7f*(age-peak);
    }

    void air(Point& p, const Arc& a, int lift, int t, int face) const
    {
        int x = a.jump && t >= a.jump ? a.after : a.drift;
        if (t == lift && a.hop != Drop)
        {
            x = a.launch;
            const int force = a.hop == Short ? (x ? 36 : 45) :
                              a.hop == Stick ? 80 : (x ? 63 : 77);
            p.vx = b.jumpX*x;
            p.vy = b.jumpMul*force+b.jumpBase;
        }
        if (t == a.jump)
        {
            p.vx = b.doubleX*x;
            p.vy = b.doubleY*(b.jumpMul*80+b.jumpBase);
        }
        if (a.jump && t >= a.jump && (character == 6 || character == 11))
            p.vy = jumpVelocity(t-a.jump,a.after*face<0);
        else p.vy = a.fast && p.vy < 0 ? -b.fast : std::max(-fall,p.vy-gravity);
        p.vx = steer(p.vx,x);
        p.x += p.vx;
        p.y += p.vy;
    }
};

constexpr int horizon = 105;
constexpr int never = 1000;

// A fast fall that reaches the floor earlier can still leave the
// attacker busy longer. Trace the two descents from the current speed,
// not from jump height. A tap replaces one frame of horizontal input.
struct Landing
{
    int at = never, ready = never;
};

Landing descent(const Position& s, const Arena& stage, int drift, bool fast, int ticks)
{
    const Physics physics(s);
    Point p{s.p.x,s.p.y,s.body.vx,s.p.vy};
    const bool fallingFast = p.vy < -physics.fall;
    for (int t = 1; t <= ticks; ++t)
    {
        const auto before = p;
        p.vx = physics.steer(p.vx,fast && t == 1 ? 0 : drift);
        p.vy = fast || fallingFast ? -s.body.fast : std::max(-physics.fall,p.vy-physics.gravity);
        p.x += p.vx;
        p.y += p.vy;
        for (const auto& f : stage.floors)
        {
            if (p.x < f.left || p.x > f.right || p.y > f.height(p.x) ||
                before.y+.01f < f.height(before.x)) continue;
            // A very soft landing can skip the landing animation.
            const int recovery = fast || fallingFast ? 8 : p.vy > -20 ? 1 : 4;
            return {t,t+recovery};
        }
    }
    return {};
}

struct Planner
{
    const Position& s;
    const Arena& arena;
    const std::vector<Floor>& floors;
    const Physics physics;
    const Move required, finish;
    const int last, dir, limit;
    const bool opening, chase, practical;
    std::array<Goal,horizon+1> goals{};
    struct Effect { float stun; Launch travel; };
    std::array<Effect,std::size(windows)> effects{};
    std::vector<Trial> pool;
    std::array<std::optional<Trial>,2> catches;
    std::array<std::optional<Trial>,2> landEarly;
    std::optional<Trial> followHit, firstHit;
    std::optional<Trial> lateGround;
    std::array<std::optional<Trial>,2> rise;
    float left = 32767, right = -32768;
    int projected = 0;

    Planner(const Position& start, const std::vector<practice::Fighter>& path,
            Move move, Move end, bool first, const Arena& stage, int cap, bool preferSimple)
        : s(start), arena(stage), floors(stage.floors), physics(s), required(move), finish(end),
          last(std::min(int(path.size())-1,horizon)),
          dir(direction(path[last].x-s.p.x)), limit(cap), opening(first),
          chase(tech(s.d.action) || miss(s.d.action)), practical(preferSimple)
    {
        for (const auto& f : floors)
        {
            left = std::min(left,f.left);
            right = std::max(right,f.right);
        }
        for (int i = 0; i <= last; ++i)
        {
            const auto& d = path[i];
            const auto& body = centers[d.character < 12 ? d.character : 0];
            const bool spinning = d.action >= 0x33 && d.action <= 0x38;
            const int x = spinning ? body.tumbleX : stunned(d.action) ? body.flinchX : body.x;
            const int y = spinning ? body.tumbleY : stunned(d.action) ? body.flinchY : body.y;
            const bool off = d.air && !floors.empty() &&
                std::none_of(floors.begin(),floors.end(),[&](const auto& f) {
                    return d.x >= f.left && d.x <= f.right && f.height(d.x) <= d.y;
                });
            goals[i] = {d.x+d.facing*x,d.y+(miss(d.action) ? 95 : y),d.air,off};
        }
        for (const auto& attack : profiles[s.p.character < 12 ? s.p.character : 0])
            for (int i = attack.offset; i < attack.offset+attack.count; ++i)
                effects[i] = effectOf(windows[i]);
    }

    Effect effectOf(const Window& b) const
    {
        static constexpr float weights[] = {1,1,.83f,.92f,1,.96f,.93f,.96f,1.19f,1.16f,1.3f,1.1f};
        const float weight = s.d.character < 12 ? weights[s.d.character] : 1;
        const float base = (.1f+.05f*(b.fixed ? b.fixed : b.damage)) *
                           (b.fixed ? 10 : s.d.damage+b.damage);
        const float kb = (base*weight*1.4f+18)*b.scaling*.01f+b.base;
        const float angle = (b.angle == 361 ? 43 : b.angle)*.017453293f;
        const float stun = kb/1.875f;
        return {stun,travel(kb*std::cos(angle),kb*std::sin(angle),0,int(stun),s.victim)};
    }

    bool crosses(float x, float before, float y) const
    {
        if (y >= before) return false;
        if (floors.empty()) return !s.p.air && before >= s.p.y && y <= s.p.y;
        for (const auto& f : floors)
        {
            if (x < f.left || x > f.right) continue;
            const auto level = f.height(x);
            if (before+.01f >= level && y <= level) return true;
        }
        return false;
    }

    // Set aside promising finishing hits even if they leave no time
    // to follow up. The actual trajectory is measured in the emulator.
    float pressure(const Window& box, int contact, float x) const
    {
        const auto& goal = goals[contact];
        const auto& v = effects[&box-windows].travel;
        const float end = goal.x+direction(goal.x-x)*v.dx;
        if (goal.y+v.peak > arena.top || (goal.off && goal.y+v.dy < arena.bottom) ||
            end < arena.left || end > arena.right) return 20000;
        if (left >= right) return 0;
        const float beyond = std::max(left-end,end-right);
        if (beyond <= 0) return 0;
        // A spike only has clear space below a target already offstage.
        return beyond + (goal.off ? .65f*std::max(0.f,-v.dy) : 0);
    }

    // Cost is in units of a roughly centered hit. Favor contacts with time
    // to act again. A last active frame just above a platform can be much
    // better than a hit at the top of the same jump.
    float value(Move m, const Window& box, int contact, int recovery, float x) const
    {
        const auto& goal = goals[contact];
        const auto& effect = effects[&box-windows];
        const int damage = box.damage;
        const float stun = effect.stun;
        const float advantage = std::clamp(stun-recovery,-18.f,26.f);
        float cost = contact*(opening ? .009f : .004f) - .041f*advantage - .008f*stun;
        if (isThrow(m)) cost = .03f - (m == FThrow ? .15f : 0);
        if (chase) cost += .2f*std::max(0,20-s.victim.ticks-contact);
        if (m == finish) cost -= 1;
        if (box.angle < 0 && goal.off) cost -= 2.4f;
        const auto& v = effect.travel;
        const float end = goal.x+direction(goal.x-x)*v.dx;
        if (goal.y+v.peak > arena.top || (goal.off && goal.y+v.dy < arena.bottom) ||
            end < arena.left || end > arena.right) cost -= 2.6f;
        if (box.angle >= 65 && box.angle <= 115 && stun >= 19) cost -= .22f;
        if (m == Dair && damage <= 5 && !goal.air)
            cost += (limit == 1 ? -.25f : -.45f) + .002f*std::abs(x-goal.x);
        return cost;
    }

    void grounded();
    void flight(const Arc&);
    void aerials();
    std::optional<Trial> lateContact(Move, const Arc&, Point, int at, int weak, int end) const;
    std::optional<Trial> lateAerial();
    std::optional<Trial> lateSpike();
    std::optional<Trial> falconDive();
    float specialGap(Move move, const Point& p, int contact) const;
    int specialDelay(Move move) const;
    Plan make(const Trial&) const;
    std::vector<Plan> select(int count);
};

void Planner::grounded()
{
    if (s.p.air || aerial(required)) return;
    const bool running = s.p.action == 0x0f || s.p.action == 0x10;
    // Split the two workers' approaches. Keep the unrestricted search
    // free to try slides and short stops. For practice or a requested
    // move, prefer a walk that keeps the normal attack available.
    const bool walking = (practical || required != Any) && !running && !opening &&
                         !chase && s.p.character < 12 && s.body.walk > 0;
    auto attempt = [&](int t, int run, int input, const Point& at, bool walk = false)
    {
        const int face = input ? direction(input) : s.p.facing;
        const bool fromDash = !walk && std::abs(input) > 55;
        const bool dash = fromDash && t == run;
        for (int id = Jab; id <= DownB; ++id)
        {
            auto m = Move(id);
            if (!matches(required,m) || aerial(m)) continue;
            if (walk && m > DSmash) continue;
            if (t > run && !fromDash && m != FSmash) continue;
            if (m == Dash && !running && !dash) continue;
            if (walking && run && m <= DSmash)
            {
                const bool turn = face != s.p.facing;
                if (dash)
                {
                    // The first few ticks allow forward smash. After
                    // a turn, dashing starts on the next tick.
                    if (m == Dash && t < (turn ? 6 : 5)) continue;
                    if (m == USmash && (t < 2 || (turn && t < 5))) continue;
                    if (m != Dash && m != USmash && !(m == FSmash && t <= 4)) continue;
                }
                else
                {
                    // Two neutral inputs during a dash can still
                    // produce dash attack. A turn also takes time.
                    if (fromDash || (turn && t < 5)) continue;
                    // A held walk turns forward smash into forward
                    // tilt. Release the stick before smashing again.
                    if (t == run && run > 1 && m == FSmash) continue;
                }
            }
            else if (dash && m != Dash && !isThrow(m) && m != USmash && m < UpB) continue;
            if (id >= UpB && t && required == Any && t%4) continue;
            int look = m == FSmash && dir != face && !input ? dir : face;
            const int start = startup(s.p.character,m);
            if (t+start > last && required == Any && s.p.character < 12) continue;
            if (!input && t > 5 && !chase && t%4 && t+start != last) continue;
            ++projected;
            Arc arc{Ground,run,input};
            arc.fullWalk = walk;
            const int family = !run ? 0 : dash ? 1 : t == run ? 2 : 3;
            if (id >= UpB)
            {
                int i = std::min(t+start,last);
                if (required == Any && m != finish && !opening && !chase && s.p.character < 12 &&
                    specialGap(m,at,i) > 1) continue;
                const float x = at.x+face*(m == NeutralB ? 460 : 125);
                const float y = at.y+(m == UpB ? 460 : 200);
                float cost = (std::abs(x-goals[i].x)+std::abs(y-goals[i].y))/300 + .55f+t*.014f;
                if (m == finish) cost -= 1;
                pool.push_back({m,arc,t+1,look,0,i,cost,family});
                continue;
            }
            const auto& attack = profile(s.p.character,m);
            float best = 1000, launch = 0;
            int contact = 0;
            for (int k = 0; k < attack.count; ++k)
            {
                const auto& b = windows[attack.offset+k];
                for (int j = b.first; j <= b.last && t+j <= last; ++j)
                {
                    const auto& d = goals[t+j];
                    // A grounded grab can catch an airborne hurtbox.
                    // Include the dash slide when there is no grounded
                    // opponent in the way to stop or push along with us.
                    float x = at.x;
                    if (isThrow(m) && d.air)
                    {
                        float vx = at.vx;
                        for (int f = 0; f < j; ++f)
                        {
                            vx = drag(vx,4*s.body.traction);
                            x += vx;
                        }
                    }
                    const float dx = (d.x-x-look*b.x)/(b.rx+165.f);
                    const float dy = (d.y-at.y-b.y)/(b.ry+145.f);
                    float cost = dx*dx+dy*dy;
                    if (isThrow(m) && d.air && cost > 2.25f && required == Any) continue;
                    if (cost > 3.2f && t && required == Any) continue;
                    cost += value(m,b,t+j,attack.duration-j,at.x);
                    if (cost < best)
                    {
                        best = cost;
                        contact = t+j;
                        launch = pressure(b,contact,at.x);
                    }
                }
            }
            if (required == Any && isThrow(m) && contact && goals[contact].air && !opening && !chase)
            {
                // A falling target is often only low enough on the
                // last tick of stun. Keep a catch even when the
                // overlapping aerials are much closer to its center.
                auto& caught = catches[dash];
                if (!caught || best < caught->cost)
                    caught = Trial{m,arc,t+1,look,0,contact,best,family};
                continue;
            }
            // Landing sooner gives us the option of waiting for the
            // opponent to fall into the low part of a grounded attack.
            if (!input && t >= 3 && !opening && !chase && t+start == last && contact &&
                s.d.air && goals.front().y-goals[last].y > 300 && best < 1 &&
                (!lateGround || best < lateGround->cost))
                lateGround = Trial{m,arc,t+1,look,0,contact,best,family,launch};
            if (!t && !running && required != Any) best = -5;
            else if (!t) best -= .26f;
            else if (!input && !chase) best += .18f;
            if (t > run && input) best += .20f;
            if (run && direction(input) != s.p.facing) best += .20f;
            if (best < 6 || (!t && required != Any))
                pool.push_back({m,arc,t+1,look,0,contact,best,family,launch});
        }
    };
    auto approach = [&](int input, bool walk)
    {
        Point p{s.p.x,s.p.y,s.body.vx,0};
        const bool dash = !walk && std::abs(input) > 55;
        const bool turn = walking && input && direction(input) != s.p.facing;
        // Turning allows an attack before walking speed kicks in.
        // These are motion estimates. The game resolves each input.
        const int delay = turn ? (dash ? 5 : 11) : 0;
        for (int t = input ? 1 : 0; t < std::min(54,last); ++t)
        {
            if (t > delay) physics.ground(p,t-delay,walk && t <= 2 ? dir*44 : input,walk);
            if (walk && t < 5) continue;
            attempt(t,t,input,p,walk);
            if (!input || t+2 >= last) continue;
            if (!dash && (!walking || (required != Any && required != FSmash))) continue;
            Point stop = p;
            physics.ground(stop,1,0);
            physics.ground(stop,2,0);
            attempt(t+2,t,input,stop,walk);
        }
    };
    // After two ticks of walking we can accelerate without dashing.
    if (walking && required <= DSmash) approach(80*dir,true);
    for (int input : {0,44*dir,80*dir}) approach(input,false);
}

void Planner::flight(const Arc& a)
{
    const int lift = a.hop == Air ? 0 : a.hop == Drop ? 1 : a.run+physics.knee+1;
    const int from = a.jump ? a.jump+1 : std::max(1,lift);
    if (from > last) return;
    const int look = a.run ? direction(a.approach) : s.p.facing;
    const bool turn = a.jump && a.after*look < 0 &&
                      (s.p.character == 6 || s.p.character == 8 || s.p.character == 10);
    const bool cancel = a.jump && (s.p.character == 6 || s.p.character == 11);

    // Trace once per approach, then intersect every active window with
    // the actual future positions of the defender. For jump cancels the
    // trajectory changes on the attack press, so retrace just that tail.
    std::array<Point,horizon+40> path;
    path[0] = {s.p.x,s.p.y,s.body.vx,s.p.vy};
    int landed = never;
    const int end = last+32;
    for (int t = 1; t <= end; ++t)
    {
        auto& p = path[t];
        p = path[t-1];
        if (t < lift)
        {
            physics.ground(p,t,t <= a.run ? a.approach : 0);
            continue;
        }
        physics.air(p,a,lift,t,look);
        if (a.hop != Drop && crosses(p.x,path[t-1].y,p.y))
        {
            landed = t;
            break;
        }
    }
    if (from > std::min(last,landed)) return;
    const int post = a.jump ? a.after : a.drift;
    const int family = a.jump ? (cancel && from+6 < last ? 10 : 9) : int(a.hop)+3;
    const float penalty = (a.run ? .10f : 0) + (a.jump ? .13f : 0) +
                           (a.fast ? .04f : 0) + (a.hop == Stick ? .055f : 0);
    for (int at = from; at <= std::min(last,landed); ++at)
    {
        const int face = turn && at >= a.jump+5 ? -look : look;
        const auto& before = path[at-1];
        int land = landed;
        std::array<Point,36> tail;
        if (cancel)
        {
            auto p = before;
            land = never;
            for (int j = 0; j < int(tail.size()); ++j)
            {
                const float prev = p.y;
                p.vy = std::max(-physics.fall,p.vy-physics.gravity);
                p.vx = physics.steer(p.vx,post);
                p.x += p.vx;
                p.y += p.vy;
                tail[j] = p;
                if (crosses(p.x,prev,p.y)) { land = at+j; break; }
            }
        }
        for (int id = Nair; id <= Dair; ++id)
        {
            const auto m = Move(id);
            if (!matches(required,m)) continue;
            const int axis = m == Fair ? 80*face : m == Bair ? -80*face : 0;
            if (at == lift && (axis != a.launch || a.hop == Stick)) continue;
            const auto& attack = profile(s.p.character,m);
            const int first = windows[attack.offset].first;
            if (at+first-1 > std::min(last,land)) continue;
            ++projected;
            const float dv = at == lift ? 0 :
                physics.steer(before.vx,axis) - physics.steer(before.vx,post);
            float best = 1000, launch = 0;
            int contact = 0;
            for (int k = 0; k < attack.count; ++k)
            {
                const auto& b = windows[attack.offset+k];
                const int to = std::min({b.last,last-at+1,land-at+1,int(tail.size())});
                if (b.first > to) break;
                for (int j = b.first; j <= to; ++j)
                {
                    const int t = at+j-1;
                    const auto& p = cancel ? tail[j-1] : path[t];
                    const auto& d = goals[t];
                    const float dy = (d.y-p.y-b.y)/(b.ry+150.f);
                    if (std::abs(dy) > 1.55f) continue;
                    const float dx = (d.x-p.x-dv*j-face*b.x)/(b.rx+165.f);
                    const float dist = dx*dx+dy*dy;
                    if (dist > 2.25f) continue;
                    const int lag = std::min(attack.duration-j,land-t+(a.fast ? 7 : 3));
                    float cost = dist + value(m,b,t,lag,p.x) + penalty;
                    if (!k && !opening && !chase && !a.jump && attack.count > 1 &&
                        windows[attack.offset+1].first > b.last+1)
                    {
                        const auto& next = windows[attack.offset+1];
                        const auto stun = effects[attack.offset].stun;
                        // Landing between swings can turn the weak hit
                        // into a grounded link, even with multihits off.
                        if (!a.fast && j == first && land > t && land-at+1 < next.first &&
                            stun >= lag+startup(s.p.character,FThrow))
                        {
                            auto& bestLink = landEarly[post != 0];
                            const float score = dist + .28f*lag;
                            if (!bestLink || score < bestLink->cost)
                                bestLink = Trial{m,a,at,face,post,t,score,family};
                        }
                        if (limit != 1 && d.air && land-at+1 >= next.first && stun > next.first-j)
                        {
                            // Aiming the strongest swing at the undisturbed
                            // target can put every press too early. Also
                            // intersect the first hit and keep drifting.
                            const float error = dist+.005f*at;
                            if ((practical || required != Any) && j == first && !a.fast && post == dir*80 &&
                                (!firstHit || error < firstHit->cost))
                                firstHit = Trial{m,a,at,face,post,t,error,family,pressure(b,t,p.x)};

                            // A crossover can require following the new
                            // launch in the opposite direction instead.
                            const int toward = direction(d.x-p.x-dv*j);
                            if (!a.run && next.damage > b.damage && post*toward < 0 &&
                                (!followHit || cost < followHit->cost))
                                followHit = Trial{m,a,at,face,80*toward,t,cost,family};
                        }
                    }
                    // Keep a simple rising launcher under a high target.
                    // Stopping horizontal drift at takeoff can leave
                    // another vertical follow-up in reach.
                    if (!opening && !chase && s.d.air && s.d.y-s.p.y > 1000 &&
                        b.angle >= 65 && b.angle <= 115 && !post && p.vy > 0 &&
                        (a.hop == Full || a.jump) && !cancel && cost < 0)
                    {
                        auto& setup = rise[a.jump != 0];
                        if (!setup || cost < setup->cost)
                            setup = Trial{m,a,at,face,post,t,cost,family,pressure(b,t,p.x)};
                    }
                    // Prefer a hit a tick *before* crossing the floor.
                    // A touching landing frame can cancel the attack.
                    if (t == land) cost += .42f;
                    if (m == Dair && b.damage <= 5 && !d.air)
                    {
                        const int gap = s.p.character == 6 ? 2 : 3;
                        const int hits = limit ? limit : 6;
                        cost += std::min(1.4f,.18f*std::abs(land-t-1-(hits-1)*gap));
                    }
                    if (cost < best)
                    {
                        best = cost;
                        contact = t;
                        launch = pressure(b,t,p.x);
                    }
                }
            }
            if (contact)
                pool.push_back({m,a,at,face,post,contact,best,family,launch});
        }
    }
}

void Planner::aerials()
{
    if (required != Any && !aerial(required)) return;
    const int toward = dir*80;
    if (s.p.air)
    {
        for (int x : {toward,0,-toward,dir*40,-dir*40})
        {
            flight({Air,0,0,0,x});
            flight({Air,0,0,0,x,0,0,true});
            if (!s.body.jumps) continue;
            for (int jump = 1; jump <= std::min(last-3,64); ++jump)
            {
                if (jump == 1 && x != toward) continue;
                for (int after : {toward,0,-toward})
                    flight({Air,0,0,0,x,jump,after});
            }
        }
        return;
    }
    if (s.d.y < s.p.y-100) flight({Drop,0,0,0,toward});
    const bool curved = s.p.character == 6 || s.p.character == 11;
    const int maxRun = std::min({last-physics.knee-3,36,
        std::max(6,int(std::abs(goals[last].x-s.p.x)/physics.run)+4)});
    for (int run = 0; run <= maxRun; ++run)
    {
        if (run > 10 && run%2) continue;
        for (auto hop : {Short,Full,Stick})
        {
            for (int launch : {0,toward,-toward})
            {
                if (hop == Stick && launch) continue;
                for (int x : {toward,0,-toward})
                {
                    const int lift = run+physics.knee+1;
                    const Arc a{hop,run,toward,launch,x};
                    flight(a);
                    if (!run && hop != Stick)
                        flight({hop,0,0,launch,x,0,0,true});
                    // Interleave short/full jumps with an independent
                    // second jump and optional direction reversal.
                    if (s.body.jumps < 2 || (hop == Stick && (!curved || run)) || last <= lift+4 ||
                        (run && (run%3 || x != toward || launch == -toward))) continue;
                    if (!curved && (opening || (x != toward && (launch || x)))) continue;
                    const int step = curved && !run ? 1 : 3;
                    for (int j = lift+2; j <= std::min(lift+38,last-3); j += step)
                    {
                        for (int after : {toward,0,-toward})
                            flight({hop,run,toward,launch,x,j,after});
                    }
                }
            }
        }
    }
}

// Follow a single swing until the first plausible contact. Scoring
// every intersecting frame would let a clean hit pass through the
// defender so we could claim a weaker hit later in the same swing.
std::optional<Trial> Planner::lateContact(Move m, const Arc& arc, Point p, int at, int weak, int end) const
{
    const auto& attack = profile(s.p.character,m);
    const int face = s.p.facing;
    const int axis = int8_t(press(m,face) >> 8);
    int k = attack.offset;
    const int through = std::min(windows[end].last,last-at+1);
    for (int age = 1; age <= through; ++age)
    {
        const int t = at+age-1;
        const float y = p.y;
        physics.air(p,{Air,0,0,0,age == 1 ? axis : 0},0,t,face);
        if (crosses(p.x,y,p.y)) return {};
        while (k < end && age > windows[k].last) ++k;
        const auto& box = windows[k];
        if (age < box.first) continue;
        const float gap = goals[t].x-p.x;
        const float dx = (gap-face*box.x)/(box.rx+165.f);
        const float dy = (goals[t].y-p.y-box.y)/(box.ry+150.f);
        if (dx*dx+dy*dy > 1.25f) continue;
        const auto& effect = effects[k];
        if (age < weak || effect.stun >= effects[attack.offset].stun) return {};

        // Check whether we can still catch up after the attack ends
        // or a platform lets us land and move again. A long launch
        // alone is already covered by the ordinary finishing trials.
        const int side = direction(gap);
        const int follow = side*80;
        int lag = attack.duration-age;
        float speed = physics.speed;
        for (int f = 1; f <= lag; ++f)
        {
            const float prev = p.y;
            physics.air(p,{Air,0,0,0,follow},0,t+f,face);
            if (!crosses(p.x,prev,p.y)) continue;
            lag = f+3;
            speed = std::max(physics.run,physics.speed);
            break;
        }
        const float margin = effect.stun-lag;
        const float distance = std::abs(goals[t].x+side*effect.travel.dx-p.x);
        if (margin < 5 || distance > speed*margin+420) return {};

        // Leave room for error on both the crossover and the timing
        // of the weak hit. Prefer a follow-up that needs no turnaround.
        const float offset = std::abs(gap)/(box.rx+165.f);
        const float cost = std::abs(offset-.4f) + .3f*std::abs(dx)
            + (follow*face < 0 ? .2f : 0) - .025f*std::min(24.f,margin)
            + .1f*std::max(0,3-(last-t)) + .1f*std::max(0,weak+2-age);
        return Trial{m,arc,at,face,follow,t,cost,0};
    }
    return {};
}

// A lingering aerial can meet the same target on the same frame as a
// fresh one, but leave a much shorter chase. Intercept with the weak
// part of a single swing. Drift into position, release for the attack,
// then follow the launch only once the hit actually connects.
std::optional<Trial> Planner::lateAerial()
{
    if (opening || chase || !s.d.air || s.p.character >= 12) return {};
    const int lift = s.p.air ? 0 : physics.knee+1;
    const int hold = practical ? 40 : 80;
    std::optional<Trial> best;
    for (Move m : {Nair,Fair,Bair,Uair,Dair})
    {
        if (!matches(required,m)) continue;
        const auto& attack = profile(s.p.character,m);
        const int first = attack.offset;
        int weak = 0, end = first;
        for (int k = first+1; k < first+attack.count; ++k)
        {
            // A fixed-knockback setup can lead directly into a new hit
            // that scales with damage, as in Fox's up air. At low
            // percent the second hit can project less stun.
            const auto& prev = windows[k-1];
            const auto& next = windows[k];
            if (next.first > prev.last+1 || (prev.fixed && !next.fixed)) break;
            if (!weak && effects[k].stun < effects[first].stun) weak = next.first;
            end = k;
        }
        if (!weak || lift+weak > last) continue;
        for (Hop hop : {Air,Short,Full})
        {
            if ((hop == Air) != s.p.air) continue;
            for (int x : {0,hold,-hold})
            {
                const Arc arc{hop,0,0,0,x};
                Point before{s.p.x,s.p.y,s.body.vx,s.p.vy};
                for (int t = 1; t < lift; ++t) physics.ground(before,t,0);
                if (lift) physics.air(before,arc,lift,lift,s.p.facing);
                for (int at = lift+1; at+weak-1 <= last; ++at)
                {
                    ++projected;
                    auto hit = lateContact(m,arc,before,at,weak,end);
                    if (hit && (!best || hit->cost < best->cost)) best = hit;
                    const float y = before.y;
                    physics.air(before,arc,lift,at,s.p.facing);
                    if (crosses(before.x,y,before.y)) break;
                }
            }
        }
    }
    return best;
}

// When the target is drifting over the ledge, meeting them as early
// as possible can send them into the floor or leave an easy recovery.
// Try jumping straight up and starting outward drift after the attack.
// Aim for the near side of the last reachable offstage position.
std::optional<Trial> Planner::lateSpike()
{
    if (opening || chase || s.p.air || !matches(required,Dair) || goals[0].off ||
        !goals[last].off || s.d.y <= s.p.y) return {};
    const auto& move = profile(s.p.character,Dair);
    const auto& box = windows[move.offset];
    if (box.angle >= 0 || last < physics.knee+box.first) return {};
    std::optional<Trial> best;
    for (auto hop : {Short,Full})
    {
        const Arc arc{hop};
        const int lift = physics.knee+1;
        Point p{s.p.x,s.p.y,0,0};
        for (int t = lift; t <= last; ++t)
        {
            const float before = p.y;
            physics.air(p,arc,lift,t,s.p.facing);
            if (crosses(p.x,before,p.y)) break;
            const auto& goal = goals[t];
            if (!goal.off || std::abs(goal.y-p.y-box.y) > box.ry+150) continue;
            ++projected;
            float vx = 0, x = p.x;
            for (int j = 1; j <= box.last && t-j+1 >= lift; ++j)
            {
                if (j > (practical ? 3 : 1)) vx = physics.steer(vx,dir*80);
                x += vx;
                if (j < box.first) continue;
                const float gap = dir*(goal.x-x-s.p.facing*box.x);
                if (gap < 0 || gap > box.rx+115) continue;
                const float cost = last-t + std::abs(goal.y-p.y-box.y)/(box.ry+150.f);
                // If a lingering hit covers the same contact, leave a
                // poll before stun ends and avoid jumping on the very
                // first actionable poll. Verify both in the emulator.
                auto setup = arc;
                int at = t-j+1;
                if (practical && j < box.last && at > lift)
                {
                    --at;
                    if (at > lift) setup.run = 1;
                }
                if (!best || cost < best->cost)
                    best = Trial{Dair,setup,at,s.p.facing,dir*80,t,cost,0,pressure(box,t,x)};
                break;
            }
        }
    }
    return best;
}

// Falcon Dive can grab long after startup. Test the moving grab volume
// against the same defender forecast used for normals. Stun only has
// to cover the catch. The throw animation keeps the victim captured.
std::optional<Trial> Planner::falconDive()
{
    if (s.p.character != 7 || !matches(required,UpB) || last < dive.first) return {};
    const auto v = effectOf(dive).travel;
    std::optional<Trial> best;
    auto aim = [&](const Point& at, const Arc& arc, int delay, int steer, bool air, float delayCost)
    {
        const int face = steer ? direction(steer) : s.p.facing;
        ++projected;
        // The move resets momentum. Stick drift accumulates on
        // top of the animation, with a turn on the first grab tick.
        float x = at.x, vx = 0;
        for (int age = 1; age <= std::min(dive.last,last-delay); ++age)
        {
            const float cap = .8f*physics.speed;
            if (age > 1) vx = drag(std::clamp(vx+1.1f*physics.accel*steer,-cap,cap),physics.friction);
            x += vx;
            if (age < dive.first) continue;
            const auto& box = diveReach[age-dive.first];
            const auto& d = goals[delay+age];
            const float dx = (d.x-x)*face-box[air ? 0 : 2];
            const float dy = d.y-at.y-box[air ? 1 : 3];
            float miss = dx*dx/(265*265) + dy*dy/(245*245);
            if (age == dive.first && !d.air)
                miss = std::min(miss,((dx-231)*(dx-231)+dy*dy)/(305*305));
            if (miss > 1.8f) continue;
            const float end = d.x+face*v.dx;
            const bool lethal = end < arena.left || end > arena.right || d.y+v.peak > arena.top;
            const float out = left >= right ? 0 : std::max({0.f,end-right,left-end});
            const float cost = miss+delayCost*delay+.005f*age-(lethal ? 2 : std::min(1.f,out/6000));
            if (!best || cost < best->cost)
                best = Trial{UpB,arc,delay+1,face,steer,delay+age,cost,0,lethal ? 20000.f : out};
        }
    };
    const bool air = s.p.air;
    for (int steer : {dir*80,0,-dir*80})
    {
        const Arc arc{air ? Air : Ground,0,0,0,steer};
        Point at{s.p.x,s.p.y,s.body.vx,s.p.vy};
        for (int delay = 0; delay <= std::min(18,last-dive.first); ++delay)
        {
            if (delay)
            {
                const float before = at.y;
                if (air) physics.air(at,arc,0,delay,s.p.facing);
                else physics.ground(at,delay,0);
                if (air && crosses(at.x,before,at.y)) break;
            }
            if (delay > 3 && delay%3) continue;
            aim(at,arc,delay,steer,air,.045f);
        }
    }

    // A launcher can send the opponent above the reach of an immediate
    // grab. Gain height first. Steering into the jump and steering the
    // grab are independent, especially when the target crosses overhead.
    // Let the unrestricted worker keep extending juggles. A jump into
    // the grab can end them early and crowd out alternative finishers.
    if (!practical && required != UpB && finish != UpB) return best;
    if (opening || chase || !s.d.air || !s.body.jumps ||
        (best && (best->pressure > 0 || required == UpB || finish == UpB))) return best;
    const int lift = air ? 0 : physics.knee+1;
    auto riseToGrab = [&](int jump) {
        if (std::max(lift,jump)+dive.first > last) return;
        for (int x : {0,dir*80,-dir*80})
        {
            Arc arc{air ? Air : Full,0,0,x,x,jump,x};
            Point at{s.p.x,s.p.y,s.body.vx,s.p.vy};
            for (int t = 1; t+dive.first <= last; ++t)
            {
                if (t < lift)
                {
                    physics.ground(at,t,0);
                    continue;
                }
                const float before = at.y;
                physics.air(at,arc,lift,t,s.p.facing);
                if (crosses(at.x,before,at.y)) break;
                if (t < jump) continue;
                if (at.vy < 0) break;
                for (int steer : {dir*80,0,-dir*80}) aim(at,arc,t,steer,true,.012f);
            }
        }
    };
    riseToGrab(air ? 1 : 0);
    if (!air && s.body.jumps >= 2)
    {
        riseToGrab(lift+3);
        riseToGrab(lift+9);
    }
    return best;
}

float Planner::specialGap(Move move, const Point& p, int contact) const
{
    const bool ranged = move == NeutralB || (move == UpB && s.p.character == 6) ||
                        (move == DownB && s.p.character == 9);
    const auto& d = goals[contact];
    // Leave room for hurtbox size, momentum and projectiles, and
    // for vertical travel during an up or down special.
    const float dx = (d.x-p.x)/(ranged ? 2400 : 1100);
    const float height = d.y-p.y-200;
    const bool vertical = (move == UpB && height > 0) ||
                          (move == DownB && (height < 0 || s.p.character == 9));
    const float dy = height/(vertical ? 2200 : 900);
    return dx*dx+dy*dy;
}

// Specials without a measured trajectory used to fill every spare
// trial with the same few presses, even against a distant opponent.
// For a free search, coast until the target is closest to the move's
// approximate reach. The emulator still decides whether it connects.
int Planner::specialDelay(Move move) const
{
    const int first = std::max(1,specialStart(s.p.character,move));
    Point p{s.p.x,s.p.y,s.body.vx,s.p.vy};
    float best = 1;
    int delay = -1;
    for (int t = 0; t+first <= last && t <= 32; ++t)
    {
        if (t)
        {
            if (s.p.character == 7 && move == UpB) break; // already aimed by falconDive
            const float before = p.y;
            physics.air(p,{Air},0,t,s.p.facing);
            if (crosses(p.x,before,p.y)) break;
        }
        const float cost = specialGap(move,p,t+first)+.012f*t;
        if (cost < best) { delay = t; best = cost; }
    }
    return delay;
}

Plan Planner::make(const Trial& t) const
{
    const auto& a = t.arc;
    Plan plan{t.move,std::vector<uint32_t>(t.at),t.post,a.fast,t.pressure};
    const int lift = a.run+physics.knee+1;
    for (int f = 1; f < t.at; ++f)
    {
        auto& pad = plan.pads[f-1];
        if (f <= a.run) pad = stick(a.fullWalk && f <= 2 ? 44*t.face : a.approach,0);
        else if (a.hop == Ground) continue;
        else if (a.hop == Drop && f == 1) pad = stick(0,-80);
        else if (a.hop != Air && a.hop != Drop && f <= lift)
        {
            if (a.hop == Stick) pad = stick(0,80);
            else
            {
                const bool start = f == a.run+1;
                const int face = a.run ? direction(a.approach) : s.p.facing;
                pad = stick(start && a.launch*face < 0 ? 0 : a.launch,0);
                if (start || a.hop == Full) pad |= C;
            }
        }
        else if (a.jump && f >= a.jump) pad = stick(a.after,0) | (f == a.jump ? C : 0);
        else pad = stick(a.drift,0);
    }
    // Up+A directly out of a dash can become a dash attack. Roll
    // the stick up one tick earlier, then cancel the jump squat with
    // up smash. A walk or a deliberate stop needs no such input.
    if (t.move == USmash && (practical || required == USmash) && a.hop == Ground &&
        !a.fullWalk && a.run >= 2 && a.run+1 == t.at && std::abs(a.approach) > 55 &&
        (t.face == s.p.facing || a.run > 5))
        plan.pads[a.run-1] = stick(t.face*38,75);
    plan.pads.back() = press(t.move,t.face);
    if (a.fullWalk && t.move == FTilt)
        plan.pads.back() = A | stick(80*t.face,goals[t.contact].y > s.p.y+300 ? 30 : 0);
    if (a.hop != Air && a.hop != Ground && a.hop != Drop && t.at == lift)
    {
        plan.pads.back() = (plan.pads.back() & ~0xff00u) | stick(a.launch,0);
        if (a.hop == Full) plan.pads.back() |= C;
    }
    return plan;
}

std::vector<Plan> Planner::select(int count)
{
    std::vector<Plan> out;
    auto append = [&](Plan plan) {
        if (int(out.size()) == count) return;
        // Two different approaches can become identical once the
        // stick is released before the attack. Compare what will play.
        if (practical) prepareStick(plan.pads);
        for (const auto& other : out)
            if (other.move == plan.move && plan.drift == other.drift &&
                plan.fast == other.fast && plan.driftOnHit == other.driftOnHit &&
                plan.pads == other.pads) return;
        out.push_back(std::move(plan));
    };
    if (!s.p.air && chase)
    {
        // A tech can carry the defender through the attacker. Include
        // walks and short dash releases timed around the end of roll
        // invulnerability, even when a free-run projection overshoots.
        const int near = direction(s.d.x-s.p.x);
        for (int when : {20,22,24})
        {
            for (Move m : {FSmash,DSmash,USmash,DTilt,FThrow})
            {
                if (!matches(required,m)) continue;
                const int wait = when-s.victim.ticks-startup(s.p.character,m);
                if (wait < 1 || wait >= last) continue;
                const int side = direction(goals[std::min(last,when)].x-s.p.x);
                if (m == FSmash || m == USmash)
                    append(make({m,{Ground,std::max(0,wait-2),near*80},wait+1,near,0,0,0,0}));
                append(make({m,{Ground,wait,side*44},wait+1,side,0,0,0,0}));
            }
        }
    }

    if (!s.p.air && opening && (required == Any || required == UTilt))
    {
        // Walking into a standing fighter can push them along the floor.
        // Keep a few simple starts even when the free-walk estimate misses.
        append({UTilt,{press(UTilt,s.p.facing)},0,false});
    }
    if (!s.p.air && !opening && !chase && matches(required,Nair) && s.d.air &&
        s.d.y > s.p.y+500 && std::abs(s.p.x-goals[last].x) < 350 &&
        dir*(s.d.x-s.p.x) <= 0)
    {
        // If the defender is going to cross over us, a late neutral air
        // can send them back offstage. Wait for the crossing before
        // drifting so that the hit is on the intended side.
        const int at = last-startup(s.p.character,Nair)-1;
        // Also try meeting the crossover earlier. It gives the jump
        // some slack when the defender would be able to act soon.
        if (practical && at > physics.knee+4)
            append(make({Nair,{Short},at-2,s.p.facing,dir*80,0,0,0}));
        if (at > physics.knee+2)
            append(make({Nair,{Short},at,s.p.facing,dir*80,0,0,0}));
    }
    if (!s.p.air && !opening && !chase && s.d.air && goals[0].off &&
        matches(required,Fair) && goals[last].y < s.p.y+600)
    {
        // Dashing off an edge can preserve the second jump for recovery.
        // Account for the slide while turning around after a landing.
        Point p{s.p.x,s.p.y,s.body.vx,0};
        const int turn = dir == s.p.facing ? 0 : 5;
        const int end = std::min(last-startup(s.p.character,Fair),turn+10);
        for (int t = 1; t <= end; ++t)
        {
            physics.ground(p,t-turn,t <= turn ? 0 : dir*80);
            if (std::any_of(floors.begin(),floors.end(),[&](const auto& f) {
                return p.x >= f.left && p.x <= f.right && std::abs(f.height(p.x)-p.y) < 180;
            })) continue;
            append(make({Fair,{Ground,t,dir*80},t+1,dir,dir*80,0,0,0}));
            break;
        }
    }
    if (!s.p.air && !opening && !chase && matches(required,Dair) && limit != 1 &&
        s.p.character < 12 && windows[profile(s.p.character,Dair).offset].damage <= 5 &&
        (!s.d.air || (std::abs(s.d.y-s.p.y) < 180 && last >= 15)) &&
        last >= physics.knee+startup(s.p.character,Dair))
    {
        // A rising drill can cross a grounded target repeatedly by
        // steering back after a slanted takeoff.
        for (int tilt : {-dir*80,dir*80})
            append(make({Dair,{Short,0,0,tilt,-tilt},physics.knee+2,s.p.facing,-tilt,0,0,0}));
        if (s.d.air)
            for (int wait : {1,0})
                append(make({Dair,{Short},physics.knee+1+wait,s.p.facing,dir*40,0,0,0}));
    }
    if (!s.p.air && !opening && !chase && s.d.air && matches(required,USmash) && dir != s.p.facing &&
        std::abs(s.d.x-s.p.x) < 520 && std::abs(s.d.y-s.p.y) < 280 &&
        last >= startup(s.p.character,USmash)+5)
        append(make({USmash,{Ground,5,dir*80},6,dir,0,0,0,0}));
    if (!s.p.air && !opening && !chase && s.d.air && s.body.jumps >= 2 &&
        s.d.y-s.p.y > 600 && last <= 17 && matches(required,Uair))
    {
        // A tumbling limb can still be in reach after the center has
        // passed the edge of the hitbox. Canceling the second jump
        // keeps Yoshi and Ness low enough to act again after a hit.
        const int jump = physics.knee+3, x = dir*80;
        if (jump+startup(s.p.character,Uair) <= last)
        {
            if (s.p.character == 6 || s.p.character == 11)
                append(make({Uair,{Stick,0,0,0,x,jump,0},jump+1,s.p.facing,x,0,0,0}));
            if (std::none_of(pool.begin(),pool.end(),[](const auto& t){ return t.move == Uair; }))
                for (int delay : {0,1})
                    append(make({Uair,{Full,0,0,x,x,jump,x},jump+1+delay,s.p.facing,x,0,0,0}));
        }
    }
    if (!s.p.air && !opening && !chase && matches(required,USmash) && limit != 1 &&
        s.p.character < 12 && windows[profile(s.p.character,USmash).offset].fixed &&
        last >= 5 + startup(s.p.character,USmash) && std::abs(s.d.x-s.p.x) < 700)
    {
        // A linking hit often has low fixed knockback. Catch a grounded
        // flinch at the edge of its range and let the later hits launch.
        for (int walk : {5,0,3})
            append(make({USmash,{Ground,walk,dir*35},walk+1,dir,0,0,0,0}));
    }
    std::vector<Plan> falling;
    if (!s.p.air && opening && s.p.character < 12)
    {
        // For short-range starts keep a straight, falling hop. Work
        // backwards from touchdown so the last impact of a drill and
        // the landing cancel fit together, even at a three-hit cap.
        const Arc hop{Short};
        const int lift = physics.knee+1;
        Point root{s.p.x,s.p.y,s.body.vx,0};
        for (int t = lift; t <= last+2; ++t)
        {
            const float before = root.y;
            physics.air(root,hop,lift,t,s.p.facing);
            if (!crosses(root.x,before,root.y)) continue;
            for (Move m : {Dair,Nair,Fair,Bair,Uair})
            {
                if (!matches(required,m)) continue;
                const auto& move = profile(s.p.character,m);
                const auto& first = windows[move.offset];
                int hit = first.first;
                if (m == Bair && dir == s.p.facing && t-hit > lift+3)
                {
                    // Cross the defender just before the hit, then brake
                    // back toward them. The stick need not be held for
                    // the entire jump or only at full deflection.
                    const int at = t-hit-1;
                    int start = lift+1;
                    float best = 1e9f;
                    for (int from = start; from < at; ++from)
                    {
                        float x = s.p.x, vx = 0;
                        for (int f = from; f < t-1; ++f)
                        {
                            vx = physics.steer(vx,dir*(f < at ? 40 : -80));
                            x += vx;
                        }
                        const float cost = std::abs(dir*(x-s.d.x)-std::max(40,-first.x/2));
                        if (cost < best) { best = cost; start = from; }
                    }
                    for (int offset : {0,-2,2})
                    {
                        auto plan = make({Bair,hop,at,s.p.facing,-dir*80,0,0,0});
                        for (int f = std::max(start+offset,lift+1); f < at; ++f)
                            plan.pads[f-1] = stick(dir*40,0);
                        falling.push_back(std::move(plan));
                    }
                }
                if (m == Dair && first.damage < 6)
                {
                    int count = 1, previous = first.last;
                    for (int i = 1; i < move.count && (!limit || count < limit); ++i)
                    {
                        const auto& part = windows[move.offset+i];
                        if (part.first > previous+1) { hit = part.first; ++count; }
                        previous = part.last;
                    }
                }
                for (int early : {0,2})
                {
                    int at = t-hit-early;
                    if (at <= lift || at > last) continue;
                    auto plan = make({m,hop,at,s.p.facing,0,t-1,0,0});
                    if (required == Any && m != Dair && m != Nair) falling.push_back(std::move(plan));
                    else append(std::move(plan));
                    if (m == Fair)
                        falling.push_back(make({m,hop,at,s.p.facing,dir*80,0,0,0}));
                }
            }
            break;
        }
    }
    if (required != Any) for (auto& plan : falling) append(std::move(plan));
    const auto ordinary = out.size();
    if (auto spike = lateSpike()) append(make(*spike));
    if (auto special = falconDive(); special &&
        (special->pressure > 0 || required == UpB || finish == UpB)) append(make(*special));
    if (lateGround) append(make(*lateGround));
    for (const auto& t : rise) if (t) append(make(*t));
    const auto links = out.size();
    for (const auto& t : catches) if (t) append(make(*t));
    for (const auto& t : landEarly) if (t) append(make(*t));
    if (followHit) append(make(*followHit));
    if (firstHit) append(make(*firstHit));
    for (auto i = ordinary; i < out.size(); ++i)
        out[i].kind = i < links ? Plan::Variation : Plan::Link;

    // Keep one weak contact alongside the fresh attacks. Let its
    // follow-ups compete immediately in the ordinary search.
    if (auto late = lateAerial())
    {
        auto plan = make(*late);
        plan.driftOnHit = true;
        plan.kind = Plan::Variation;
        append(std::move(plan));
    }

    // In the second search, favor contact away from the end of stun
    // and simple approaches before similar arcs get deduplicated. The
    // unrestricted search can still take a precision route to a KO.
    if (practical)
        for (auto& t : pool)
        {
            const auto& a = t.arc;
            if (!opening) t.cost += .16f*std::max(0,3-(last-t.contact));
            if (!aerial(t.move)) continue;
            if (a.jump)
            {
                t.cost += .18f;
                if (a.after*a.drift < 0) t.cost += .21f;
                if (t.at-a.jump <= 2) t.cost += .40f;
            }
            const int x = t.move == Fair ? t.face : t.move == Bair ? -t.face : 0;
            if (t.post*x < 0) t.cost += .45f;
            if (a.fast && t.move == Uair) t.cost += .14f;
        }

    // Retain several kinds of approach and timing per move. A hundred
    // near-identical intersections on the same arc should occupy one
    // slot before crowding out a different jump or attack entirely.
    std::stable_sort(pool.begin(),pool.end(),[](const auto& a,const auto& b){ return a.cost < b.cost; });
    // A second jump can keep both hits above a platform, leaving a
    // shorter follow-up. Use the practical pass's highest-rated jump
    // into the first hit and keep steering toward the second one.
    if (practical && followHit && !s.p.air && s.body.jumps >= 2)
    {
        const auto& first = windows[profile(s.p.character,followHit->move).offset];
        for (const auto& t : pool)
        {
            if (t.move != followHit->move || !t.arc.jump || t.face != followHit->face ||
                t.post*followHit->post >= 0 || t.contact-t.at+1 > first.last) continue;
            auto higher = make(t);
            higher.drift = followHit->post;
            higher.kind = Plan::Link;
            append(std::move(higher));
            break;
        }
    }
    std::array<int,Other+1> moves{};
    int groups[Other+1][11]{};
    int nearby[DSmash+1][horizon+2]{};
    std::set<std::tuple<int,int,int,int,int,int,int>> seen;
    std::vector<Trial> diverse;
    for (auto t : pool)
    {
        const int m = t.move;
        if (moves[m] >= std::max(20,count*2)) continue;
        if (m >= UpB && required == Any && m != finish && !opening && !chase &&
            s.p.character < 12 && moves[m] >= 3) continue;
        const auto& a = t.arc;
        if (!seen.emplace(m,t.family,t.contact/4,t.face,t.post,a.launch,a.run/5).second) continue;
        t.cost += .38f*moves[m]++ + .48f*groups[m][t.family]++;
        if (practical && !chase && !opening && m <= DSmash)
        {
            // A dash and a dash release can reach almost exactly the
            // same spot on the same frame. Give a different timing a
            // chance before the trial budget fills up with both.
            t.cost += .95f*nearby[m][t.at];
            for (int f = std::max(1,t.at-2); f <= std::min(last,t.at+2); ++f)
                ++nearby[m][f];
        }
        diverse.push_back(t);
    }
    std::stable_sort(diverse.begin(),diverse.end(),[](const auto& a,const auto& b){ return a.cost < b.cost; });
    int i = 0;
    for (const auto& t : diverse)
    {
        if (int(out.size()) >= count) break;
        append(make(t));
        if (i < 4 && !opening && !chase && aerial(t.move) && t.post != dir*80 &&
            (goals[0].off || goals[last].off || (s.d.hits <= 1 && s.d.stun > 28 && s.d.air)))
        {
            auto plan = make(t);
            plan.drift = dir*80;
            append(std::move(plan));
        }
        if (++i == 6 && opening && !s.p.air && required == Any)
        {
            for (Move m : {USmash,DTilt,FThrow})
                append({m,{press(m,s.p.facing)},0,false});
        }
        if (i == 10 && opening && !s.p.air && required == Any)
        {
            for (auto& p : falling) append(std::move(p));
            for (int walk : {5,11})
                append(make({USmash,{Ground,walk,dir*50},walk+1,dir,0,0,0,0}));
        }
        if (i%5 == 0 && i <= 30)
        {
            auto it = diverse.begin()+(i/5)-1;
            if (aerial(it->move))
            {
                Plan plan = make(*it);
                plan.drift = plan.drift ? -plan.drift : dir*80;
                append(std::move(plan));
            }
        }
    }
    // Specials don't share the normal attack animations. Supply air
    // presses explicitly, and keep fallbacks for modded characters whose
    // reach isn't represented by a US profile.
    if (s.p.air || (required >= UpB && required <= DownB))
    {
        for (int delay : {0,2,5,9,14,22,32})
        {
            if (delay >= last) break;
            for (Move move : {UpB,DownB,NeutralB})
            {
                if (!matches(required,move)) continue;
                const bool fallback = required == Any && finish != move;
                if (fallback && !opening && !chase && s.p.character < 12)
                {
                    if (delay || int(out.size()) == count) continue;
                    const int wait = specialDelay(move);
                    if (wait >= 0) append(make({move,{Air},wait+1,s.p.facing,dir*80,0,0,0}));
                    continue;
                }
                if (fallback && (delay+specialStart(s.p.character,move) > last ||
                    (s.p.character == 7 && move == UpB && delay))) continue;
                for (int x : {dir*80,0,-dir*80})
                {
                    // Openers, chases and unmodelled fighters still get
                    // all three directions at the first opportunity.
                    if (fallback && delay && x) continue;
                    append(make({move,{s.p.air ? Air : Ground,0,0,0,x},delay+1,
                                 s.p.facing,x,0,0,0}));
                }
            }
        }
    }
    if (out.empty() && aerial(required) && !s.p.air && physics.knee+1 < last)
        append(make({required,{Short},physics.knee+2,s.p.facing,0,0,0,0}));
    return out;
}
}
bool fastFallHelps(const Position& s, const Arena& arena, int drift)
{
    if (!s.p.air || s.p.vy >= 0 || s.p.vy < -s.body.fall || s.body.fast <= s.body.fall)
        return false;
    if (arena.floors.empty()) return true; // let the game resolve unknown surfaces
    const auto quick = descent(s,arena,drift,true,horizon);
    if (quick.at == never) return false;
    const auto normal = descent(s,arena,drift,false,quick.at+7);
    return quick.ready < normal.ready;
}

uint32_t landingInput(const Position& s, const Arena& arena, uint32_t pad)
{
    if (!s.p.air || !s.body.landingLag || s.p.vy >= 0 || s.p.hitlag > 1 || (pad & Z))
        return pad;
    // Hitlag can consume an earlier tap. Check the game's current
    // ten-frame window again as movement resumes, including fast falls.
    constexpr int lead = 4;
    if (s.body.sinceZ <= 10-lead) return pad;
    const auto landing = descent(s,arena,int8_t(pad >> 8),int8_t(pad) < -53,lead);
    if (landing.at <= lead && s.body.sinceZ > 10u-landing.at) return pad | Z;
    if (arena.floors.empty() && s.body.sinceZ >= 10) return pad | Z;
    return pad;
}

std::vector<Plan> propose(const Position& s, const std::vector<practice::Fighter>& target,
                          Move required, Move finish, int count, bool opening,
                          const Arena& arena, int* projected, int limit, bool practical)
{
    if (target.size() < 2 || count < 1) return {};
    Planner planner(s,target,required,finish,opening,arena,limit,practical);
    planner.grounded();
    planner.aerials();
    auto plans = planner.select(count);
    if (projected) *projected += planner.projected;
    return plans;
}
}
