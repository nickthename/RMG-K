// Use real KREC parsing, pad lookup, RDRAM sampling and session logic. Simulate
// the emulator callbacks, controller and memory so no commercial ROM is needed.
#define CORE_INTERNAL
#include "Practice/Session.hpp"
#include "Emulation.hpp"
#include "Kaillera.hpp"
#include "RollbackNetcode.hpp"
#include "RomSettings.hpp"
#include "m64p/Api.hpp"
#include "n02_client.h"

#include <cassert>
#include <cstdio>
#include <fstream>

namespace
{
using Callback = void (*)(const uint32_t*, size_t);
Callback tick = nullptr;
void setBoundary(Callback cb) { tick = cb; }
uint32_t pad = 0x80000000;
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
bool CoreGetCurrentRomSettings(CoreRomSettings& rom)
{
    rom.MD5 = "f7c52568a31aadf26e14dc2b6416b2ed";
    return true;
}
bool CoreIsKailleraPlaybackMode() { return true; }
int CoreGetKailleraNumPlayers() { return 2; }
bool CoreStartPlaybackSeek(int target, bool pause) { assert(!pause); seek = target; return true; }
bool CoreRollbackSaveFullStateInto(CoreRollbackState& state, unsigned char*, int, int record)
{
    ++saves;
    state.frame = record;
    return true;
}
bool CoreRollbackLoadGameState(const CoreRollbackState& state)
{
    assert(state.frame == 3);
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
    auto icon = sampler.stock(ram.data(),ram.size()*4,0);
    assert(icon[0]==0xffff && icon[15]==0xffff && !icon[8]);
    word(0x20024) = 0x100;
    assert(sampler.stock(ram.data(),ram.size()*4,0)[0]==0xf801);
    assert(sampler.stock(ram.data(),ram.size()*4,1)==StockIcon{});
    word(0x20024) = 0;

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

    Drill d;
    d.start = scan[2];
    d.handoff = scan[3];
    d.duration = 2;
    d.player = 1;
    d.opponent = 0;
    d.defense.di = DI::Smash;
    d.defense.direction = Direction::Left;
    assert(queue(&d));
    beginFile();
    frame(1);
    assert(seek == 3 && !overrideInput(values, 2));
    frame(3);
    assert(saves == 1 && status().attempt == 1);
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
    frame(3);
    assert(restores == 1 && status().attempt == 2);
    assert(overrideInput(values, 2) && values[0] == 103 && values[1] == 203);
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    frame(3);
    assert(restores == 1); // held button
    frame(3);
    frame(3);
    assert(restores == 2 && status().attempt == 3);
    retry();
    frame(3);
    assert(restores == 3 && n02::playbackGetCurrentFrame() == 3);
    word(0x40024) = 10;
    word(0x40040) = 0;
    pad = 0x10000000;
    assert(overrideInput(values, 2));
    word(0x40024) = 0x33;
    word(0x40040) = 4;
    frame(3);
    assert(status().menu == 0);
    pad = 0x01000000;
    assert(overrideInput(values, 2));
    frame(3);
    assert(status().defense.techs[0] == Tech::Random);
    pad = 0x80000000;
    assert(overrideInput(values, 2));
    word(0x40024) = 10;
    word(0x40040) = 0;
    frame(3);
    assert(status().menu == -1 && status().defense.techs[4] == Tech::Random && restores == 4);
    cancel();
    assert(!overrideInput(values, 2));
    endFile();
    assert(!tick && status().phase == Phase::Idle);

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
    n02::playbackBeginStream();
    assert(!queue(&d));
    n02::playbackStopStream();
    puts("KREC handoff and retry passed");
}
