#pragma once

#include <RMG-Core/Practice/Combo.hpp>

namespace KailleraExport::Combo
{
using namespace practice::combo;
struct Position
{
    practice::Fighter p, d;
    Detail body, victim;
    bool finalKO = false;

    bool won() const
    {
        return finalKO && d.present && d.stocks < 0 && d.action <= 3 &&
               p.present && p.stocks >= 0 && p.action > 9;
    }
};
struct Plan
{
    Move move;
    std::vector<uint32_t> pads; // through attack press, or empty to let an attack continue
    int drift; // horizontal stick after pressing A/B
    bool fast; // tap down on descent (independent of Z-cancelling)
    float pressure = 0; // predicted offstage or blast-zone finish, used only for choosing trials
    // Keep a little room for distinct timings. Links (such as a
    // regrab) also get their own continuation beam in an open search.
    enum Kind { Ordinary, Variation, Link } kind = Ordinary;
    bool driftOnHit = false; // release the stick after the press, then follow on contact
};

int startup(int character, Move m);
bool canStart(const Position&);
bool fastFallHelps(const Position&, const Arena&, int drift = 0);
uint32_t landingInput(const Position&, const Arena&, uint32_t pad);
constexpr bool landingAttack(int character, Move move)
{
    return (move == Fair && (character == 8 || character == 9)) ||
           (move == Dair && (character == 8 || character == 10));
}
int stageDistance(const Arena&, float x, float y);
int projectedDistance(const Position&, const Arena&, int* depth = nullptr);
bool possibleKO(const Position&, const Arena&);
std::vector<Plan> propose(const Position&, const std::vector<practice::Fighter>& target,
                          Move required, Move finish, int count, bool opening,
                          const Arena& arena = {}, int* projected = nullptr,
                          int limit = 3, bool practical = false);
}
