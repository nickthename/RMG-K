#include "RMG/Utilities/KailleraExport/ComboDifficulty.hpp"
#include "RMG/Utilities/KailleraExport/ComboRoutes.hpp"
#include "RMG/Utilities/KailleraExport/KrecParser.hpp"
#include "RMG-Core/Practice/ComboMeter.hpp"
#include <cassert>
#include <set>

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
    {
        // A prefix can prove a floor on execution demands only while
        // its last turn has an immutable following sample. Steering
        // home after a hit can still change the rest of the recording.
        Line turns;
        turns.inputs = {{left,0},{left,0},{right,0},{right,0},{left|A,0}};
        assert(controls(turns,{},0).level() == Difficulty::Easy);
        assert(controls(turns,{},3).level() == Difficulty::Hard);
        assert(controls(turns,{},4).level() == Difficulty::Hard);
        assert(controls(turns).level() == Difficulty::TAS);
        turns.inputs[3].player = 0;
        assert(controls(turns,{},3).level() == Difficulty::TAS);
    }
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
        assert(rate({drift,A,drift}).level() == Difficulty::Hard);
        assert(rate({drift,0,0,A,0,0,0,0,0,0,drift}).level() == Difficulty::Easy);
        assert(rate({drift,0,0,bair,0,0,drift}).level() == Difficulty::Hard);
        assert(rate({drift,0,0,bair,0,0,0,0,0,0,0,drift}).level() < Difficulty::Hard);
        assert(rate({drift,0,0,bair,0,drift}).effort() >= rate({drift,0,0,bair,0,0,drift}).effort());

        // A natural turn during jump squat, then a shared aerial
        // before reacting to a roll. Preserve the attack direction,
        // jump hold and the time at which the paths can diverge.
        const std::vector<uint32_t> lead{stick(-80*sign,0),stick(-80*sign,0),C,C|drift,C|drift,bair,0,0,0,0,0,0,0};
        const auto options = coastIntoAttack(lead);
        assert(!options.empty());
        for (const auto& pads : options)
        {
            assert(pads.size() == lead.size() && !pads[1] && pads[2] == C && pads[4] == (C|drift));
            assert(pads[5] == drift && !pads[6] && !pads[7]);
            assert(std::count(pads.begin(),pads.end(),bair) == 1);
            Line attack;
            for (auto pad : pads) attack.inputs.push_back({pad,0});
            assert(controls(attack).level() < Difficulty::TAS);
        }
        assert(coastIntoAttack({drift,bair,0,0}).empty()); // no room in the shared window
        assert(coastIntoAttack({drift,A,0,0,0,0}).empty()); // Nair has no reversal
        assert(coastIntoAttack({drift,bair,C,0,0,0}).empty()); // don't erase later commands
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

    // Full crossings differ from passing through center or rounding
    // a corner. A release overshoot isn't another full deflection.
    assert(!rate({stick(83,1),stick(-30,0)|C}).times(E::Reversal));
    assert(!rate({stick(-52,61),stick(59,81)|A}).times(E::Reversal));
    assert(rate({stick(-60,0),stick(60,0)}).times(E::Reversal));
    assert(rate({stick(0,105),0,stick(0,105)}).times(E::Whip) == 0);
    assert(rate({left|A,left|A,right|A,right|A}).level() == Difficulty::Hard);
    assert(rate({left,left,right|A,right}).level() == Difficulty::TAS);
    assert(rate({left,left,right,left,left}).level() == Difficulty::TAS);
    assert(rate({left,left,stick(26,39),right,right}).level() == Difficulty::Hard);

    // The first centered candidate lets go for two frames,
    // presses A, then waits six more. Keep jumps and landing cancels.
    for (auto dir : {-1,1})
    {
        const auto drift = stick(80*dir,0);
        Line air;
        air.inputs.resize(24,{drift,left});
        air.inputs[7].player |= C;
        air.inputs[9].player = A;
        air.inputs[14].player |= Z;
        air.hits = {{Fair,0,0,true},{Nair,14,13,true}};
        const auto tries = stickAlternatives(air,0);
        assert(tries.size() == 5);
        const auto& first = tries.front();
        assert(first[6] == drift && first[7] == C && !first[8] && first[9] == A);
        assert(!first[10] && first[14] == Z && !first[15] && first[16] == drift);
        assert(air.inputs[7].player == (C|drift) && air.inputs[10].player == drift);
        assert(tries[1][7] == (C|drift) && !tries[1][8] && !tries[1][17] && tries[1][18] == drift);
        assert(tries[2][7] == (C|drift) && !tries[2][8] && tries[2][13] == drift);
        assert(tries[3][8] == drift && tries[4][11] == drift);
        // A small correction can coexist with a tight command.
        // Give the command priority and try the edits independently.
        auto two = air;
        two.inputs[3].player = 0;
        const auto separate = stickAlternatives(two,0);
        assert(!separate.empty() && !separate.front()[3] && !separate.front()[10]);
        assert(std::any_of(separate.begin(),separate.end(),[&](const auto& pads) {
            return pads[3] == drift && pads[10] == drift;
        }));
        // A later chase response cannot alter the shared controller.
        const auto later = stickAlternatives(air,8);
        assert(!later.empty() && later[0][7] == (C|drift));
        assert(stickAlternatives(air,10).empty());
        air.inputs[10].player = B|stick(-80*dir,0);
        // A required second command must survive any attempted edit.
        for (const auto& option : stickAlternatives(air,0))
            assert(option[10] == air.inputs[10].player);
        air.inputs[10].player = drift;
        air.inputs[15].player = A|up;
        const auto guarded = stickAlternatives(air,0);
        assert(!guarded.empty() && guarded.front()[15] == (A|up) && guarded.front()[16] == drift);
        for (int i = 0; i < int(first.size()); ++i) air.inputs[i].player = first[i];
        assert(stickAlternatives(air,0).empty());
        air.hits.back().move = Jab;
        air.inputs[8].player = air.inputs[10].player = drift;
        assert(!stickAlternatives(air,0).empty()); // also applies to grounded commands
    }

    // Unnecessary braking can happen on either axis without any
    // attack or jump. Buttons at either end are anchors.
    for (const auto& [hold,brake] : {std::pair{right,left}, {down,up}})
    {
        Line correction;
        correction.inputs = {{hold,0},{hold,0},{brake,0},{brake,0},{hold,0},{hold|B,0}};
        auto options = stickAlternatives(correction,0);
        assert(!options.empty() && options[0][2] == hold && options[0][3] == hold);
        for (const auto& pads : options) assert(pads[5] == (hold|B));
        correction.inputs[2].player |= A;
        for (const auto& pads : stickAlternatives(correction,0)) assert(pads[2] == (brake|A));
        for (const auto& pads : stickAlternatives(correction,3))
            for (int k=0;k<3;++k) assert(pads[k] == correction.inputs[k].player);
    }

    // Make room before a turn and compensate later. The jump press,
    // held buttons, and the timing within the next attack stay intact.
    for (const auto& [drift,attack] : {std::pair{left,up|A}, {up,right|B}})
    {
        Line line;
        line.inputs.resize(24,{drift,0});
        for (int i = 1; i < 6; ++i) line.inputs[i].player |= C;
        line.inputs[6].player = attack;
        line.inputs[15].player = C;
        line.inputs[18].player = down|A;
        line.hits = {{Uair,10,10,true},{Dair,24,20,true}};
        auto pads = extendDrift(line,4);
        assert(pads.size() == 28 && pads[3] == (C|drift) && pads[4] == C && pads[5] == C);
        assert(pads[6] == attack && pads[18] == drift && pads[19] == C && pads[22] == (down|A));
        assert(line.inputs[4].player == (drift|C) && line.inputs[15].player == C);
        assert(extendDrift(line,5).empty()); // would edit the shared response
        line.inputs[4].player |= Z;
        assert(extendDrift(line,0).empty()); // competing button edge
        line.inputs[4].player &= ~Z;
        line.inputs[14].player = 0;
        assert(extendDrift(line,0).empty()); // no longer drifting
        line.inputs[14].player = drift;
        line.inputs.resize(maxLength);
        assert(extendDrift(line,0).empty());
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
    // The only KO can stay above a safe launch, but as soon as a
    // guaranteed safe KO is visible the risk belongs at the bottom.
    Line safe, risky, edge, stranded;
    safe.ko = safe.returned = risky.ko = true;
    edge.distance = stranded.distance = 2000;
    stranded.attackerAtRisk = true;
    assert(RouteRank({safe}).allKO() && !RouteRank({safe}).defer(true));
    assert(!RouteRank({risky}).defer(false) && RouteRank({risky}).defer(true));
    assert(RouteRank({stranded}).defer(false) && RouteRank({stranded}).defer(true));
    assert(!RouteRank({edge}).defer(true) && !RouteRank({edge}).allKO());
    for (auto* line : {&safe,&risky,&edge}) line->chases.push_back({practice::Tech::Left,10});
    assert(RouteRank({safe,safe,risky,edge}).defer(false)); // partial coverage isn't a guaranteed KO
    assert(!RouteRank({safe,safe,risky,safe}).defer(false));
    assert(RouteRank({safe,safe,risky,safe}).defer(true));
    auto repeat = edge;
    repeat.chases.push_back({practice::Tech::Left,20});
    RouteRank single({safe,edge,safe,safe}), nested({safe,repeat,repeat,repeat,repeat,safe,safe});
    assert(single.worst == edge.placement() && nested.worst == single.worst);
    assert(nested.average == single.average);

    Line roll, other, inPlace, miss;
    inPlace.inputs.resize(31);
    roll.inputs.resize(45);
    other.inputs.resize(43);
    miss.inputs.resize(40);
    roll.inputs[29].opponent = left | Z;
    other.inputs[29].opponent = right | Z;
    Route branches{inPlace,roll,other,miss};
    for (size_t i = 0; i < branches.size(); ++i)
        branches[i].chases.push_back({techChoices[i],30});
    assert(coverage(branches,18) && !branches[0].chases[0].decision); // identical attacker
    branches[1].inputs[41].player = right;
    assert(coverage(branches,11) && branches[0].chases[0].decision == 42); // shortest ended
    branches[3].inputs[30].player = A;
    assert(coverage(branches,0) && branches[1].chases[0].decision == 31);
    assert(!coverage(branches,1));

    // A second landing on just one roll adds three playable paths. Its
    // reaction is local to that subtree. All siblings still have to agree
    // on the attacker's inputs through the first reaction window.
    branches[3].inputs[30].player = 0;
    Line again = branches[1];
    again.inputs.resize(100);
    branches.erase(branches.begin()+1);
    for (size_t i = 0; i < techChoices.size(); ++i)
    {
        auto leaf = again;
        leaf.chases.push_back({techChoices[i],70,true});
        if (i == 2) leaf.inputs[81].player = A;
        branches.insert(branches.begin()+1+i,leaf);
    }
    assert(coverage(branches,11));
    for (size_t i = 1; i <= 4; ++i)
        assert(branches[i].chases[0].decision == 42 && branches[i].chases[1].decision == 82);
    branches[2].inputs[75].player = B;
    assert(!coverage(branches,11)); // early read on the second tech
    branches[2].inputs[75].player = 0;
    branches[4].inputs[39].player = C;
    assert(!coverage(branches,11)); // only one descendant breaks the first prefix
    branches[4].inputs[39].player = 0;
    branches[3].chases[1].frame++;
    assert(!coverage(branches,0));
    branches[3].chases[1].frame--;
    assert(coverage(branches,11));
    branches.erase(branches.begin()+2);
    assert(!coverage(branches,0)); // never publish partial coverage
}

