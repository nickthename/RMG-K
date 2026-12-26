#include "ComboPlanner.hpp"
#include <cmath>
#include <set>
#include <tuple>

namespace KailleraExport::Combo
{
// Launch Lab's first active frames, in fighter ID order. These are search
// hints only. Different versions, late hits and Remix characters are always
// resolved by the running game.
int startup(int character, Move m)
{
    static constexpr int timing[][13] = {
        {2,8,8,5,5,16,7,8,3,11,10,2,10},  // Mario
        {3,5,6,6,6,12,6,6,4,6,4,6,4},
        {5,3,12,4,11,27,16,12,4,8,8,3,6},
        {4,7,7,8,8,12,17,8,4,5,5,6,4},
        {2,3,8,5,3,16,7,8,3,11,10,2,10},
        {6,9,15,8,12,16,11,9,4,15,6,5,5},
        {3,9,8,7,8,18,9,6,5,11,10,9,4},
        {5,7,9,8,8,16,4,8,4,7,7,5,7},
        {3,5,4,4,4,10,14,7,3,8,6,10,4},
        {2,5,5,5,6,21,10,10,3,7,10,3,8},
        {5,5,7,7,11,12,8,7,6,8,8,8,4},
        {2,8,7,5,4,18,13,13,5,10,10,8,4},
        {3,6,7,5,5,13,7,7,4,7,7,5,5}
    };
    if (m >= Jab && m <= Dair) return timing[character >= 0 && character < 12 ? character : 12][m-Jab];
    if (isThrow(m)) return character == 5 ? 14 : 6;
    if (m == NeutralB) return 16;
    if (m == DownB) return 3;
    if (m == UpB && character == 7) return 13;
    return 4;
}

bool canStart(const Position& s)
{
    const auto& p = s.p;
    if (p.hitlag || p.stun) return false;
    const int a = p.action;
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
    case FSmash: case Fair: return A | stick(80*face,0);
    case Bair: return A | stick(-80*face,0);
    case USmash: case Uair: return A | stick(0,80);
    case DSmash: case Dair: return A | stick(0,-80);
    case FThrow: case BThrow: return R;
    case UpB: return B | stick(0,80);
    case DownB: return B | stick(0,-80);
    case NeutralB: return B;
    default: return A;
    }
}

struct Trial
{
    Move move;
    int pre, x, jump, launch, at, drift, face;
    bool fast;
    float score;
};

enum { None, Short, Full, Stick, Double, Drop };
}

