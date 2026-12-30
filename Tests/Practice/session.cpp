// Use real KREC parsing, pad lookup, RDRAM sampling and session logic. Simulate
// the emulator callbacks, controller and memory so no commercial ROM is needed.
#define CORE_INTERNAL
#include "Practice/Session.hpp"
#include "Practice/Combo.hpp"
#include "Practice/Menu.hpp"
#include "Practice/ComboMeter.hpp"
#include "Replay/Smash64Memory.hpp"
#include "Emulation.hpp"
#include "Kaillera.hpp"
#include "RollbackNetcode.hpp"
#include "RomSettings.hpp"
#include "m64p/Api.hpp"
#include "n02_client.h"

#include <cassert>
#include <bit>
#include <cstdio>
#include <fstream>

namespace
{
using Callback = void (*)(const uint32_t*, size_t);
Callback tick = nullptr;
void setBoundary(Callback cb) { tick = cb; }
uint32_t pad = 0x80000000;
std::vector<uint32_t> menuPads;
int savedAttempt, savedElapsed;
uint32_t savedVolume, savedSettings, savedClockFlags;
int saves = 0, restores = 0, seek = -1;
std::vector<uint32_t> ram(0x100000 / 4);
uint32_t& word(int address) { return ram.at(address / 4); }
void frame(int record)
{
    assert(n02::playbackSeekToFrame(record));
    assert(tick);
    tick(ram.data(), ram.size() * 4);
}
}

namespace m64p
{
CoreApi::CoreApi() = default;
CoreApi::~CoreApi() = default;
m64p_dynlib_handle CoreApi::GetHandle() { return nullptr; }
CoreApi Core;
}

CoreLibrarySymbol CoreGetLibrarySymbol(CoreLibraryHandle, const char* symbol)
{
    assert(std::string(symbol) == "set_replay_boundary_callback");
    return reinterpret_cast<CoreLibrarySymbol>(setBoundary);
}
bool CorePluginsRedrawScreen()
{
    auto state = practice::status();
    assert(state.menu >= 0 && state.attempt == savedAttempt && state.elapsed == savedElapsed);
    assert(!menuPads.empty());
    pad = menuPads.front();
    menuPads.erase(menuPads.begin());
    return true;
}
bool CoreGetCurrentRomSettings(CoreRomSettings& rom)
{
    rom.MD5 = "f7c52568a31aadf26e14dc2b6416b2ed";
    return true;
}
std::shared_ptr<const practice::ComboSprites> practice::comboSprites(int) { return {}; }
bool CoreIsKailleraPlaybackMode() { return true; }
int CoreGetKailleraNumPlayers() { return 2; }
bool CoreStartPlaybackSeek(int target, bool pause) { assert(!pause); seek = target; return true; }
bool CoreRollbackSaveFullStateInto(CoreRollbackState& state, unsigned char*, int, int record)
{
    savedVolume = word(0x9d97c);
    savedSettings = word(0x20004);
    savedClockFlags = word(0x6017c);
    ++saves;
    state.frame = record;
    return true;
}
bool CoreRollbackLoadGameState(const CoreRollbackState& state)
{
    assert(state.frame == 3);
    word(0x9d97c) = savedVolume;
    word(0x20004) = savedSettings;
    word(0x6017c) = savedClockFlags;
    ++restores;
    return true;
}
bool CoreRollbackSampleInput(void* data, int size, int players)
{
    assert(size == 4 && players == 1);
    *static_cast<uint32_t*>(data) = pad;
    return true;
}

