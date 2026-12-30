#pragma once
#include "Model.hpp"
namespace rmgk::replay::smash64 { enum class RomVariant : std::uint8_t; }

namespace practice
{
struct ComboSprites;
namespace combo { struct Detail; struct Arena; }
rmgk::replay::smash64::RomVariant identify(std::string md5);
using StockIcon = std::array<uint16_t,80>;
struct Sampler
{
    rmgk::replay::smash64::RomVariant variant{};
    int game = 0, number = 0;
    bool inGame = false;
    StockIcon stock(const uint32_t* words, size_t bytes, int port) const;
    combo::Detail inspect(const uint32_t* words, size_t bytes, int port) const;
    combo::Arena arena(const uint32_t* words, size_t bytes) const;
    Frame sample(const uint32_t* words, size_t bytes, int record);
};

enum class Phase { Idle, Waiting, Scanning, Seeking, Playing, Done, Error };
struct Status
{
    Phase phase = Phase::Idle;
    int attempt = 0, elapsed = 0;
    std::string message;
    int menu = -1, duration = 0;
    Defense defense{};
    bool leave = false;
    bool music = false;
    bool playlist = false, next = false;
    int picker = -1; // tentative option, -1 on the main settings list
    std::shared_ptr<const combo::Lesson> lesson{};
    int selected = 0, count = 0;
    bool watching = false;
    int slowdown = 1, demoFrame = 0, demoLength = 0;
    uint32_t playerPad = 0, opponentPad = 0;
    int comboHits = 0, comboX = 0, player = 0;
    std::shared_ptr<const ComboSprites> sprites{};
};

// UI thread. Queue only after playbackLoad, before the first state-machine tick.
// A null drill requests a scan. The published scan is transferred once.
bool queue(const Drill* drill);
void cancel();
void retry();
Status status();
Timeline takeScan();

#ifdef CORE_INTERNAL
// Wake a menu blocked on the emulation thread when the frontend stops.
void requestStop();

// Emulation thread only.
void beginFile();
void endFile();
bool overrideInput(uint32_t* values, int players);
#endif
}
