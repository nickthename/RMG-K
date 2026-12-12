#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>

namespace rmgk::timing
{
// Both optional waits share one present deadline. At the pad wait we still
// owe the controller read and any deferred save. At the remote wait those
// have already run, so only the work after the input decision remains.
class RollbackFrameBudget
{
    using Duration = std::chrono::steady_clock::duration;

    struct History
    {
        std::array<Duration, 16> samples{};
        std::size_t next = 0;
        std::size_t count = 0;

        void record(Duration cost)
        {
            samples[next] = cost;
            next = (next + 1) % samples.size();
            count = std::min(count + 1, samples.size());
        }

        Duration worst() const
        {
            return *std::max_element(samples.begin(), samples.end());
        }
    };

    History readAndSave;
    History frameWork;
    std::array<History, 8> workByDepth; // 7 or more re-simulated frames share the last bucket

public:
    void record(Duration inputCost, Duration work, int depth)
    {
        readAndSave.record(inputCost);
        frameWork.record(work);
        if (depth >= 0)
            workByDepth[std::min<std::size_t>(depth, workByDepth.size() - 1)].record(work);
    }

    bool ready() const
    {
        return frameWork.count == frameWork.samples.size();
    }

    Duration remoteReserve() const
    {
        using namespace std::chrono;
        return std::max<Duration>(milliseconds{4}, frameWork.worst() + milliseconds{1});
    }

    Duration padReserve(int depth) const
    {
        using namespace std::chrono;
        // A slow read or copy can precede any rollback depth. Keep its
        // history independent so a newer cost reaches every depth right away.
        const auto beforeDecision = readAndSave.worst();
        // Use a deeper rollback until we have four samples at this depth.
        for (auto bucket = std::clamp(depth, 0, int(workByDepth.size()) - 1);
             bucket < int(workByDepth.size()); ++bucket)
        {
            const History& history = workByDepth[bucket];
            if (history.count >= 4)
                return beforeDecision + std::max<Duration>(microseconds{2500}, history.worst() + milliseconds{2});
        }
        return beforeDecision + remoteReserve();
    }
};
}