int main()
{
    using namespace practice;
    // Cycling and the popup must cover the same values. Moving along the
    // short last row of DI or Direction must never select an empty cell.
    for (bool lesson : {false, true})
    for (bool playback : {false, true})
    for (int row = 0; row < menu::Return; ++row)
    {
        Drill drill;
        drill.defense.playback = playback;
        const auto grid = menu::setting(row, drill.defense, lesson);
        if (row == menu::Techs || row == menu::DIType)
            assert((grid.label(grid.count-1) == "As found") == lesson);
        if (row == menu::ActOut)
            assert(grid.label(0) == (playback ? "Recorded" : "Neutral"));
        for (int i = 0; i < grid.count; ++i)
        {
            menu::select(drill,row,i);
            assert(menu::current(row,drill.defense,drill.duration,drill.music) == i);
            assert(!grid.label(i).empty());
            int next = grid.move(i,0,1);
            assert(next >= 0 && next < grid.count && grid.move(next,0,-1) == i);
            next = grid.move(i,1,0);
            assert(next >= 0 && next < grid.count && grid.move(next,-1,0) == i);
        }
    }
    Defense config;
    assert(!menu::enabled(menu::DIDirection,config) && !menu::enabled(menu::FirstHit,config));
    config.di = DI::Low;
    config.playback = false;
    assert(menu::enabled(menu::FirstHit,config) && menu::enabled(menu::ActOut,config));
    std::string file(400, 0);
    file.replace(0, 4, "KRC1");
    file[264] = 1;
    file[268] = 2;
    for (unsigned i = 0; i < 10; ++i)
    {
        if (i == 3) file.append("\x08P\0hi\0", 6); // chat must be skipped
        uint32_t inputs[2] = {100+i, 200+i};
        file.append("\x12\x08\0", 3);
        file.append(reinterpret_cast<char*>(inputs), sizeof(inputs));
    }
    std::ofstream("sample.krec", std::ios::binary).write(file.data(), file.size());
    assert(!queue(nullptr));
    assert(n02::playbackLoad("sample.krec"));
    assert(n02::playbackGetTotalFrames() == 10);
    uint32_t values[2]{};
    n02::playbackCopyPads(10, values, 2);
    assert(values[0] == 0 && values[1] == 0);
    word(0xa4ad0) = 0x16000000;
    word(0xa50e8) = 0x80020000;
    word(0x20000) = 0x01060003; // timed stock
    word(0x20004) = 0x02000803; // two players, eight minutes, four stocks
    word(0x20014) = 2; // two ticks from timeout
    word(0x466f0 + 11*4) = 0x80060000;
    word(0x60004) = 0x80060100;
    word(0x6000c) = word(0x6010c) = 0x0b170002;
    word(0x6002c) = 0x80111a3c; // unrelated HUD element
    word(0x6012c) = 0x80112c18; // timer
    word(0x6017c) = 4;
    // JP has a different object list and timer callback. Ignore other sprites
    // even if a damaged list loops back on itself.
    namespace ssb = rmgk::replay::smash64;
    const rmgk::replay::RdramView view(ram.data(), ram.size()*4);
    assert(!ssb::HasRemixComboMeter(view));
    word(0x6002c) = 0x800ccf00;
    assert(!ssb::HasRemixComboMeter(view)); // shared interface sprite callback
    word(0x60000) = 0x3fe;
    assert(ssb::HasRemixComboMeter(view));
    word(0x6002c) = 0x80111a3c;
    word(0x60000) = 0;
    word(0x466e0 + 11*4) = 0x80060200;
    word(0x6020c) = 0x0b170002;
    word(0x60204) = 0x80060200;
    word(0x6022c) = 0x80112c18;
    assert(!ssb::FindMatchTimerGObj(view, ssb::RomVariant::VanillaJp));
    word(0x6022c) = 0x80110828;
    assert(ssb::FindMatchTimerGObj(view, ssb::RomVariant::VanillaJp) == 0x80060200);
    word(0x20010) = 0x00010000;
    for (int i = 0; i < 2; ++i)
    {
        word(0x20078 + i*0x74) = 0x80030000 + i*0x100;
        word(0x30084 + i*0x100) = 0x80040000 + i*0x2000;
        word(0x40024 + i*0x2000) = 10;
        word(0x40044 + i*0x2000) = 1;
    }

    // A synthetic 8x10 tile. Odd rows live in the second half of their
    // texture words and the palette is selected by the current costume.
    word(0x409c8) = 0x80050000;
    word(0x50340) = 0x80051000;
    word(0x51000) = 0x80052000;
    word(0x51004) = 0x80053000;
    word(0x52004) = 0x0008000a;
    word(0x52034) = 0x80054000;
    word(0x53000) = 0x80055000;
    word(0x53004) = 0x80055100;
    word(0x54000) = 0x00080010;
    word(0x54008) = 0x80056000;
    word(0x55000) = 0x0000ffff;
    word(0x55100) = 0x0000f801;
    word(0x56000) = 0x10000000;
    word(0x5600c) = 0x00000001;
    Sampler sampler;
    sampler.variant = identify("F7C52568A31AADF26E14DC2B6416B2ED");
    {
        Sampler replay = sampler;
        auto sample = [&](int status) {
            word(0x20010) = status << 16;
            return replay.sample(ram.data(),ram.size()*4,10);
        };
        assert(sample(1).ports[0].present);
        assert(!sample(5).ports[0].present); // timeout
        assert(sample(1).ports[0].present);
        word(0x40024) = 1; // DeadSide
        assert(!sample(5).ports[0].present); // no final stock loss
        word(0x20028) = 0xff;
        assert(!sample(5).ports[0].present); // already outside the match
        word(0x20028) = 0;
        word(0x40024) = 10;
        const auto before = sample(1);
        word(0x20028) = 0xff;
        word(0x40024) = 1;
        const auto end = sample(5);
        assert(end.finalKO && end.game == before.game && end.number == before.number+1);
        assert(end.ports[0].stocks == -1 && end.ports[0].action == 1);
        assert(end.ports[1].present && end.ports[1].action == 10);
        assert(!sample(5).ports[0].present && !sample(6).ports[0].present);
        word(0x20028) = 0;
        word(0x40024) = 10;
        const auto next = sample(1);
        assert(!next.finalKO && next.number == 0 && next.game == end.game+1);
        word(0xa4ae0) = 0x100; // match reset
        word(0x20028) = 0xff;
        word(0x40024) = 1;
        assert(!sample(5).ports[0].present);
        word(0xa4ae0) = word(0x20028) = 0;
        word(0x40024) = 10;
        word(0x20010) = 0x00010000;
    }
    word(0x30078) = std::bit_cast<uint32_t>(25.f);
    word(0x40054) = std::bit_cast<uint32_t>(-23.f);
    word(0x40058) = std::bit_cast<uint32_t>(50.f);
    word(0x50054) = std::bit_cast<uint32_t>(.5f);
    auto motion = sampler.inspect(ram.data(),ram.size()*4,0);
    assert(motion.animation == 25 && motion.launchX == -23 && motion.launchY == 50);
    assert(motion.friction == .5f);
    word(0x40160) = 9;
    word(0x40180) = 100;
    assert(!sampler.inspect(ram.data(),ram.size()*4,0).landingLag);
    word(0x40024) = 0xd4;
    motion = sampler.inspect(ram.data(),ram.size()*4,0);
    assert(motion.sinceZ == 9 && motion.landingLag);
    word(0x40160) = word(0x40180) = 0;
    assert(!sampler.inspect(ram.data(),ram.size()*4,0).landingLag);
    word(0x40024) = 10;
    word(0x30078) = word(0x40054) = word(0x40058) = word(0x50054) = 0;

    // A moving floor with vertices in reverse X order. Addresses are
    // virtual RDRAM addresses. Incomplete and malformed groups are ignored.
    {
        std::vector<uint32_t> arena(0x132000/4);
        auto sample = [&]{ return sampler.arena(arena.data(),arena.size()*4); };
        auto set = [&](int addr, uint32_t value){ arena.at(addr/4) = value; };
        assert(sample().floors.empty());
        set(0x131300,0x80010000);
        set(0x10074,0x0fa0f448); // 4000, -3000
        set(0x10078,0x1388ec78); // 5000, -5000
        set(0x131304,0x80011000);
        set(0x131348,1u<<16);
        set(0x13134c,0x80012000);
        set(0x13136c,0x80013000);
        set(0x131370,0x80014000);
        set(0x131374,0x80015000);
        set(0x131378,0x80016000);
        set(0x11000,0x80017000);
        set(0x17084,1);
        set(0x1701c,std::bit_cast<uint32_t>(20.f));
        set(0x17020,std::bit_cast<uint32_t>(50.f));
        set(0x16000,2);
        set(0x15000,1);
        set(0x14000,0x00640064); // (100,100), (-100,0)
        set(0x14004,0x0000ff9c);
        auto stage = sample();
        assert(stage.top == 4000 && stage.bottom == -3000 && stage.left == -5000 && stage.right == 5000);
        assert(stage.floors.size() == 1);
        const auto floor = stage.floors.front();
        assert(floor.left == -80 && floor.right == 120 && floor.height(20) == 100);
        set(0x17084,3);
        assert(sample().floors.empty());
        set(0x17084,1);
        set(0x16000,0xffff);
        assert(sample().floors.empty());
        set(0x16000,2);
        set(0x131370,0x807ffffc);
        assert(sample().floors.empty());
    }
    auto icon = sampler.stock(ram.data(),ram.size()*4,0);
    assert(icon[0]==0xffff && icon[15]==0xffff && !icon[8]);
    word(0x20024) = 0x100;
    assert(sampler.stock(ram.data(),ram.size()*4,0)[0]==0xf801);
    assert(sampler.stock(ram.data(),ram.size()*4,1)==StockIcon{});
    word(0x20024) = 0;

    word(0x20ba8) = 0xe426d97c;
    word(0x20bb4) = 0xac20d978;
    word(0x9d97c) = 0x46f00000; // BGM volume 30720
    assert(queue(nullptr));
    beginFile();
    frame(1);
    frame(1); // duplicate VI
    frame(2);
    frame(3);
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    frame(4);
    word(0x40024) = 10;
    word(0x40040) = 0;
    assert(!overrideInput(values, 2) && seek == 10);
    endFile();
    auto scan = takeScan();
    assert(!tick && status().phase == Phase::Done && scan.size() == 4);
    assert(scan[2].record == 3 && scan[2].number == 2 && scan[2].ports[1].human);

    assert(word(0x9d97c) == 0x46f00000); // scan did not alter music
    assert(word(0x20004) == 0x02000803 && word(0x6017c) == 4); // scan kept the match clock
    Drill d;
    d.start = scan[2];
    d.handoff = scan[3];
    d.duration = 2;
    d.player = 1;
    d.opponent = 0;
    d.defense.di = DI::High;
    d.defense.direction = Direction::Left;
    assert(queue(&d));
    beginFile();
    frame(1);
    assert(seek == 3 && !overrideInput(values, 2));
    assert(word(0x20004) == 0x02000803 && word(0x6017c) == 4); // still seeking
    frame(3);
    assert(saves == 1 && status().attempt == 1);
    assert(word(0x20004) == 0x02006403 && word(0x20000) == 0x01060003);
    assert(word(0x6017c) == 5 && !word(0x6007c) && word(0x20014) == 2);
    assert(!status().music && word(0x9d978)==1 && !word(0x9d97c));
    frame(3); // no PIF read on this VI, lead-in must still be active
    assert(status().elapsed == -1);
    assert(overrideInput(values, 2) && values[0] == 103 && values[1] == 203);
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    frame(3);
    assert(overrideInput(values, 2) && values[0] == 0xb000 && values[1] == pad);
    pad |= 0x04000000; // Down still goes to the game.
    assert(overrideInput(values, 2) && values[1] == pad);
    pad ^= 0x06000000; // Replace down with left to retry.
    assert(overrideInput(values, 2) && values[1] == 0x80000000);
    word(0x40024) = 10;
    word(0x40040) = 0;
    word(0x6017c) = 0;
    word(0x20004) = 0x02000803;
    frame(3);
    assert(restores == 1 && status().attempt == 2);
    assert(word(0x20004) == 0x02006403 && word(0x6017c) == 5);
    assert(overrideInput(values, 2) && values[0] == 103 && values[1] == 203);
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    frame(3);
    assert(restores == 1); // held button
    frame(3);
    frame(3);
    assert(restores == 1 && status().elapsed == 2); // timer expired in hitlag
    word(0x40040) = 0;
    word(0x4018c) = 1; // is_hitstun
    word(0x40b18) = 1; // hitstun counter
    for (int i = 0; i < 40; ++i) frame(3);
    assert(restores == 1);
    word(0x4018c) = word(0x40b18) = 0;
    word(0x40024) = 10;
    for (int i = 0; i < 29; ++i) frame(3);
    assert(restores == 1);
    // A follow-up on the final grace frame starts a fresh window, even if
    // damage registers before the opponent enters the damage animation.
    word(0x4002c) = 6;
    word(0x20074) = 2;
    frame(3);
    for (int i = 0; i < 29; ++i) frame(3);
    assert(restores == 1);
    assert(status().comboHits == 2 && !status().lesson);
    frame(3); // a stale combo counter cannot hold the loop open
    assert(restores == 2 && status().attempt == 3);
    word(0x4002c) = word(0x20074) = 0;
    retry();
    frame(3);
    assert(restores == 3 && n02::playbackGetCurrentFrame() == 3);
    word(0x40024) = 10;
    word(0x40040) = 0;
    auto openMenu = [&](std::vector<uint32_t> inputs) {
        savedAttempt = status().attempt;
        savedElapsed = status().elapsed;
        menuPads = std::move(inputs);
        pad = 0x10000000;
        assert(overrideInput(values, 2));
        frame(3);
        assert(menuPads.empty() && status().menu == -1);
    };
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    // Hold Start, change tech and close with B without resetting the attempt.
    openMenu({0x10000000, 0x01000000, 0, 0x40000000});
    assert(status().defense.techs[4] == Tech::Random && restores == 3);
    assert(status().elapsed == 0 && !word(0x9d97c));
    assert(overrideInput(values, 2) && values[1] == 0); // no B leak
    // A opens at the current choice, holding it cannot auto-confirm.
    // Stick down and left from Random selects Left. Cancel a second change.
    constexpr uint32_t A = 0x80000000, B = 0x40000000, Start = 0x10000000;
    constexpr uint32_t Up = 0x08000000, Down = 0x04000000, Right = 0x01000000;
    openMenu({A,A,0,0xb0,0,0xb000,0,A,0,A,Down,B,0,B});
    assert(status().defense.techs[0] == Tech::Left && status().picker == -1);
    // Wrap up twice to Music. A, right, A selects On. Navigate the eight
    // rows of Act out and wrap to the final option using up and right.
    openMenu({Up,0,Up,A,Right,A,Up,0,Up,A,Up,0,Right,A,Start});
    assert(status().defense.escape == Escape::Dair);
    assert(status().music && word(0x9d97c) == 0x46f00000 && restores == 3);
    assert(overrideInput(values, 2)); // held Start must not reopen
    frame(3);
    assert(restores == 3 && status().elapsed == 3);
    // Explicit retry must still take effect immediately in hitlag.
    pad = 0x02000000;
    assert(overrideInput(values, 2));
    frame(3);
    assert(restores == 4 && status().music && word(0x9d97c) == 0x46f00000);
    // Loop length opens at 1s for this short test drill. Select 7s and
    // make sure Start dismisses a subsequent unconfirmed selection.
    openMenu({Up,0,Up,0,Up,A,Down,Right,A,0,A,Right,Start});
    assert(status().duration == 420 && status().picker == -1);
    pad = 0;
    assert(overrideInput(values, 2));
    openMenu({0, Up, A});
    assert(status().leave && restores == 4);
    cancel();
    assert(!overrideInput(values, 2));
    endFile();
    assert(!tick && status().phase == Phase::Idle);

    word(0x40024) = 10;
    word(0x40040) = 0;
    d.start.ports[1].damage++;
    assert(queue(&d));
    beginFile();
    frame(3);
    assert(status().phase == Phase::Error && !overrideInput(values, 2) && saves == 1);
    endFile();
    pad = 0; // release the retry button before starting another attempt
    d.start = scan[2];
    assert(queue(&d));
    beginFile();
    frame(3);
    assert(overrideInput(values, 2));
    frame(3); // player never entered the expected hitlag state
    assert(status().phase == Phase::Error && !overrideInput(values, 2) && saves == 2);
    endFile();
    d.handoff = d.start;
    assert(queue(&d));
    beginFile();
    frame(3);
    frame(3);
    assert(status().attempt == 1 && status().elapsed == 1);
    frame(3);
    assert(status().attempt == 2 && status().elapsed == 0); // neutral resets on time
    frame(3);
    word(0x40024) = 0xac; // grabbed on the timer boundary
    for (int i = 0; i < 40; ++i) frame(3);
    assert(status().attempt == 2);
    word(0x40024) = 10;
    for (int i = 0; i < 30; ++i) frame(3);
    assert(status().attempt == 3);
    frame(3);
    word(0x40024) = 0x33;
    word(0x40040) = 4; // hit on the timer boundary
    word(0x20074) = 5;
    frame(3);
    assert(status().attempt == 3 && status().elapsed == 2);
    // The opponent crosses the blast zone just as the combo grace runs out.
    // Give the KO its own second, even when the death animation ends sooner.
    word(0x40040) = 0;
    word(0x40024) = 10;
    word(0x20028) = 1; // opponent's stock count (signed byte at 0x2002b)
    for (int i = 0; i < 29; ++i) frame(3);
    assert(status().comboHits == 5);
    word(0x40024) = 1; // side KO
    word(0x20028) = 0;
    frame(3);
    assert(!status().comboHits); // make room for SCORE even with a stale count
    word(0x20074) = 0;
    for (int i = 0; i < 44; ++i) frame(3);
    assert(!status().comboHits);
    word(0x40024) = 7; // respawn
    for (int i = 0; i < 15; ++i) frame(3);
    assert(status().attempt == 3);
    frame(3);
    assert(status().attempt == 4);

    // On the last stock the sampler may go straight to the game-end screen.
    word(0x40024) = 10;
    frame(3);
    word(0x20010) = 0x00050000;
    word(0x20028) = 0xff;
    frame(3);
    for (int i = 0; i < 59; ++i) frame(3);
    assert(status().attempt == 4);
    frame(3);
    assert(status().attempt == 5);

    // A star KO precedes the stock change. D-pad left still skips the wait.
    word(0x20010) = 0x00010000;
    word(0x20028) = 0;
    frame(3);
    word(0x40024) = 2;
    frame(3);
    assert(status().attempt == 5);
    pad = 0x02000000;
    assert(overrideInput(values, 2));
    frame(3);
    assert(status().attempt == 6);
    word(0x40024) = 10;
    frame(3);
    frame(3);
    assert(status().attempt == 7); // retry clears the previous KO grace
    cancel();
    endFile();
    d.handoff = scan[3];
    word(0x40024) = 10;
    word(0x40040) = 0;
    d.playlist = true;
    d.duration = 0;
    d.defense = {};
    pad = 0;
    assert(queue(&d));
    beginFile();
    frame(3);
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    // Skip inactive DI controls, turn playback off and pick Up B from Act out.
    openMenu({Down,0,Down,Right,Down,A,Down,Right,A,B});
    assert(!status().defense.playback && status().defense.escape == Escape::UpB);
    assert(values[0] == 103 && values[1] == 203); // lead-in unchanged
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    frame(3);
    assert(overrideInput(values,2) && values[0] == 104); // recorded DI
    word(0x40040) = 0;
    word(0x4014c) = 1; // airborne
    word(0x4018c) = 1;
    word(0x40b18) = 2;
    frame(3);
    assert(overrideInput(values,2) && !values[0]);
    word(0x40b18) = 1;
    frame(3);
    assert(overrideInput(values,2) && values[0] == 0x40000050);
    word(0x4014c) = word(0x4018c) = word(0x40b18) = 0;
    word(0x40024) = 0xe0;
    frame(3);
    assert(overrideInput(values,2) && !values[0]);
    word(0x40024) = 10;
    frame(3);
    assert(overrideInput(values,2) && !values[0]);
    word(0x40024) = 0; // even a KO cannot auto-retry a manual loop
    for (int i=0;i<400;++i) frame(3);
    assert(status().attempt == 1);
    pad = Right;
    assert(overrideInput(values,2) && status().next && status().leave);
    cancel();
    endFile();
    // Still holding Next when the following drill starts must not skip it.
    word(0x40024) = 10;
    d.handoff = d.start;
    assert(queue(&d));
    beginFile();
    frame(3);
    assert(overrideInput(values,2) && !status().next && !values[1]);
    word(0x20010) = 0x00020000; // recorded pause
    frame(3);
    word(0x20010) = 0x00010000;
    word(0x6017c) = 0; // Smash unhides all HUD elements on resume
    frame(3);
    assert(word(0x6017c) == 1 && !word(0x6007c));
    cancel();
    endFile();
    // Stock-only matches have no timer object.
    word(0x20000) = 0x01060002;
    word(0x20004) = 0x02000803;
    word(0x60004) = 0;
    assert(queue(&d));
    beginFile();
    frame(3);
    assert(status().attempt == 1 && word(0x20004) == 0x02000803 && !word(0x6007c));
    cancel();
    endFile();
    // Local combo practice: only the demo plays both tracks. D-right
    // restores the original checkpoint; D-left always returns control.
    auto lesson = std::make_shared<combo::Lesson>();
    lesson->line.inputs = {{A,0x5000},{combo::C,0},{combo::Z,0xb000}};
    lesson->options.direction = int(Direction::Left);
    lesson->options.strength = 70;
    d.lessons = {lesson};
    d.defense.di = DI::AsFound;
    d.defense.direction = Direction::Left;
    d.defense.techs.fill(Tech::AsFound);
    d.defense.escape = Escape::Neutral;
    d.defense.playback = false;
    assert(!queue(&d)); // playlist D-right is already reserved
    d.playlist = false;
    d.duration = 1;
    d.handoff = d.start;
    assert(queue(&d));
    beginFile();
    frame(3);
    assert(status().lesson && !status().watching && status().demoLength==3);
    assert(!status().comboHits);
    pad = A;
    assert(overrideInput(values,2) && values[1]==A && values[0]==0x5000);
    word(0x20070) = 25;
    word(0x20074) = 2;
    frame(3);
    assert(status().comboHits==2 && status().comboX==55);
    assert(!status().playerPad && !status().opponentPad);
    word(0x20070) = word(0x20074) = 0;
    assert(status().attempt==1 && status().elapsed==1); // live timing covers the entire route
    pad = Right;
    assert(overrideInput(values,2));
    frame(3);
    assert(status().watching && status().attempt==1 && status().demoFrame==0);
    assert(!status().comboHits);
    pad = Down | B;
    assert(overrideInput(values,2) && values[1]==A && values[0]==0x5000);
    word(0x20070) = 12;
    word(0x20074) = 1;
    frame(3);
    assert(status().watching && status().demoFrame==1 && status().slowdown==2);
    assert(!status().comboHits);
    word(0x20070) = word(0x20074) = 0;
    assert(status().playerPad==A && status().opponentPad==0x5000);
    assert(overrideInput(values,2) && values[1]==combo::C && !values[0]);
    frame(3);
    assert(status().watching && status().slowdown==2); // held Down; live loop duration ignored
    assert(!status().comboHits);
    pad = 0;
    assert(overrideInput(values,2) && values[1]==combo::Z && values[0]==0xb000);
    frame(3);
    assert(!status().watching && status().attempt==2 && status().elapsed==0);
    assert(!status().comboHits);
    pad = Right;
    assert(overrideInput(values,2) && !values[1]);
    frame(3);
    assert(status().watching);
    pad = 0x02000000;
    assert(overrideInput(values,2));
    frame(3);
    assert(!status().watching && status().attempt==3);
    pad = B;
    assert(overrideInput(values,2) && values[1]==B && !values[0]); // different attack
    word(0x40024) = 0x29;
    word(0x40040) = 6;
    word(0x4080c) = 1;
    word(0x40810) = 0x10000;
    word(0x40828) = 0x40004;
    frame(3);
    assert(overrideInput(values,2) && values[0]==combo::stick(-70,0)); // DI follows actual contact
    word(0x40024) = 10;
    word(0x40040) = 0;
    cancel();
    endFile();
    // Paging changes only the active demonstration, including during
    // Watch. The direction, strength and tech settings persist on retries.
    auto next = std::make_shared<combo::Lesson>(*lesson);
    next->line.inputs[0] = {combo::C,0x4000};
    d.lessons.push_back(next);
    d.selected = 2;
    assert(!queue(&d));
    d.selected = 0;
    assert(queue(&d));
    beginFile();
    frame(3);
    pad = 0;
    assert(overrideInput(values,2));
    openMenu({Down,Right,0,Right,0,Right,Down,Right,0,Right,0,Right,Down,Right,B});
    assert(status().defense.techs.front() == Tech::Left);
    assert(status().defense.di == DI::Low && status().defense.direction == Direction::Right);
    pad = Up;
    assert(overrideInput(values,2));
    frame(3);
    assert(status().watching && status().lesson == next && status().selected == 1 && status().count == 2);
    assert(overrideInput(values,2) && values[1]==combo::C && values[0]==0x4000);
    frame(3);
    assert(status().selected == 1); // held Up
    openMenu({0x02000000,A});
    assert(status().watching && status().lesson == lesson && !status().demoFrame);
    assert(overrideInput(values,2) && values[1]==A && values[0]==0x5000);
    pad = 0x02000000;
    assert(overrideInput(values,2));
    frame(3);
    assert(!status().watching && status().defense.di == DI::Low);
    openMenu({0x02000000,Start});
    assert(!status().watching && status().lesson == next && status().elapsed == 0);
    pad = 0;
    assert(overrideInput(values,2));
    word(0x40024) = 0x29;
    word(0x40040) = 6;
    frame(3);
    assert(overrideInput(values,2) && values[0]==combo::stick(80,0));
    word(0x40024) = 10;
    word(0x40040) = 0;
    cancel();
    endFile();
    d.lessons.pop_back();
    lesson->line.hits = {{combo::UTilt,1,10,true}};
    assert(queue(&d));
    beginFile();
    frame(3);
    pad = 0;
    assert(overrideInput(values,2));
    pad = Right;
    assert(overrideInput(values,2));
    frame(3);
    assert(status().watching);
    pad = 0;
    assert(overrideInput(values,2));
    frame(3); // expected hit never occurred
    assert(status().phase==Phase::Error);
    cancel();
    endFile();
    // The first tech matches, but the second is a missed tech rather
    // than an in-place tech. Watch must catch a later divergence too.
    lesson->line.hits.clear();
    lesson->line.chases = {{Tech::Miss,1},{Tech::InPlace,2}};
    assert(queue(&d));
    beginFile();
    frame(3);
    pad = 0;
    assert(overrideInput(values,2));
    pad = Right;
    assert(overrideInput(values,2));
    frame(3);
    assert(status().watching);
    pad = 0;
    word(0x40024) = 0x43;
    assert(overrideInput(values,2));
    frame(3);
    assert(status().watching && status().demoFrame == 1);
    assert(overrideInput(values,2));
    frame(3);
    assert(status().phase == Phase::Error);
    word(0x40024) = 10;
    cancel();
    endFile();

    d.lessons.clear();
    n02::playbackBeginStream();
    assert(!queue(&d));
    n02::playbackStopStream();
    puts("KREC handoff and retry passed");
}