static void excerptTests()
{
    using namespace KailleraExport;
    KrecData data, replay;
    data.header.numPlayers = 3;
    data.header.gameName = "Example";
    data.header.playerNames[1] = "Private name";
    data.chat.push_back({0,"Private name","Private chat"});
    data.portChanges.push_back({2,1,"Private join"});
    data.saveData = std::string("\0save",5);
    data.gameOptions = "setup";
    data.romSettings = "settings";
    data.totalInputFrames = 7;
    data.delayFrames = 1;
    data.inputData.resize(7*12);
    data.inputData[13] = 128;
    data.inputData[59] = 7;
    data.inputData[60] = 42;
    const std::string json = R"({"comboDebug":{"frame":17}})";
    const auto krec = KrecExcerpt(data,5,1,json);
    assert(krec.find("Private") == std::string::npos);
    assert(ParseKrecBytes(krec,replay,nullptr));
    assert(replay.header.gameName == data.header.gameName && replay.header.playerNumber == 2);
    assert(replay.header.numPlayers == 3 && replay.delayFrames == 1 && replay.totalInputFrames == 5);
    assert(replay.saveData == data.saveData && replay.gameOptions == data.gameOptions &&
           replay.romSettings == data.romSettings && replay.chat.empty());
    assert(replay.inputData.size() == 60 &&
           std::equal(replay.inputData.begin(),replay.inputData.end(),data.inputData.begin()));
    size_t start = 0;
    std::string report;
    assert(FindKrecMetadata(krec,start,&report) && report == json);
    assert(KrecExcerpt(data,5,3,json).empty());
    data.inputData.pop_back();
    assert(KrecExcerpt(data,5,1,json).empty());
}

