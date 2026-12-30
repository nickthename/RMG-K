#include "Practice/Defense.hpp"
#include "Replay/Smash64Memory.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <zlib.h>
#include <cstring>

using namespace practice;

static Timeline example()
{
    Timeline t(100);
    for (int i = 0; i < 100; ++i)
    {
        auto& f = t[i];
        f.record = 400+i;
        f.number = i;
        auto& a = f.ports[0];
        auto& b = f.ports[1];
        a.human = a.present = b.human = b.present = true;
        a.x = float(i);
        b.facing = -1;
        a.action = i >= 5 && i <= 9 ? 0xc7 : i >= 40 && i < 46 ? 0xd3 : 10;
        b.action = i >= 20 && i < 25 ? 0x4a : i == 50 ? 0x43 : i >= 60 ? 0 : 10;
        b.stocks = i < 60 ? 2 : 1;
        b.damage = i < 7 ? 20 : i < 42 ? 32 : 50;
        b.hits = i == 7 ? 1 : 0;
    }
    return t;
}

static void searchTests()
{
    auto t = example();
    Query q;
    q.window = 25;
    auto r = search(t,q);
    assert(r.size() == 2 && r[0].index == 7 && r[0].koAfter == -1 && r[1].koAfter == 18);
    q.response = Response::Right;
    q.outcome = Outcome::Survived;
    q.firstAction = q.lastAction = 0xc7;
    q.minHits = 1;
    assert(search(t,q).size() == 1);
    q.window = 10;
    assert(search(t,q).empty());
    q = {};
    q.event = Event::Tech;
    assert(search(t,q).size() == 1);
    q.event = Event::Miss;
    assert(search(t,q)[0].index == 50);
    q.event = Event::Move;
    assert(search(t,q).size() == 2);
    q.event = Event::AtFrame;
    q.frame = 8;
    assert(search(t,q).at(0).index == 8);
    t[8].ports[1].action = 0x9b;
    q.event = Event::Shielded;
    assert(search(t,q).at(0).index == 8);
    t[12].ports[0].action = 0xa7;
    q.event = Event::Grab;
    assert(search(t,q).at(0).index == 12);
    t[23].ports[0].action = 0x54;
    q.event = Event::Ledge;
    assert(search(t,q).at(0).index == 23);
    t[23].ports[0].air = true;
    q.event = Event::Landing;
    assert(search(t,q).at(0).index == 24);
    t[40].ports[1].hits = 3;
    q.event = Event::ComboEnd;
    q.minHits = 3;
    assert(search(t,q).at(0).index == 41);
    t = example();
    q = {};
    q.window = 18;
    q.outcome = Outcome::KO;
    q.firstAction = q.lastAction = 0xd3;
    assert(search(t,q).size() == 1);
    q.minDamage = 33;
    assert(search(t,q).empty());
    q = {};
    q.player = 1; q.opponent = 0;
    q.event = Event::HitTaken;
    assert(search(t,q).size() == 2);
    q = {};
    t.resize(13);
    q.outcome = Outcome::Survived;
    assert(search(t,q).empty());
    q.outcome = Outcome::Any;
    assert(search(t,q)[0].koAfter == -2);
    for (auto& f : t) if (f.number >= 7) f.game = 2;
    assert(search(t,q).empty());
    t = example();
    auto full = t;
    full.insert(full.begin(), 11, Frame{});
    assert(align(t, 38, full, 0, 1) == 49);
    assert(align(t, 99, full, 0, 1) == 110);
    full.insert(full.end(), t.begin(), t.end());
    assert(align(t, 38, full, 0, 1) == -1);
    full[49].ports[0].x++;
    assert(align(t, 38, full, 0, 1) == 149);
}