std::vector<Plan> propose(const Position& s, const std::vector<practice::Fighter>& target,
                          Move required, Move finish, int count, bool opening)
{
    std::vector<Trial> trials;
    const int last = int(target.size())-1;
    if (last < 1) return {};
    const auto& p = s.p;
    const auto& body = s.body;
    const int dir = (s.d.x == p.x) ? p.facing : (s.d.x > p.x ? 1 : -1);
    const int knee = std::clamp(int(body.squat),2,10);
    const bool running = p.action == 0x0f || p.action == 0x10;
    const bool chase = tech(s.d.action) || miss(s.d.action);
    const int face = p.facing;
    const float dash = std::clamp(body.dashSpeed,20.f,110.f);
    const float run = std::clamp(body.runSpeed,20.f,100.f);
    const float speed = std::clamp(body.drift,15.f,75.f);
    const float gravity = std::clamp(body.gravity,0.7f,6.f);
    const float fall = std::clamp(body.fall,20.f,110.f);
    auto groundX = [&](int pre, int x) {
        if (std::abs(x) < 56) return p.x + pre*x*.44f;
        return p.x + (x/80.f)*(std::min(pre,6)*dash + std::max(0,pre-6)*run);
    };

    // Forecast the defender once with this route's DI. Rank presses by
    // proximity on their active frames. Large persistent hitboxes can
    // intersect later on the way down, particularly short-hop drills.
    auto add = [&](Move m, int pre, int x, int jump, int launch, int at, int drift,
                   int look, bool fast, float bias) {
        if (!matches(required,m) || at >= last) return;
        const int start = startup(p.character,m);
        const int contact = std::min(last,at+start);
        if (at+start > last+3 && required == Any && p.character < 12) return;
        const int lift = jump == Short || jump == Full || jump == Stick ? pre+knee : pre;
        const bool air = p.air || jump != None;
        float px = groundX(pre,x), py = p.y, vx = body.vx, vy = p.vy;
        if (jump == Short || jump == Full || jump == Stick)
        {
            const int force = jump == Short ? (launch ? 36 : 45) :
                              jump == Stick ? 80 : (launch ? 63 : 77);
            vx = body.jumpX*launch;
            vy = body.jumpMul*force + body.jumpBase;
        }
        else if (jump == Double)
        {
            vx = body.doubleX*launch;
            vy = body.doubleY*(body.jumpMul*80 + body.jumpBase);
        }
        else if (jump == Drop) vy = -10;
        if (air)
        {
            for (int t = lift; t < contact; ++t)
            {
                if (t > lift || jump == None)
                    vx += std::clamp(drift/80.f * speed-vx,-2.5f,2.5f);
                vy = fast && vy < 0 ? -body.fast : std::max(-fall,vy-gravity);
                px += vx;
                py += vy;
            }
        }
        else if (m == Dash) px += look*start*24;
        else if (m == UTilt && (p.character == 0 || p.character == 4)) px += look*110;
        float reach = 210, height = 0;
        switch (m)
        {
        case Bair: reach = -260; break;
        case Uair: case USmash: case UTilt: height = 245; reach = 45; break;
        case Dair: height = -300; reach = 70; break;
        case Nair: reach = 90; break;
        case DTilt: case DSmash: height = -120; break;
        case Fair: case FTilt: case FSmash: reach = 330; break;
        case UpB: height = 150; break;
        case NeutralB: reach = 500; break;
        default: break;
        }
        const auto& d = target[contact];
        float dx = std::abs(d.x-px-look*reach);
        float dy = std::abs(d.y-py-height);
        float score = (dx + dy*1.25f)/290.f + bias + at*.031f + start*.012f;
        if (m == UTilt || m == Uair || m == Dair || m == FThrow) score -= .32f;
        if (m >= UpB) score += .62f;
        if (finish != Any && matches(finish,m)) score -= .95f;
        if (d.air && isThrow(m)) score += 4;
        if (chase && tech(d.action)) score += .19f*std::max(0,20-int(s.victim.ticks)-contact);
        if (contact < at+start) score += .4f;
        if (opening && !at && std::abs(s.d.x-p.x) < 600) score -= .65f;
        if (opening && !p.air && air && fast && at >= knee+12) score -= .42f;
        trials.push_back({m,pre,x,jump,launch,at,drift,look,fast,score});
    };

    const int horizon = std::min(last,55);
    if (!p.air)
    {
        for (int t = 0; t < horizon; ++t)
        {
            if (t > 8 && t%2 && !chase) continue;
            const int to = target[t].x >= p.x ? 1 : -1;
            for (int m = Jab; m <= DownB; ++m)
            {
                if (m >= Nair && m <= Dair) continue;
                const auto move = Move(m);
                if (!matches(required,move)) continue;
                if (m != Dash || running)
                {
                    if (t <= 3 || chase || (t%4 == 0 && !opening))
                        add(move,0,0,None,0,t,0,face,false,0);
                    if (m == FSmash && face != to)
                        add(move,0,0,None,0,t,0,to,false,0);
                    if (t && m != Dash)
                        add(move,t,to*44,None,0,t,0,to,false,.09f);
                }
                if (t && (m == Dash || isThrow(move) || m == UpB || m == USmash))
                    add(move,t,to*80,None,0,t,0,to,false,.04f);
                if (t >= 3 && m != Dash && m != Jab)
                    add(move,t-2,to*80,None,0,t,0,to,false,.21f);
            }
        }
    }

    for (int m = Nair; m <= DownB; ++m)
    {
        const auto move = Move(m);
        if (!matches(required,move) || isThrow(move)) continue;
        auto flight = [&](int pre, int x, int jump, int launch, int at, int drift, bool fast, float bias) {
            const int look = pre && x ? (x > 0 ? 1 : -1) : face;
            add(move,pre,x,jump,launch,at,drift,look,fast,bias);
        };
        if (p.air)
        {
            for (int t = 0; t < horizon; ++t)
            {
                if (t > 9 && t%2) continue;
                for (int x : {dir*80,0,-dir*80})
                {
                    flight(0,0,None,0,t,x,false,0);
                    if (p.vy <= 8) flight(0,0,None,0,t,x,true,.02f);
                    if (t && body.jumps > 0)
                    {
                        flight(0,0,Double,x,t,x,false,.15f);
                        if (t > 1 && t < 12)
                            flight(t-1,0,Double,x,t,x,true,.26f);
                    }
                }
            }
        }
        else
        {
            for (int pre : {0,3,6,10,15,21,28})
            {
                if (pre+knee+1 >= horizon) break;
                for (int jump : {Short,Full,Stick})
                {
                    for (int x : {0,dir*80,-dir*80})
                    {
                        if ((jump == Stick && x) || (pre && x == -dir*80)) continue;
                        for (int delay : {1,2,4,7,10,13,16,19,22,25,29,33,38})
                        {
                            const int t = pre+knee+delay;
                            if (t >= horizon) break;
                            const float bias = (pre ? .12f : 0) + (jump == Stick ? .14f : 0);
                            flight(pre,pre ? dir*80 : 0,jump,x,t,x,true,bias);
                            if (x != dir*80) flight(pre,pre ? dir*80 : 0,jump,x,t,dir*80,true,bias+.08f);
                            if (delay > 8) flight(pre,pre ? dir*80 : 0,jump,x,t,0,false,bias+.11f);
                        }
                    }
                }
            }
            if (s.d.y < p.y-100)
                for (int t : {2,5,9,14,19})
                    flight(0,0,Drop,0,t,dir*80,false,0);
        }
    }

    std::stable_sort(trials.begin(),trials.end(),[](const Trial& a, const Trial& b){ return a.score < b.score; });
    std::vector<Plan> out;
    // At close range a walk can push the opponent or cross a slope.
    // A distance-only estimate treats that as overshooting. Include
    // different walk lengths and late, falling aerials in an open search.
    if (opening && required == Any && !p.air && !running && count >= 90)
    {
        for (int hold : {8,18,26,32})
        {
            for (auto m : {USmash,DTilt,UTilt,FThrow})
            {
                if (hold+startup(p.character,m) > last) continue;
                Plan plan{m,std::vector<uint32_t>(hold,stick(44*dir,0)),0,false};
                plan.pads.push_back(press(m,dir));
                out.push_back(std::move(plan));
            }
            for (auto m : {Dair,Nair,Fair,Uair})
            {
                if (knee+hold+startup(p.character,m) > last) continue;
                Plan plan{m,std::vector<uint32_t>(knee+hold),0,true};
                plan.pads.front() = C;
                plan.pads.push_back(press(m,face));
                out.push_back(std::move(plan));
            }
        }
    }
    std::set<std::tuple<int,int,int,int,int,bool>> buckets;
    std::array<int,Other+1> groups{};
    // First include different moves. Subsequent passes try a variety of
    // takeoffs, approaches, drifts and one-frame timing variations.
    for (int quota : {1,3,8,24,count})
    {
        for (const auto& t : trials)
        {
            if (int(out.size()) >= count) return out;
            if (groups[t.move] >= quota) continue;
            const int slot = t.jump == None ? (t.pre ? t.x : 0) : t.jump*200 + t.launch;
            if (!buckets.emplace(t.move,slot,t.at,t.drift,t.face,t.fast).second) continue;
            Plan plan{t.move,{},t.drift,t.fast};
            auto& inputs = plan.pads;
            inputs.resize(t.at);
            for (int i = 0; i < t.pre; ++i)
                inputs[i] = t.jump == Double ? stick(t.drift,0) : stick(t.x,0);
            if (t.jump != None)
            {
                const int end = t.pre+(t.jump == Double || t.jump == Drop ? 0 : knee);
                for (int i = t.pre; i < t.at; ++i)
                {
                    if (i > end) inputs[i] = stick(t.drift,0);
                    else if (t.jump == Drop) inputs[i] = stick(0,-80);
                    else if (t.jump == Stick) inputs[i] = stick(0,80);
                    else
                    {
                        const int axis = i == t.pre && t.launch*face < 0 && t.jump != Double ? 0 : t.launch;
                        inputs[i] = stick(axis,0) | (i == t.pre || t.jump == Full ? C : 0);
                    }
                }
            }
            inputs.push_back(press(t.move,t.face));
            ++groups[t.move];
            out.push_back(std::move(plan));
        }
    }
    return out;
}
}
