#pragma once

#include "EmulatorProxy.hpp"
#include "KrecParser.hpp"

namespace KailleraExport
{

void InitializePifReplay(const KrecData* krecData);
void ResetPifReplayFrameSync(void);
// Override just the next record in the local worker, including beyond EOF.
void SetPifReplayPads(int player, uint32_t pad, int opponent, uint32_t reply);
void SeekPifReplay(int record);
// input records the replay has read
int GetPifReplayFrameIndex(void);
bool IsPifReplayFinished(void);
void PifReplayCallback(struct pif* pifState);

} // namespace KailleraExport