static void landingTests()
{
    using namespace KailleraExport::Combo;
    Position s{};
    s.p.air = true;
    s.p.action = 0xd4;
    s.body.fall = 66;
    s.body.fast = 100;
    s.body.gravity = 3.4f;
    Arena stage;
    stage.floors = {{-2000,2000,0,0}};
    // Same fighter, different vertical speed. The heavy landing must
    // save more than four frames in the air to be worth the tap.
    s.p.vy = -55.6f;
    s.p.y = 17;
    assert(!fastFallHelps(s,stage));
    s.p.y = 781;
    assert(!fastFallHelps(s,stage));
    s.p.y = 782;
    assert(fastFallHelps(s,stage));
    s.p.y = 801; // one more fast-fall tick makes it a tie
    assert(!fastFallHelps(s,stage));
    s.p.y = 1000;
    assert(fastFallHelps(s,stage));
    stage.floors.push_back({-100,100,950,0});
    assert(!fastFallHelps(s,stage)); // over the platform
    s.p.x = 150;
    assert(fastFallHelps(s,stage));
    s.p.y = 70;
    s.p.vy = -1.2f;
    assert(fastFallHelps(s,stage));
    s.p.vy = -30;
    assert(!fastFallHelps(s,stage));
    const auto drift = stick(80,0);
    assert(landingInput(s,stage,drift) == drift); // autocancel
    s.body.landingLag = true;
    assert(landingInput(s,stage,drift) == (drift | Z));
    s.body.sinceZ = 8;
    assert(landingInput(s,stage,drift) == drift); // covered through touchdown
    s.p.hitlag = 2;
    s.body.sinceZ = 11;
    assert(landingInput(s,stage,drift) == drift);
    s.p.hitlag = 1;
    assert(landingInput(s,stage,drift) == (drift | Z));
    s.p.y = 320;
    assert(landingInput(s,stage,0) == 0);
    assert(landingInput(s,stage,stick(0,-80)) == (stick(0,-80) | Z));
    s.p.x = 2100;
    assert(landingInput(s,stage,stick(0,-80)) == stick(0,-80)); // offstage
    assert(landingAttack(8,Fair) && landingAttack(8,Dair) && landingAttack(9,Fair));
    assert(landingAttack(10,Dair) && !landingAttack(7,Fair) && !landingAttack(7,Uair));
}

