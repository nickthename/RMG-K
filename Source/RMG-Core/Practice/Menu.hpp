#pragma once
#include "Model.hpp"
#include <algorithm>

namespace practice::menu
{
// The controller and overlay use the same row-major layout.
enum Row { Techs, DIType, DIDirection, FirstHit, Playback, ActOut, LoopLength, Music, Return, Combo };

struct Setting
{
    const char* name;
    int columns, count;
    const char* labels[16]{};
    const char* lastLabel = nullptr;
    int offset = 0;

    std::string label(int index) const
    {
        if (labels[0]) return labels[index + offset];
        if (lastLabel && index == count - 1) return lastLabel;
        return std::to_string(index + 1);
    }

    int move(int index, int dx, int dy) const
    {
        // Wrap within the current row or column, skipping empty cells.
        if (dy && count > columns)
        {
            const int col = index % columns;
            const int height = 1 + (count - 1 - col) / columns;
            return col + ((index / columns + dy + height) % height) * columns;
        }
        const int first = index / columns * columns;
        const int width = std::min(columns, count - first);
        return first + (index - first + dx + dy + width) % width;
    }
};

inline constexpr Setting settings[] = {
    {"Tech", 2, 8, {"Recorded","Random","Left","Right","In place","Miss","Forward","Backward","As found"}},
    {"DI strength", 2, 7, {"Recorded","None","Low","Medium","High","Max","Random","As found"}},
    {"Direction", 2, 7, {"Away","Toward","Left","Right","Up","Down","Random"}},
    {"DI starts on hit", 5, 10},
    {"Opponent playback", 2, 2, {"Off","On"}},
    {"Act out", 2, 16, {"Recorded","Neutral","Jump","Neutral air","Up B","Down B","Fast fall",
        "Shield","Up tilt","Neutral B","Jab","Down tilt","Forward air","Back air","Up air","Down air"}},
    {"Loop length", 5, 31, {}, "Manual"},
    {"Music", 2, 2, {"Off","On"}},
    {"Return to viewer", 0, 0}
};
static_assert(std::size(settings) == Return + 1);

inline Setting setting(int row, const Defense& d, bool lesson = false)
{
    auto grid = settings[row];
    if (lesson && (row == Techs || row == DIType)) ++grid.count;
    // Without playback the default is Neutral. Omit Recorded from both
    // the picker and cycling, but remember it if playback is turned back on.
    if (row == ActOut && !d.playback)
    {
        grid.offset = int(Escape::Neutral);
        grid.count -= grid.offset;
    }
    return grid;
}

inline bool enabled(int row, const Defense& d)
{
    if (row == DIDirection || row == FirstHit) return d.di != DI::Recorded && d.di != DI::None && d.di != DI::AsFound;
    return true;
}

inline int current(int row, const Defense& d, int duration, bool music)
{
    switch (row)
    {
    case Techs: return int(d.techs[0]);
    case DIType: return int(d.di);
    case DIDirection: return int(d.direction);
    case Playback: return int(d.playback);
    case FirstHit: return d.firstHit - 1;
    case ActOut: return std::max(0, int(d.escape) - setting(row, d).offset);
    case LoopLength: return duration ? std::clamp(duration / 60 - 1, 0, 29) : 30;
    case Music: return int(music);
    default: return -1;
    }
}

inline void select(Drill& drill, int row, int index)
{
    auto& d = drill.defense;
    switch (row)
    {
    case Techs: d.techs.fill(Tech(index)); break;
    case DIType: d.di = DI(index); break;
    case DIDirection: d.direction = Direction(index); break;
    case Playback: d.playback = index != 0; break;
    case FirstHit: d.firstHit = index + 1; break;
    case ActOut: d.escape = Escape(index + setting(row, d).offset); break;
    case LoopLength: drill.duration = index == 30 ? 0 : 60 * (index + 1); break;
    case Music: drill.music = index != 0; break;
    }
}
}
