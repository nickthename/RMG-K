// Headless smoke test for capture and repeated restore at the VI boundary.
#define M64P_CORE_PROTOTYPES
#include "m64p_frontend.h"
#include <cassert>
#include <cstdio>
#include <vector>

extern "C" void set_replay_boundary_callback(void (*)(const uint32_t*, size_t));

namespace
{
std::vector<unsigned char> snapshot(17 << 20);
m64p_rollback_state state{};
int frames = 0;
uint32_t first[10];

void boundary(const uint32_t* mem, size_t bytes)
{
    ++frames;
    assert(bytes >= 4194304);
    const auto counter = mem[0x1000 / 4];
    if (frames <= 9) first[frames] = counter;
    else assert(counter == first[4 + (frames - 10) % 6]);
    if (frames == 3)
    {
        state.buffer = snapshot.data();
        state.len = snapshot.size();
        state.frame = frames;
        state.checksum = 0x46554c4c; // FULL
        assert(CoreDoCommand(M64CMD_ROLLBACK_SAVE_STATE, 0, &state) == M64ERR_SUCCESS);
        assert(state.len > 0);
    }
    if (frames == 9 || frames == 15)
    {
        assert(CoreDoCommand(M64CMD_ROLLBACK_LOAD_STATE, 0, &state) == M64ERR_SUCCESS);
        assert(mem[0x1000 / 4] == first[3]);
        // Replay the same interval with hidden display tasks, then with
        // normal output. Both passes must reach the same VI boundaries.
        const int flags = frames == 9 ? M64FRAME_OUTPUT_INPUT | M64FRAME_OUTPUT_SKIP_DLIST
                                      : int(M64FRAME_OUTPUT_ALL);
        assert(CoreDoCommand(M64CMD_FRAME_OUTPUT_SET, flags, nullptr) == M64ERR_SUCCESS);
    }
    if (frames == 21) CoreDoCommand(M64CMD_STOP, 0, nullptr);
}
}

int main(int argc, char** argv)
{
    assert(argc == 2);
    assert(CoreStartup(0x020106, ".", argv[1], nullptr, nullptr, nullptr, nullptr) == M64ERR_SUCCESS);
    std::vector<unsigned char> rom(1 << 20);
    auto word = [&](int i, uint32_t value) {
        for (int j = 0; j < 4; ++j) rom[i+j] = value >> (24-8*j);
    };
    word(0, 0x80371240);
    word(8, 0x80000400);
    rom[0x3e] = 'E';
    // Original small test program. Set VI_V_SYNC, then increment a counter in RDRAM.
    word(0x40, 0x3c08a440);
    word(0x44, 0x34090410);
    word(0x48, 0xad090018);
    word(0x4c, 0x3c0aa000);
    word(0x50, 0x240b0000);
    word(0x54, 0x256b0001);
    word(0x58, 0x1000fffe);
    word(0x5c, 0xad4b1000);
    assert(CoreDoCommand(M64CMD_ROM_OPEN, rom.size(), rom.data()) == M64ERR_SUCCESS);
    assert(CoreDetachPlugin(M64PLUGIN_RSP) == M64ERR_SUCCESS); // use dummy RSP
    set_replay_boundary_callback(boundary);
    assert(CoreDoCommand(M64CMD_EXECUTE, 0, nullptr) == M64ERR_SUCCESS);
    set_replay_boundary_callback(nullptr);
    assert(frames >= 21 && first[3] > 0 && first[9] > first[3]);
    CoreDoCommand(M64CMD_ROM_CLOSE, 0, nullptr);
    CoreShutdown();
    puts("Checkpoint restore passed");
}
