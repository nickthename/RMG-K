#include "RMG/Utilities/KailleraExport/ComboPlanner.hpp"
#include <cassert>

void comboTests()
{
    using namespace KailleraExport::Combo;
    using practice::Direction;
    using practice::Tech;

    Options opt;
    assert(opt.limit == 3 && opt.reaction == 18 && opt.first == Continue);
    static_assert(attack(13) == Dair && attack(35) == FThrow && attack(36) == BThrow);
    static_assert(matches(Grab,FThrow) && matches(Grab,BThrow) && !matches(Grab,FTilt));
    static_assert(action(0xcf) == USmash && action(0xd2) == Fair);

    Position s{};
    auto& p = s.p;
    auto& d = s.d;
    p.facing = 1;
    p.action = 0x0a;
    d.x = 200;
    d.action = 0x36;
    d.air = true;
    d.stun = 1;
    assert(!locked(d));
    d.stun = 2;
    assert(locked(d));
    d.hitlag = 7;

    TargetInput target;
    auto& info = s.victim;
    opt.direction = int(Direction::Away);
    opt.after = 1;
    opt.taps = 2;
    opt.strength = 60;
    info.damageId = 13;
    info.instance = 23;
    for (int i = 1; i <= 3; ++i)
    {
        assert(target.hit(opt,p,d,info));
        assert(target.moves == 1 && target.uses[0].count == i);
        assert(target.input(opt,d,Tech::Right) == 0); // all the same drill
    }
    ++info.instance;
    assert(target.hit(opt,p,d,info) && target.moves == 2);
    assert(target.input(opt,d,Tech::Recorded) == stick(60,0));
    assert(target.input(opt,d,Tech::Recorded) == 0);
    assert(target.input(opt,d,Tech::Recorded) == stick(60,0));
    assert(target.input(opt,d,Tech::Recorded) == 0);
    assert(target.input(opt,d,Tech::Recorded) == 0);
    d.x = -100;
    info.x = -55;
    assert(target.hit(opt,p,d,info) && target.moves == 2);
    assert(target.input(opt,d,Tech::Recorded) == 0); // release a held direction
    assert(target.input(opt,d,Tech::Recorded) == stick(-60,0)); // crossed sides
    info.x = 0;
    info.damageId = 35;
    ++info.instance;
    assert(target.hit(opt,p,d,info) && target.moves == 3);
    assert(target.input(opt,d,Tech::Recorded) == 0); // no throw DI
    info.damageId = 12;
    ++info.instance;
    opt.direction = int(Direction::Up);
    opt.taps = 0;
    assert(target.hit(opt,p,d,info));
    for (int i = 0; i < 6; ++i)
    {
        assert(target.input(opt,d,Tech::Left) == stick(0,60));
        assert(target.input(opt,d,Tech::Left) == 0);
    }
    d.hitlag = 1;
    assert(target.input(opt,d,Tech::Miss) == 0);
    assert(target.input(opt,d,Tech::Left) == (Z | stick(-80,0)));
    for (int i : {0x49,0x4a,0x51,0x43,0x44})
    {
        d.action = i;
        d.facing = 1;
        assert(locked(d));
        assert(landed(d) == (i == 0x49 ? Tech::Right : i == 0x4a ? Tech::Left :
                             i == 0x51 ? Tech::InPlace : Tech::Miss));
        d.facing = -1;
        if (i == 0x49) assert(landed(d) == Tech::Left);
        assert(target.input(opt,d,Tech::Left) == 0);
    }
    d.action = 0x36;
    assert(!locked(practice::Fighter{}));
    assert(target.input(opt,d,Tech::Left) == 0); // one chase per route
    for (int i = target.moves; i < maxMoves; ++i)
    {
        ++info.instance;
        assert(target.hit(opt,p,d,info));
    }
    ++info.instance;
    assert(!target.hit(opt,p,d,info) && target.moves == maxMoves);

    assert(canStart(s));
    p.hitlag = 1;
    assert(!canStart(s));
    p.hitlag = 0;
    d.x = 300;
    d.air = false;
    std::vector<practice::Fighter> path(48,d);
    for (const auto move : {UTilt,Fair,Dair,Grab,NeutralB})
    {
        const auto plans = propose(s,path,move,Any,12,true);
        assert(!plans.empty() && plans.size() <= 12);
        for (const auto& plan : plans)
        {
            assert(matches(move,plan.move));
            assert(!plan.pads.empty() && plan.pads.size() < path.size());
        }
    }
    assert(propose(s,{d},Any,Any,12,false).empty());
}
