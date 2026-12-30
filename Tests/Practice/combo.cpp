#include "RMG/Utilities/KailleraExport/ComboDifficulty.hpp"
#include "RMG-Core/Practice/ComboMeter.hpp"
#include <cassert>

static void difficultyTests()
{
    using namespace KailleraExport::Combo;
    using E = Execution;
    constexpr auto right = stick(80,0), left = stick(-80,0);
    constexpr auto down = stick(0,-80), up = stick(0,72);
    auto rate = [](std::initializer_list<uint32_t> inputs) {
        Line line;
        for (auto input : inputs) line.inputs.push_back({input,line.inputs.size()%2 ? up : down});
        return controls(line);
    };
    // Different fingers, holds, and the target's frantic DI cost nothing.
    assert(rate({A,R,0,Z}).level() == Difficulty::Easy);
    assert(rate({A,0,R,0,0}).level() == Difficulty::Easy);
    assert(rate({A,A,A,A,A,A}).level() == Difficulty::Easy);
    assert(rate({A,0,A}).times(E::RapidTap) == 1);
    assert(rate({down,down|A,down}).level() == Difficulty::Easy);
    assert(rate({down,up|A}).level() == Difficulty::TAS);
    assert(rate({down,0,up|A}).level() == Difficulty::Hard);
    assert(rate({down,0,0,up|A}).level() == Difficulty::Medium);
    assert(rate({down,0,0,0,up|A}).level() == Difficulty::Easy);
    for (auto sign : {-1,1})
    {
        const auto drift = stick(80*sign,0), bair = A|stick(-72*sign,0);
        const auto snap = rate({drift,bair,drift});
        assert(snap.level() == Difficulty::TAS && snap.times(E::Reversal) == 2);
        assert(snap.evidence[E::Reversal].frame == 2);
        assert(rate({drift,down|A,drift}).level() == Difficulty::TAS);
        assert(rate({drift,A,drift}).level() == Difficulty::Medium);
        assert(rate({drift,0,0,bair,0,0,drift}).level() == Difficulty::Hard);
        assert(rate({drift,0,0,bair,0,0,0,0,0,0,0,drift}).level() < Difficulty::Hard);
    }
    std::vector<uint32_t> plan{right,right|Z,left|A};
    prepareStick(plan);
    assert((plan == std::vector<uint32_t>{0,Z,left|A}));
    std::vector<Pads> track{{right,0},{left|A,0}};
    assert(steer(track,2,right|Z) == Z);
    track.push_back({});
    assert(!steer(track,3,right));
    track.push_back({});
    assert(steer(track,4,right) == right);

    practice::ComboMeter meter;
    meter.update(1);
    assert(!meter.hits);
    meter.update(2);
    assert(meter.hits == 2 && meter.remaining == 38);
    meter.update(5);
    for (int i = 0; i < 50; ++i) meter.update(0);
    assert(meter.hits == 5);
    meter.update(0);
    assert(!meter.hits);
    meter.update(1000);
    assert(meter.hits == 999 && meter.remaining == 180);

    // Drift left into an instant jump cancel, then reverse for a back
    // air and resume drift. Give the stick time around both commands
    // without changing the attacks or the saved demonstration.
    Line original;
    original.inputs.resize(40,{right,0});
    for (int i = 0; i < 15; ++i) original.inputs[i].player = left;
    original.inputs[15].player = C|right;
    original.inputs[16].player = A|up;
    original.inputs[29].player = A|left;
    assert(controls(original).level() == Difficulty::TAS);
    const auto relaxed = practiceInputs(original,4,3);
    assert(relaxed.size() == original.inputs.size());
    assert(relaxed[12] == (C|right) && !(relaxed[15] & C));
    assert(relaxed[16] == (A|up) && relaxed[29] == (A|left));
    assert(relaxed[30] == left && relaxed[35] == right);
    assert(original.inputs[15].player == (C|right) && original.inputs[30].player == right);
    Line alternative;
    for (auto pad : relaxed) alternative.inputs.push_back({pad,0});
    const auto costs = controls(alternative);
    assert(!costs.times(E::Reversal) && !costs.times(E::Whip) && !costs.times(E::Switchback));

    // Drift, countersteer briefly to brake, then double jump into an
    // aerial. The suggested release must preserve the actual attack,
    // including a directional input, with variants retaining the jump.
    for (int direction : {-1,1})
    {
        Line air;
        const auto drift = stick(direction*80,0);
        const auto brake = stick(-direction*80,0);
        air.inputs.resize(30,{drift,0});
        for (int i = 10; i < 14; ++i) air.inputs[i].player = brake;
        air.inputs[14].player = C;
        air.inputs[15].player = 0;
        air.inputs[16].player = A|up;
        air.hits = {{Bair,0,0,true},{Uair,21,13,true}};
        const auto choices = aerialAlternatives(air);
        assert(choices.size() >= 3);
        assert(choices.front()[16] == (A|up));
        for (int i = 10; i < 16; ++i) assert(!choices.front()[i]);
        assert(std::any_of(choices.begin(),choices.end(),[](const auto& pads){ return pads[14] == C; }));
        assert(air.inputs[14].player == C && air.inputs[10].player == brake);
        air.hits[1].move = USmash;
        assert(aerialAlternatives(air).empty()); // no changes to ground attacks
    }

    // Actual jump expenditure into an aerial, not the presence of a
    // jump button, distinguishes Yoshi's cancel from a normal aerial.
    auto jumpToAir = [](int character,int interval,bool fall = false) {
        Motion motion;
        Position start{};
        start.p.character = character;
        start.p.action = 0x16;
        start.p.air = true;
        start.body.jumps = 1;
        auto jump = start;
        jump.p.action = 0x19;
        jump.body.jumps = 0;
        motion.observe(start,jump,3);
        if (fall)
        {
            auto next = jump;
            next.p.action = 0x1a;
            motion.observe(jump,next,4);
            jump = next;
        }
        auto attack = jump;
        attack.p.action = 0xd4;
        motion.observe(jump,attack,3+interval);
        motion.observe(attack,attack,4+interval);
        return motion.execution;
    };
    auto djc = jumpToAir(6,1);
    assert(djc.level() == Difficulty::Hard && djc.times(E::QuickCancel) == 1);
    djc.note(E::QuickCancel,50);
    assert(djc.level() == Difficulty::TAS);
    assert(jumpToAir(11,2).level() == Difficulty::Hard);
    assert(jumpToAir(6,5).level() == Difficulty::Medium);
    assert(jumpToAir(6,40,true).level() == Difficulty::Easy);
    assert(jumpToAir(7,1).level() == Difficulty::Easy);
    Motion approach;
    Position walking{},landing{},attack{};
    walking.p.action = 0x0c;
    walking.body.x = -35;
    landing.p.action = 0x1f;
    landing.body.animation = 3;
    attack.p.action = 0xcf;
    approach.observe(walking,attack,10);
    assert(approach.execution.level() == Difficulty::Easy);
    approach.observe(landing,attack,30);
    assert(approach.execution.level() == Difficulty::Medium);
    assert(approach.execution.times(E::Walk) == 1 && approach.execution.times(E::Landing) == 1);
    landing.body.animation = 6;
    approach.observe(landing,attack,50);
    assert(approach.execution.times(E::Landing) == 1);
    E aim;
    aim.note(E::Precision,80);
    assert(aim.level() == Difficulty::Hard);
    aim.note(E::TightLink,132);
    assert(aim.level() == Difficulty::TAS);
    E timing;
    timing.note(E::Narrow,23);
    assert(timing.level() == Difficulty::Medium);
    timing.note(E::TightLink,40);
    assert(timing.level() == Difficulty::Hard);
    timing.note(E::TightLink,120);
    assert(timing.level() == Difficulty::TAS && timing.evidence[E::TightLink].frame == 40);
    E answer;
    reaction(answer,18,30);
    assert(answer.level() == Difficulty::Easy);
    reaction(answer,12,30);
    assert(answer.level() == Difficulty::Hard);
    reaction(answer,9,30);
    assert(answer.level() == Difficulty::TAS && answer.evidence[E::Read].frame == 40);
    Line roll, other, inPlace, miss;
    inPlace.inputs.resize(31);
    roll.inputs.resize(45);
    other.inputs.resize(43);
    miss.inputs.resize(40);
    roll.inputs[29].opponent = left | Z;
    other.inputs[29].opponent = right | Z;
    std::array<const Line*,4> branches{&inPlace,&roll,&other,&miss};
    assert(!decisionFrame(branches)); // attacker can cover all four without a read
    roll.inputs[41].player = right;
    assert(decisionFrame(branches) == 42); // shortest response has already ended
    miss.inputs[30].player = A;
    assert(decisionFrame(branches) == 31);
}

