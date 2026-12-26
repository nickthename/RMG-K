#include "ComboDifficulty.hpp"

#include <cstdlib>

namespace KailleraExport::Combo
{
namespace
{
int x(uint32_t pad) { return int8_t(pad >> 8); }
int y(uint32_t pad) { return int8_t(pad); }
int travel(uint32_t a, uint32_t b)
{
    const int dx = x(a)-x(b), dy = y(a)-y(b);
    return dx*dx+dy*dy;
}

bool opposed(uint32_t a, uint32_t b)
{
    return (x(a)*x(b) < 0 && std::abs(x(a)-x(b)) >= 108) ||
           (y(a)*y(b) < 0 && std::abs(y(a)-y(b)) >= 108);
}
}

void prepareStick(std::vector<uint32_t>& pads)
{
    // Leave the jump/attack itself intact. Let go of drift before the
    // next directional input instead of instantly crossing the gate.
    for (int i = 1; i < int(pads.size()); ++i)
    {
        if (!(pads[i] & 0xffff)) continue;
        for (int k = i-1; k >= std::max(0,i-2); --k)
        {
            if (pads[k] & (A|B|C|R)) break;
            if (travel(pads[k],pads[i]) > 90*90) pads[k] &= 0xffff0000;
        }
    }
}

uint32_t steer(const std::vector<Pads>& inputs, int at, uint32_t desired)
{
    for (int k = at-1; k >= std::max(0,at-2); --k)
        if (travel(inputs[k].player,desired) > 90*90) return desired & 0xffff0000;
    return desired;
}

void Motion::observe(const Position& before, const Position& after, int frame)
{
    const auto& p = after.p;
    if (!p.air) jump = -1;
    else if (before.p.air && after.body.jumps < before.body.jumps) jump = frame;
    const Move move = action(p.action);
    // A little walk into a tilt or acting straight out of a landing
    // is ordinary on its own. Look for repeated transitions rather
    // than penalizing long combos or many hits automatically.
    if (before.p.action >= 0x0b && before.p.action <= 0x0d &&
        std::abs(before.body.x) >= 30 && std::abs(before.body.x) <= 55 &&
        ((move >= Jab && move <= DSmash) || move == Grab))
        execution.note(Execution::Walk,frame);
    if (before.p.action == 0x1f && before.body.animation >= 0 && before.body.animation < 5 &&
        (move != Other || p.action == 0x14 || p.action == 0x0f))
        execution.note(Execution::Landing,frame);
    if (p.action != before.p.action && move >= Nair && move <= Dair)
    {
        if (jump >= 0 && (p.character == 6 || p.character == 11))
            execution.note(frame-jump <= 2 ? Execution::QuickCancel : Execution::Cancel,frame);
        else if (before.p.air && std::abs(before.body.vx) > 12)
            execution.note(Execution::Drift,frame);
    }
    // The jump animation can end naturally before an attack. Attacking
    // out of a normal fall no longer cancels the jump.
    if (p.action != 0x18 && p.action != 0x19) jump = -1;
}

Execution controls(const Line& line, Execution cost)
{
    using E = Execution;
    int lastTurn = -10, lastFlick = -10;
    int lastDirection = -10, lastCross = -10;
    uint32_t direction = 0;
    constexpr uint32_t buttons[]{A,B,C,R,Z};
    int lastPress[]{-10,-10,-10,-10,-10};
    uint32_t prev = 0, prior = 0;
    int frame = 0;
    for (auto pair : line.inputs)
    {
        ++frame;
        const auto pad = pair.player;
        // The joystick has a radius of 80. A single direction press
        // from neutral is ordinary. Crossing most of the gate in one
        // sample (including down to up) or snapping back is different.
        // Remember the last deflection through neutral frames. Two
        // full sweeps in quick succession are hard even with enough
        // time for the stick to pass through center on each sweep.
        const int elapsed = frame-lastDirection;
        const bool cross = elapsed <= 4 && opposed(direction,pad);
        if (opposed(prev,pad)) cost.note(E::Reversal,frame);
        else if (travel(prev,pad) >= 98*98 || (cross && elapsed == 2))
        {
            if (frame-lastTurn <= 2) cost.note(E::Whip,frame);
            else cost.note(E::Turn,frame);
            lastTurn = frame;
        }
        else if (cross && frame-lastCross <= 7)
            cost.note(E::Switchback,frame);
        else if (cross && elapsed == 3 && y(direction)*y(pad) < 0 && (pad & A))
            cost.note(E::Vertical,frame);
        else if (frame > 2 && travel(prev,pad) >= 68*68 && travel(prior,prev) >= 68*68 &&
                 travel(prior,pad) < 30*30 && travel(0,prior) >= 58*58)
        {
            // Drifting, centering for a single attack, then immediately
            // resuming drift. Don't charge a normal tap from neutral.
            if (frame-lastFlick <= 3) cost.note(E::Whip,frame);
            else cost.note(E::Flick,frame-1);
            lastFlick = frame;
        }
        if (cross) lastCross = frame;
        if (travel(0,pad) >= 50*50)
        {
            lastDirection = frame;
            direction = pad;
        }
        // A and R can use different fingers. Count re-presses of the
        // *same* button, never a chord, a hold or a one-frame release.
        for (size_t i = 0; i < std::size(buttons); ++i)
        {
            if (!(pad & ~prev & buttons[i])) continue;
            if (frame-lastPress[i] < 4) cost.note(E::RapidTap,frame);
            lastPress[i] = frame;
        }
        prior = prev;
        prev = pad;
    }
    return cost;
}

int decisionFrame(const std::array<const Line*,4>& branches)
{
    // A finished branch stops placing constraints on the controller.
    // Compare the others even if the shortest branch has already ended.
    const Line* longest = branches.front();
    for (const auto* branch : branches)
        if (branch->inputs.size() > longest->inputs.size()) longest = branch;
    for (size_t i = 0; i < longest->inputs.size(); ++i)
        for (const auto* branch : branches)
            if (i < branch->inputs.size() && branch->inputs[i].player != longest->inputs[i].player)
                return int(i)+1;
    return 0;
}

void reaction(Execution& e,int frames,int landing)
{
    // The first different input matters. A shared movement can buy
    // substantially more time than the requested minimum reaction.
    if (frames < 10) e.note(Execution::Read,landing+frames+1);
    else if (frames < 15) e.note(Execution::LateRead,landing+frames+1);
}

int Execution::effort() const
{
    // Heuristic for a 60 Hz controller. Ordinary transitions contribute
    // one point each, two-frame windows two, a strict link five. Cap the
    // ordinary actions so a long routine alone never implies TAS.
    return 12*(times(Reversal)+times(Whip)+times(Read)) +
           5*(times(TightLink)+times(Precision)+times(QuickCancel)+times(LateRead)+times(Switchback)) +
           4*times(Turn) + 3*times(Cancel) +
           2*(times(Flick)+times(RapidTap)+times(Narrow)+times(Vertical)+times(Sensitive)) +
           std::min(5,times(Drift)+times(Walk)+times(Landing));
}

Difficulty Execution::level() const
{
    // A single exact link or instant double-jump cancel can be learned.
    // Repeated ones are a different proposition on an analog controller.
    const int score = effort();
    if (times(Reversal) || times(Whip) || times(Read) || times(TightLink)+times(Precision) >= 2 ||
        times(QuickCancel) >= 2 || score >= 15) return Difficulty::TAS;
    if (score >= 5 || times(Turn)) return Difficulty::Hard;
    return score >= 2 ? Difficulty::Medium : Difficulty::Easy;
}
}
