#pragma once

#include "ComboPlanner.hpp"

#include <tuple>

namespace KailleraExport::Combo
{
using namespace practice::combo;

enum class Difficulty { Easy, Medium, Hard, TAS };

// One observation is one demand on the player, not one hit. Keep an
// example frame for each reason so the viewer can explain its estimate.
struct Execution
{
    enum Factor
    {
        Reversal, Whip, Turn, Flick, RapidTap, Drift, Cancel, QuickCancel,
        TightLink, Switchback, Read, LateRead, Narrow, Vertical, Precision,
        Walk, Landing, Sensitive, Count
    };
    struct Evidence { int frame = 0, count = 0; };
    std::array<Evidence,Count> evidence{};

    void note(Factor what, int frame)
    {
        auto& item = evidence[what];
        if (!item.count++) item.frame = frame;
    }
    int times(Factor what) const { return evidence[what].count; }
    int effort() const;
    Difficulty level() const;
};

// Observe actions the game accepted. A jump button alone doesn't tell
// us whether a jump was spent, cancelled, held, or ignored in hitlag.
struct Motion
{
    Execution execution;
    int jump = -1;
    void observe(const Position& before, const Position& after, int frame);
};

// Add demands from the attacker track to the observed movement and
// any timing windows measured by the emulator.
// A prefix check can look one sample ahead to distinguish a held turn
// from a reversal. It never counts demands after the specified sample.
Execution controls(const Line& line, Execution cost = {}, int samples = maxLength);

// A direct KO or a KO against every tech is the exception to deferring
// risky returns, and only if no safer KO is visible at this difficulty.
struct RouteRank
{
    explicit RouteRank(const Route& route);
    int worst = Line::koScore(true);
    double average = 0;
    bool unconfirmed = false;
    bool allKO() const { return worst >= Line::koScore(false); }
    bool defer(bool hasSafeKO) const { return unconfirmed && (hasSafeKO || !allKO()); }

    auto priority(Difficulty level) const
    {
        return std::tuple{worst,average,-int(level)};
    }

    // For two performances of the same moves, prefer fewer demands on
    // the stick and timing within a grade. Break an exact tie in favor
    // of the practical worker, regardless of which worker finished first.
    auto recordingScore(const Execution& hardest, int frame, bool practical) const
    {
        return std::tuple{priority(hardest.level()),-hardest.effort(),-frame,practical};
    }
};

// Routes are the playable leaves in techChoices order, depth first.
// Check every fork, then mark its first different attacker input (if any).
bool coverage(Route& route,int minReaction);
void reaction(Execution& execution, int frames, int landing);

// The practice search budgets two samples for turning the stick. Keep
// the original command frames and allow the ROM to reject lost drift.
void prepareStick(std::vector<uint32_t>& pads);
uint32_t steer(const std::vector<Pads>& inputs, int at, uint32_t desired);

// Propose a more forgiving controller track for a known sequence.
// Its hits, DI, ending and difficulty must all be measured again.
std::vector<uint32_t> practiceInputs(const Line& line, int coast, int earlier);
// Try coasting instead of countersteering and attacking on the way
// down instead of spending another jump just before an aerial.
std::vector<std::vector<uint32_t>> aerialAlternatives(const Line& line);
// Simplify short excursions, releases and direction changes across any
// moves. Commands and all earlier tech decisions keep their timing.
std::vector<std::vector<uint32_t>> stickAlternatives(const Line& line, int shared);
// Trade some of the approach to the current attack for more drift
// before the next command. This changes timing and needs a full replay.
std::vector<uint32_t> extendDrift(const Line& line, int shared);
// Keep the shared reaction window fixed while making room to turn
// the stick before an aerial that starts during a tech chase.
std::vector<std::vector<uint32_t>> coastIntoAttack(const std::vector<uint32_t>& lead);
}