static void routeTests()
{
    using namespace KailleraExport::Combo;
    using D = Difficulty;
    Options options;
    assert(options.fixedPrefix() == 1);
    options.second = Fair;
    assert(options.fixedPrefix() == 2);
    options.first = Any;
    assert(options.fixedPrefix() == 0);
    RouteHistory visits;
    const std::string start{FThrow,Uair};
    const auto setup = start+char(FTilt);
    visits.record(setup+char(Uair),1);
    assert(visits.penalty({FThrow,Fair,FTilt},1) == 0);
    assert(visits.penalty(start+char(Nair),1) < visits.penalty(setup,1));
    assert(visits.penalty(setup,1,true) == 0);
    assert(visits.penalty(setup+char(UpB),1) == visits.penalty(setup+char(Dair),1));
    RouteHistory shortRoutes;
    shortRoutes.record(start,1);
    assert(shortRoutes.counts(start,1) == std::make_pair(1,1));
    for (int i = 0; i < 10; ++i) visits.record(setup,1);
    const int capped = visits.penalty(setup,1);
    assert(visits.penalty(setup,1,true) > 0);
    visits.record(setup,1);
    assert(visits.penalty(setup,1) == capped);
    auto result = [](std::initializer_list<Move> moves, Difficulty level, int distance = 0) {
        Line line;
        for (auto m : moves) line.hits.push_back({m,int(line.hits.size())*20,0,true});
        line.ko = line.returned = !distance;
        line.distance = distance;
        Route route{line};
        return RouteChoice(route,RouteRank(route),level,false);
    };
    auto dive = result({FThrow,Fair,Uair,UpB},D::Hard);
    auto kick = result({FThrow,Fair,Uair,Bair},D::Hard,2000);
    auto spike = result({FThrow,Fair,Uair,Dair},D::Hard);
    auto grab = result({FThrow,Fair,FThrow,Uair,Dair},D::Hard);
    auto other = result({FThrow,Nair,Uair,UpB},D::Hard);
    // Another kill or easier execution still has value. A common
    // Uair -> Up B finish shouldn't hide a completely different start.
    assert(kick.redundant(dive) && !spike.redundant(dive));
    assert(other.overlap(dive,1) == 0 && spike.overlap(dive,1) > grab.overlap(dive,1));
    assert(variedOrder({dive,spike,grab,other,kick},1,5) == std::vector<size_t>({0,3,2,1}));
    assert(variedOrder({dive,kick},1,1).size() == 2); // currently playing
    kick.level = D::Medium;
    assert(!kick.redundant(dive));
    assert(!result({UTilt,Fair},D::Hard,60).redundant(result({UTilt,Uair},D::Easy)));
    // A repeated link in the middle should count even when a different
    // opener masks it. Two distinct approaches to Uair -> Up B are fine.
    auto left = result({Jab,FTilt,Dair,Nair,Fair},D::Hard);
    auto right = result({FThrow,Uair,Dair,Nair,UpB},D::Hard);
    assert(left.overlap(right,0) > 0 && !left.sameSetup(right));
    assert(dive.overlap(grab,2) == 0);
    auto risky = dive;
    risky.risky = risky.deferred = true;
    assert(!result({FThrow,Fair,Uair,Bair},D::TAS,60).redundant(risky));
    assert(variedOrder({risky,kick},1,2) == std::vector<size_t>({1,0}));
    risky.deferred = false; // the only confirmed hit that takes a stock
    assert(variedOrder({risky,kick},1,2) == std::vector<size_t>({0,1}));
    auto likely = result({UTilt,Uair,Fair},D::Hard,1000);
    likely.placement += Line::likelyKO - Line::offstage;
    assert(variedOrder({dive,likely,kick},1,3) == std::vector<size_t>({0,1,2}));
    // A recurring internal link matters even with a different start.
    assert(dive.overlap(result({FThrow,Nair,Fair,Uair,FSmash},D::Hard),1) > 0);
    assert(dive.overlap(grab,2) == 0); // fixed second move
    Route tree;
    for (auto option : techChoices)
    {
        Line line;
        line.hits = {{FThrow,0,0,true},{Fair,20,8,true},{Fair,24,12,false},{Uair,50,23,true}};
        line.chases.push_back({option,40});
        tree.push_back(line);
    }
    const RouteChoice chase(tree,RouteRank(tree),D::Hard,false);
    assert(chase.moves == std::vector<Move>({FThrow,Fair}));
    assert(!chase.redundant(dive) && !dive.sameSetup(chase));
}