static void defenseTests()
{
    auto f = example()[7].ports[1];
    Fighter other = f;
    f.action = 0x33;
    f.stun = 10;
    f.x = 50;
    f.air = true;
    Defender cpu;
    Defense d;
    cpu.reset(d,123);
    assert(cpu.input(f,other,0xabcd) == 0xabcd);
    // With playback off, only recorded defensive input survives. R must
    // tech without the attack half of the grab macro.
    d.playback = false;
    cpu.reset(d,1);
    f.hitlag = 4;
    assert(cpu.input(f,other,0xc0104050) == 0x20004050);
    f.hitlag = 0;
    assert(cpu.input(f,other,0xc0104050) == 0x20004000);
    Fighter idle = f;
    idle.action = 10;
    idle.stun = 0;
    idle.air = false;
    assert(cpu.input(idle,other,0xffffffff) == 0);
    assert(cpu.input(idle,other,0xffffffff) == 0);

    // Stay neutral until hit, then interrupt airborne damage with Up B on
    // the first legal poll. A recorded attack must never leak into the setup
    // or resume after the special starts.
    d.escape = Escape::UpB;
    for (auto tech : {Tech::Recorded, Tech::Right, Tech::Miss})
    {
        d.techs.fill(tech);
        cpu.reset(d,1);
        assert(!cpu.input(idle,other,0xffffffff));
        auto hit = f;
        hit.character = 9; // Pikachu
        hit.action = 0x33; // DamageFlyHi
        hit.stun = 2;
        const auto prior = cpu.input(hit,other,0xc0104050);
        assert(prior == (tech == Tech::Recorded ? 0x20004000u :
                         tech == Tech::Right ? 0x20005000u : 0u));
        hit.stun = 1;
        assert(cpu.input(hit,other,0xc0104050) == 0x40000050);
        hit.stun = 0;
        hit.action = 0xeb; // aerial Quick Attack startup
        assert(!cpu.input(hit,other,0xffffffff));
        assert(!cpu.input(idle,other,0xffffffff));
        hit.action = 0x39; // actionable tumble on a subsequent hit
        assert(cpu.input(hit,other,0xffffffff) == 0x40000050);
    }
    d.escape = Escape::Shield;
    cpu.reset(d,1);
    assert(!cpu.input(idle,other,0xffffffff));
    cpu.input(f,other,0);
    assert(cpu.input(idle,other,0xffffffff) == 0x20000000);
    cpu.configure(d);
    assert(cpu.input(idle,other,0xffffffff) == 0x20000000);
    d.escape = Escape::Recorded;
    d.techs.fill(Tech::Right);
    cpu.reset(d,1);
    assert(cpu.input(f,other,0) == 0x20005000);
    d.techs.fill(Tech::Miss);
    d.firstHit = 3;
    d.di = DI::Low;
    cpu.reset(d,1);
    f.hitlag = 3;
    f.hits = 1;
    assert(!cpu.input(f,other,0xffffffff));
    d.firstHit = 1;
    // The two responses can be overridden independently. The search's
    // controller track is distinct from the original replay.
    d.di = DI::AsFound;
    d.techs.fill(Tech::Right);
    cpu.reset(d,1);
    assert(cpu.input(f,other,0x00105000,0xb000) == 0xb000);
    f.hitlag = 1;
    assert(cpu.input(f,other,0,0x2000b000) == 0x20005000);
    f.hitlag = 0;
    assert(cpu.input(f,other,0,0xb000) == 0x5000);
    d.techs.fill(Tech::AsFound);
    d.di = DI::None;
    cpu.reset(d,1);
    f.hitlag = 3;
    assert(!cpu.input(f,other,0x00105000,0xb000));
    f.hitlag = 1;
    assert(cpu.input(f,other,0,0x2000b000) == 0x2000b000);
    f.hitlag = 0;
    assert(cpu.input(f,other,0,0xb000) == 0xb000);
    d.techs.fill(Tech::Miss);
    // Count displacement along the intended axis with Smash's tap gate.
    int last = 0;
    for (DI level : {DI::None,DI::Low,DI::Medium,DI::High,DI::Max})
    {
        d.di = level;
        cpu.reset(d,1);
        int prevX = 0, prevY = 0, distance = 0;
        for (f.hitlag=30; f.hitlag; --f.hitlag)
        {
            const auto input = cpu.input(f,other,0xffffffff);
            assert(!(input >> 16));
            const int x = int8_t(input>>8), y = int8_t(input);
            if ((x >= 20 && prevX < 20) || (y >= 20 && prevY < 20) || (y <= -20 && prevY > -20))
            {
                assert(x*x + y*y >= 53*53);
                distance += x;
            }
            prevX=x;
            prevY=y;
        }
        assert(level == DI::None ? !distance : distance > last);
        if (level == DI::Low) assert(distance == 240);
        last = distance;
    }
    d = {};
    d.techs.fill(Tech::Random);
    d.weights = {0,0,0,0};
    cpu.reset(d,123);
    assert(cpu.chooseTech() == Tech::Miss);
    d.weights = {100,0,0,0};
    d.techs[1] = Tech::InPlace;
    d.escape = Escape::UpTilt;
    d.di = DI::High;
    cpu.reset(d,123);
    f.hitlag = 3;
    assert(cpu.input(f,other,1) == 0x5000);
    f.hitlag--;
    cpu.configure(d); // Closing settings mid-hit must preserve the DI phase.
    assert(cpu.input(f,other,1) == 0);
    f.hitlag = 0;
    assert(cpu.input(f,other,1) == 0x2000b000);
    // Remix can land directly from DamageFlyTop on the last hitstun frame.
    // Dropping the stick here turns a directional tech into tech in place.
    f.action = 0x36;
    f.stun = 1;
    assert(cpu.input(f,other,0) == 0xb000);
    f.action = 0x49; f.stun = 0;
    assert(cpu.input(f,other,1) == 0);
    assert(cpu.chooseTech() == Tech::InPlace);
    f.action = 0x1a;
    assert(cpu.input(f,other,1) == 0);
    f.air = false; f.action = 0xa;
    assert(cpu.input(f,other,1) == 0x80000028);
    f.action = 0xc7;
    assert(cpu.input(f,other,1) == 1);
    cpu.reset(d,123);
    assert(cpu.chooseTech() == Tech::Left);
    d.weights = {30,30,30,10};
    Defender otherCpu;
    cpu.reset(d,22); otherCpu.reset(d,22);
    for (int i=0; i<100; ++i) assert(cpu.chooseTech() == otherCpu.chooseTech());

    d = {};
    d.escape = Escape::Bair;
    cpu.reset(d,1);
    f.air = true;
    f.action = 0x39;
    f.facing = -1;
    f.stun = 1;
    assert(cpu.input(f,other,1) == 0x80005000);
    f.stun = 0;
    assert(cpu.input(f,other,1) == 0);
    assert(cpu.input(f,other,1) == 0x80005000);
    f.action = 0xd3;
    assert(cpu.input(f,other,1) == 1);
    f.action = 0x1a;
    assert(cpu.input(f,other,1) == 1);
}

