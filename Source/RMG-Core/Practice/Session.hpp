#pragma once
#include "Model.hpp"

namespace practice
{
enum class Phase { Idle, Waiting, Scanning, Seeking, Playing, Done, Error };
struct Status
{
    Phase phase = Phase::Idle;
    int attempt = 0, elapsed = 0;
    std::string message;
};

// UI thread. Queue only after playbackLoad, before the first state-machine tick.
// A null drill requests a scan. The published scan is transferred once.
bool queue(const Drill* drill);
void cancel();
void retry();
Status status();
Timeline takeScan();

#ifdef CORE_INTERNAL
// Emulation thread only.
void beginFile();
void endFile();
bool overrideInput(uint32_t* values, int players);
#endif
}