static void followUpTests()
{
    using namespace KailleraExport::Combo;
    Position s{};
    s.p.action = 0x0a;
    s.p.character = 7;
    s.p.facing = 1;
    s.body.squat = 4;
    s.body.jumpMul = 1;
    s.body.jumpBase = 24;
    s.body.drift = 31;
    s.body.accel = .04f;
    s.body.friction = .2f;
    s.body.gravity = 3.4f;
    s.body.fall = 66;
    s.d.air = true;
    s.d.action = 0x36;
    s.d.character = 6;
    s.d.facing = -1;
    s.d.x = 340;
    s.d.y = 280;
    s.d.stun = 10;
    s.d.damage = 40;
    Arena arena;
    arena.floors = {{-2200,2200,0,0}};
    arena.left = -5000;
    arena.right = 5000;
    auto find = [&](Move goal, int ticks) {
        return propose(s,std::vector<practice::Fighter>(ticks+1,s.d),goal,Any,8,false,arena);
    };
    auto reserved = [](const auto& plans,Move move) {
        return std::any_of(plans.begin(),plans.end(),[&](const Plan& p){
            return p.kind != Plan::Ordinary && p.move == move;
        });
    };
    // The catch has to fit in hitstun. The throw release can come later.
    assert(reserved(find(Any,6),FThrow));
    assert(!reserved(find(Any,5),FThrow));
    assert(!reserved(find(UTilt,8),FThrow));
    s.d.y = 1300;
    assert(!reserved(find(Any,9),FThrow));
    assert(startup(7,UpB) == 13 && startup(7,NeutralB) == 42 && startup(7,DownB) == 12);
    {
        auto air = s;
        air.p.character = 6;
        air.p.air = true;
        air.p.y = 300;
        air.d.x = 3000;
        auto count = [&](Move move, int window, Move goal = Any, Move finish = Any){
            std::vector<practice::Fighter> path(window+1,air.d);
            auto plans = propose(air,path,goal,finish,100,false,arena);
            return std::count_if(plans.begin(),plans.end(),[&](const Plan& p){ return p.move == move; });
        };
        // The press itself is frame one. Don't spend an emulator load
        // when even the faster airborne hitbox cannot come out in time.
        assert(count(DownB,23) == 0 && count(DownB,24) == 3);
        assert(count(NeutralB,17) == 0 && count(NeutralB,18) == 3);
        assert(count(DownB,26) < count(DownB,26,DownB));
        assert(count(DownB,26) < count(DownB,26,Any,DownB));
        air.p.character = 10;
        assert(count(DownB,1) > 0); // Rest
        air.p.character = 29;
        assert(count(DownB,2) > 0); // no startup bound for a custom fighter
    }
    s.d.damage = 110;
    s.victim.gravity = 3;
    s.victim.fall = 65;
    for (bool airborne : {false,true})
    {
        s.p.air = airborne;
        s.p.y = airborne ? 700 : 0;
        s.d.y = s.p.y + 980;
        for (int sign : {-1,1})
        {
            s.d.x = sign*550;
            assert(!reserved(find(Any,12),UpB));
            assert(reserved(find(Any,30),UpB));
            assert(!reserved(find(Uair,30),UpB));
        }
    }
    // Near either ledge a delayed spike can follow an outward launch.
    // Disallow the extra approach if the ground extends under the target.
    s.p.air = false;
    s.p.y = 0;
    for (int sign : {-1,1})
    {
        s.p.x = 1790*sign;
        s.p.facing = sign;
        s.d.x = 2100*sign;
        s.d.y = 970;
        std::vector<practice::Fighter> path(29,s.d);
        for (size_t i = 0; i < path.size(); ++i) {
            path[i].x += sign*float(i)*8;
            path[i].y -= float(i)*22;
        }
        assert(reserved(propose(s,path,Any,Any,6,false,arena),Dair));
        auto wide = arena;
        wide.floors = {{-3000,3000,0,0}};
        assert(!reserved(propose(s,path,Any,Any,6,false,wide),Dair));
    }
    s.d.stun = 1;
    s.d.y = -700;
    int depth = -1;
    assert(projectedDistance(s,arena,&depth) == 700 && depth == 700);

    // A target crossing behind the attacker can be followed with
    // either one or two jumps. With multihits off, don't reserve
    // either of those approaches for the second hit.
    s.p.x = 0;
    s.body.doubleX = .35f;
    s.body.doubleY = .9f;
    s.body.fast = 100;
    s.body.jumps = 2;
    s.d.damage = 50;
    s.d.stun = 24;
    for (int face : {-1,1})
    {
        s.p.facing = face;
        s.d.x = -110*face;
        s.d.y = 1750;
        std::vector<practice::Fighter> path(24,s.d);
        for (size_t i = 0; i < path.size(); ++i)
        {
            path[i].x -= face*3*float(i);
            path[i].y -= (6.f+.85f*i)*i;
        }
        for (int cap : {1,3})
        {
            std::set<int> jumps;
            for (const auto& p : propose(s,path,Any,Any,8,false,arena,nullptr,cap,true))
            {
                if (p.kind != Plan::Link || p.move != Fair || p.drift != face*80) continue;
                int count = 0;
                uint32_t last = 0;
                for (const auto pad : p.pads)
                {
                    if (pad & ~last & C) ++count;
                    last = pad;
                }
                jumps.insert(count);
            }
            if (cap == 1) assert(jumps.empty());
            else assert(jumps == std::set<int>({1,2}));
        }
    }
}