static void put(std::string& s, size_t offset, uint32_t v)
{
    for (int i=0; i<4; ++i) s.at(offset+i) = char(v >> (i*8));
}

static std::string pack(std::string stream)
{
    std::string file(136,0);
    file.replace(0,6,"RMGR\6\5");
    file.replace(8,7,"smash64");
    uLongf length = compressBound(stream.size());
    file.resize(136 + length);
    int rc = compress((Bytef*)file.data()+136, &length, (const Bytef*)stream.data(), stream.size());
    assert(rc == Z_OK);
    put(file,128,stream.size()); put(file,132,length);
    file.resize(136+length);
    return file;
}

static void fileTests()
{
    // Includes unknown commands, trailing fields, a countdown and sparse ports.
    std::string s("\1\4\2\204\0\4\110\0\5\5\0\176\1\0",14);
    s += char(2) + std::string(132,0);
    s += "\176X";
    for (int i=-1; i<3; ++i)
    {
        std::string state(72,0);
        put(state,0,uint32_t(i));
        state[4]=2;
        put(state,6,0xd2);
        put(state,28,40+i);
        s += char(4)+state;
    }
    s += std::string("\5\2\0\0\0\1",6);
    std::string err;
    Timeline t;
    auto good = pack(s);
    assert(readRmgr(good,t,err) && t.size()==3 && t.back().ports[2].damage==42);
    assert(t[0].ports[2].action==0xd2 && !t[0].ports[1].present);
    auto invalid = good;
    put(invalid,128,0xffffffff);
    assert(!readRmgr(invalid,t,err));
    for (size_t i=0;i<good.size();++i) assert(!readRmgr(good.substr(0,i),t,err));
    s[s.size()-6-73+5]=4;
    assert(!readRmgr(pack(s),t,err) && t.size()==3);
    s.pop_back();
    assert(!readRmgr(pack(s),t,err));
}

void comboTests();

int main(int argc, char** argv)
{
    searchTests();
    defenseTests();
    comboTests();
    fileTests();
    for (int i=1; i<argc; ++i)
    {
        std::ifstream file(argv[i],std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(file)),{}),error;
        Timeline t;
        if (!readRmgr(data,t,error)) { std::cerr << argv[i] << " " << error << '\n'; return 1; }
        Query q;
        std::cout << argv[i] << " " << t.size() << " frames, " << search(t,q).size() << " hits";
        q.firstAction = q.lastAction = 0xc7;
        q.outcome = Outcome::Survived;
        std::cout << ", " << search(t,q).size() << " surviving up tilts\n";
    }
    std::cout << "Practice checks passed\n";
}