void comboTests()
{
    difficultyTests();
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
    p.character = 6; // Yoshi
    p.action = 0xc7;
    assert(startup(p.character,UTilt) == 7);
    s.body.ticks = 33; // Includes hitlag. The animation clock does not.
    s.body.animation = 24;
    assert(!canStart(s));
    s.body.animation = 25;
    assert(canStart(s));
    p.action = 0x1f;
    s.body.animation = 3;
    assert(canStart(s));
    p.action = 0x20;
    assert(!canStart(s));
    s.body.animation = 3.5f;
    assert(canStart(s));
    p.action = 0x0a;

    Arena stage;
    assert(stageDistance(stage,200,100) == 0);
    stage.floors = {{0,2000,0,0},{-2000,0,0,0},{500,1100,500,0}};
    assert(stageDistance(stage,0,0) == -2000);
    assert(stageDistance(stage,600,1200) == -1400);
    assert(stageDistance(stage,2000,100) == 0);
    assert(stageDistance(stage,-2300,1000) == 300);
    assert(stageDistance(stage,2300,-400) == 500);
    auto island = stage;
    island.floors = {{-400,-100,0,1},{100,400,300,-1}};
    assert(stageDistance(island,0,500) == 100);
    assert(stageDistance(island,500,0) == 100);
    stage.right = 4000;
    d.x = 2500;
    d.stun = 35;
    info.launchX = 90;
    assert(possibleKO(s,stage));
    const auto original = d;
    d.air = true;
    d.action = 0x33;
    assert(projectedDistance(s,stage) > 500);
    d = original;
    info.launchX = -90;
    assert(!possibleKO(s,stage));
    info.launchX = 0;
    d.stun = 0;
    d.hitlag = 0;
    d.action = 0x0a;
    d.x = 300;
    d.air = false;
    std::vector<practice::Fighter> path(48,d);
    int projected = 0;
    auto one = propose(s,path,UTilt,Any,1,true,stage,&projected);
    assert(one.size() == 1 && one.front().pads == std::vector<uint32_t>{A | stick(0,35)});
    assert(projected > 1);
    // The unit is a possible attack timing. Screening more timings
    // should not depend on how many get sent to the emulator.
    int wider = 0;
    auto several = propose(s,path,UTilt,Any,12,true,stage,&wider);
    assert(several.size() > 1 && wider == projected);
    assert(one.front().pads == several.front().pads);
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

    Line damage;
    damage.hits.push_back({Fair,140,120,true});
    auto edge = damage;
    edge.hits.front().damage = 5;
    edge.distance = 200;
    auto drift = edge;
    drift.hits.front().damage = 120;
    assert(drift.score() == edge.score());
    drift.distance = 5000;
    drift.attackerAtRisk = true;
    assert(drift.score() < edge.score());
    auto far = edge;
    far.distance = 1600;
    far.recovery = Recovery::Recovered;
    auto stranded = edge;
    stranded.recovery = Recovery::Failed;
    assert(stranded.score() > far.score() && far.score() > edge.score() && edge.score() > damage.score());
    auto risky = damage;
    risky.ko = true;
    risky.koFrame = 180;
    auto safe = risky;
    safe.koFrame = 220;
    safe.returned = true;
    safe.hits.front().damage = 56;
    auto fast = safe;
    fast.koFrame = 190;
    assert(fast.score() > safe.score() && safe.score() > risky.score() && risky.score() > stranded.score());
    assert(fast.placement() == safe.placement());
    fast.hits.front().damage = 5;
    assert(fast.score() == Line::koScore(true,190));
    assert(Line::koScore(true,maxLength) > Line::koScore(false,1));
    stranded.distance = 65535;
    assert(Line::koScore(false,maxLength) > stranded.score());
    far.distance = 65535;
    stranded.distance = 1;
    assert(stranded.score() > far.score());
}
