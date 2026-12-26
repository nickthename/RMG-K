#pragma once

#include <RMG-Core/Practice/Combo.hpp>

namespace KailleraExport::Combo
{
using namespace practice::combo;
struct Position
{
    practice::Fighter p, d;
    Detail body, victim;
};
struct Plan
{
    Move move;
    std::vector<uint32_t> pads; // through attack press, or empty to let an attack continue
    int drift; // horizontal stick after pressing A/B
    bool fast; // tap down on descent (independent of Z-cancelling)
};

int startup(int character, Move m);
bool canStart(const Position&);
bool possibleKO(const Position&, const Arena&);
std::vector<Plan> propose(const Position&, const std::vector<practice::Fighter>& target,
                          Move required, Move finish, int count, bool opening,
                          const Arena& arena = {}, int* projected = nullptr,
                          int limit = 3, bool practical = false);
}