void comboTests()
{
    difficultyTests();
    routeTests();
    excerptTests();
    landingTests();
    followUpTests();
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
    assert(target.input(opt,d,Tech::Left) == 0 && target.responses == 1);
    Line route;
    route.chases = {{Tech::Left,12},{Tech::Right,45},{Tech::Miss,95}};
    // Re-arm only after the next hit. Both early and late attempts use
    // the next requested response, until that response actually lands.
    ++info.instance;
    assert(target.hit(opt,p,d,info));
    assert(target.input(opt,d,route.response(target.responses)) == (Z | stick(80,0)));
    d.action = 0x49;
    for (int i = 0; i < 15; ++i) assert(!target.input(opt,d,route.response(target.responses)));
    assert(target.responses == 2);
    ++info.instance;
    d.action = 0x36;
    assert(target.hit(opt,p,d,info));
    assert(!target.input(opt,d,route.response(target.responses)));
    d.action = 0x43;
    assert(!target.input(opt,d,route.response(target.responses)));
    assert(target.responses == 3 && route.response(target.responses) == Tech::Recorded);
    d.action = 0x36;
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
    auto win = safe;
    win.returned = false;
    win.won = true;
    assert(win.score() == safe.score() && win.placement() == safe.placement());
    assert(!win.returnUnconfirmed() && !RouteRank({win}).defer(true));
    Position finish{};
    finish.p.present = finish.d.present = true;
    finish.p.air = true;
    finish.p.action = 0x1b;
    finish.d.stocks = -1;
    finish.d.action = 1;
    assert(!finish.won());
    finish.finalKO = true;
    assert(finish.won());
    finish.p.action = 0;
    assert(!finish.won()); // don't reward a simultaneous death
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
