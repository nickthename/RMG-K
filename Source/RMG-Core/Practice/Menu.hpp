#pragma once
#include "Model.hpp"
#include <algorithm>

namespace practice::menu
{
// The controller and overlay use the same row-major layout.
enum Row { Techs, DIType, DIDirection, DISpeed, FirstHit, ActOut, LoopLength, Music, Return };

struct Setting
{
    const char* name;
    int columns, count;
    const char* labels[16]{};

    std::string label(int index) const
    {
        if (labels[0]) return labels[index];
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
    {"Tech", 2, 8, {"Recorded","Random","Left","Right","In place","Miss","Forward","Backward"}},
    {"DI", 2, 5, {"Recorded","None","Smash","Slide","Random"}},
    {"Direction", 2, 7, {"Away","Toward","Left","Right","Up","Down","Random"}},
    {"DI speed", 3, 3, {"Fast","Medium","Slow"}},
    {"DI starts on hit", 5, 10},
    {"Act out", 2, 16, {"Recorded","Neutral","Jump","Neutral air","Up B","Down B","Fast fall",
        "Shield","Up tilt","Neutral B","Jab","Down tilt","Forward air","Back air","Up air","Down air"}},
    {"Loop length", 5, 30},
    {"Music", 2, 2, {"Off","On"}},
    {"Return to viewer", 0, 0}
};
static_assert(std::size(settings) == Return + 1);

inline int current(int row, const Defense& d, int duration, bool music)
{
    switch (row)
    {
    case Techs: return int(d.techs[0]);
    case DIType: return int(d.di);
    case DIDirection: return int(d.direction);
    case DISpeed: return d.strength;
    case FirstHit: return d.firstHit - 1;
    case ActOut: return int(d.escape);
    case LoopLength: return std::clamp(duration / 60 - 1, 0, settings[LoopLength].count - 1);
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
    case DISpeed: d.strength = index; break;
    case FirstHit: d.firstHit = index + 1; break;
    case ActOut: d.escape = Escape(index); break;
    case LoopLength: drill.duration = 60 * (index + 1); break;
    case Music: drill.music = index != 0; break;
    }
}
}
