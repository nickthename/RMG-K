#include "ComboDifficulty.hpp"

#include <cmath>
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

std::vector<uint32_t> practiceInputs(const Line& line, int coast, int earlier)
{
    std::vector<uint32_t> pads;
    for (const auto& input : line.inputs) pads.push_back(input.player);
    const int length = int(pads.size());
    const auto pressed = [&](int i, uint32_t buttons) {
        return pads[i] & ~(i ? pads[i-1] : 0u) & buttons;
    };
    // A one-frame double-jump cancel is often just the planner's first
    // choice. Try starting the jump earlier, keeping the attack on its
    // original beat. Never move it through another button press.
    if (earlier > 0)
        for (int i = earlier+1; i+1 < length; ++i)
        {
            if (!pressed(i,C) || (pads[i] & (A|B|R)) ||
                !(pressed(i+1,A) || (i+2 < length && pressed(i+2,A)))) continue;
            const int start = i-earlier;
            if (std::any_of(pads.begin()+start-1,pads.begin()+i,
                [](uint32_t pad){ return pad & (A|B|R|C); })) continue;
            pads[start] = pads[i];
            for (int k = start+1; k <= i; ++k) pads[k] = pads[i] & 0xffff;
        }
    // Let the stick settle for the press, then give it time to return.
    // Preserve button edges and hold directions, including neutral air.
    std::vector<bool> keep(pads.size());
    for (int i = 0; i < length; ++i)
    {
        keep[i] = keep[i] || pressed(i,A|B|C|R);
        if (i+1 < length && pressed(i,A) && !(pads[i+1] & (A|B|C|R)) &&
            travel(pads[i],pads[i+1]) >= 68*68)
        {
            pads[i+1] = (pads[i+1] & 0xffff0000) | (pads[i] & 0xffff);
            keep[i+1] = true;
        }
    }
    for (int i = 1; i < length; ++i)
    {
        if (!(pads[i] & 0xffff)) continue;
        for (int k = i-1; k >= std::max(0,i-coast); --k)
        {
            if (travel(pads[k],pads[i]) <= 90*90) continue;
            // A quarter turn into an up air needs less time than a
            // full throw across the gate for a reverse back air.
            if (!opposed(pads[k],pads[i]) && i-k > 2) continue;
            if (!keep[k]) pads[k] &= 0xffff0000;
            else
            {
                if (!keep[i]) pads[i] &= 0xffff0000;
                break;
            }
        }
    }
    return pads;
}

std::vector<std::vector<uint32_t>> aerialAlternatives(const Line& line)
{
    // Work backwards from actual aerial hits. A short burst against
    // the drift often serves only to brake. Keep the stick direction
    // on every attack, including back airs and up airs.
    struct Edit { int from, end; uint32_t mask; };
    std::vector<Edit> edits;
    auto pad = [&](int i) { return line.inputs[i].player; };
    int previous = 0;
    for (const auto& hit : line.hits)
    {
        const int start = previous;
        previous = hit.frame;
        if (!hit.newMove || hit.move < Nair || hit.move > Dair || hit.frame <= start) continue;
        int press = hit.frame-1;
        while (press >= start && !(pad(press) & A)) --press;
        if (press < start) continue;
        for (int i = press-1; i >= std::max(start,press-6); --i)
        {
            if (pad(i) & (A|B|R)) break;
            if ((pad(i) & C) && (!i || !(pad(i-1) & C)))
            {
                edits.push_back({i,press,C});
                break;
            }
        }
        for (int i = std::max(1,start); i < press; ++i)
        {
            if ((pad(i-1) | pad(i)) & (A|B|R) || y(pad(i)) || !opposed(pad(i-1),pad(i))) continue;
            int end = i+1;
            while (end < press && x(pad(i))*x(pad(end)) > 0 && !y(pad(end)) &&
                   !(pad(end) & (A|B|R))) ++end;
            // Delay a sustained direction change. Release entirely on
            // short corrections that end before or at the next attack.
            edits.push_back({i,end-i > 8 ? i+3 : end,0xff00});
            i = end-1;
        }
    }
    std::vector<std::vector<uint32_t>> options;
    if (edits.empty()) return options;
    auto propose = [&](int coast, const Edit* only) {
        auto pads = practiceInputs(line,coast,0);
        for (const auto& edit : edits)
            if (!only || only == &edit)
                for (int i = edit.from; i < edit.end; ++i) pads[i] &= ~edit.mask;
        if (std::find(options.begin(),options.end(),pads) == options.end())
            options.push_back(std::move(pads));
    };
    for (int coast : {4,2})
    {
        propose(coast,nullptr);
        // A later jump can be essential even if an earlier one isn't.
        if (edits.size() > 1)
            for (const auto& edit : edits) propose(coast,&edit);
    }
    return options;
}

std::vector<std::vector<uint32_t>> stickAlternatives(const Line& line, int shared)
{
    using Track = std::vector<uint32_t>;
    std::vector<Track> options;
    Track base;
    for (const auto& input : line.inputs) base.push_back(input.player);
    const int length = int(base.size());
    const int end = line.hits.empty() ? length : std::min(length,line.hits.back().frame);
    if (shared < 0 || shared >= end) return options;
    auto propose = [&](Track& pads) {
        if (!std::equal(pads.begin(),pads.begin()+end,base.begin()) &&
            std::find(options.begin(),options.end(),pads) == options.end())
            options.push_back(pads);
    };
    const auto buttons = A|B|R|C|Z;
    auto press = [&](int i) { return base[i] & ~(i ? base[i-1] : 0u) & buttons; };
    auto set = [](uint32_t& pad,uint32_t direction) {
        pad = (pad & 0xffff0000u) | (direction & 0xffffu);
    };

    // A brief excursion with no new command often only corrects speed.
    // Try a steady hold or coast. Work on the trajectory, irrespective
    // of the fighter, the move, or which axis was used to brake.
    Track steady = base, coast = base;
    for (int i = shared+1; i < end; ++i)
    {
        if (travel(base[i-1],base[i]) < 68*68 || press(i)) continue;
        int j = i+1;
        while (j < end && j-i <= 4 && !press(j) && !travel(base[i],base[j])) ++j;
        if (j >= end || j-i > 4 || travel(base[i-1],base[j]) > 32*32) continue;
        for (int at = i; at < j; ++at)
        {
            set(steady[at],base[i-1]);
            set(coast[at],0);
        }
        i = j-1;
    }
    // A command at center between strong deflections can be easier
    // with time to let go and to resume steering. Do not erase a
    // different turn, or a second attack that needs its own direction.
    std::vector<int> centered;
    for (int i = shared+1; i < end; ++i)
    {
        if (!press(i) || (base[i] & 0xffff)) continue;
        int left = i-1, right = i+1;
        while (left >= shared && !(base[left] & 0xffff)) --left;
        while (right < length && !(base[right] & 0xffff)) ++right;
        if (left < shared || right == length || right-left-1 >= 8 ||
            travel(0,base[left]) < 55*55 || travel(0,base[right]) < 55*55 ||
            travel(base[left],base[right]) > 45*45) continue;
        centered.push_back(i);
    }
    if (!centered.empty())
    {
        for (const auto& [before,after] : {std::pair{2,6}, {1,8}, {1,3}, {0,4}, {3,1}})
        {
            Track pads = base;
            for (int i : centered)
                for (int step : {-1,1})
                {
                    uint32_t direction = 0;
                    for (int k = 1; k <= (step < 0 ? before : after); ++k)
                    {
                        const int at = i+k*step;
                        if (at < shared || at >= length || (base[at] & (A|B|R))) break;
                        if (!(base[at] & 0xffff)) continue;
                        if (direction && travel(base[at],direction) > 45*45) break;
                        direction = base[at];
                        set(pads[at],0);
                    }
                }
            // Keep these changes independent. A second edit to a
            // correction can cost just enough drift to miss the hit.
            propose(pads);
        }
    }
    propose(steady);
    propose(coast);

    // Split a large turn on either side of the original change.
    // Give priority to whichever side contains an actual command.
    // The replay check decides whether lost acceleration matters.
    for (bool early : {true,false})
    {
        Track pads = base;
        for (int i = shared+1; i < end; ++i)
        {
            if (travel(base[i-1],base[i]) <= 90*90) continue;
            const int span = opposed(base[i-1],base[i]) ? 4 : 2;
            int left = i-1, right = i;
            for (int k = 0; k < span; ++k)
            {
                const bool canLeft = left >= shared && !press(left) && !travel(base[left],base[i-1]);
                const bool canRight = right < end && !press(right) && !travel(base[right],base[i]);
                if (!canLeft && !canRight) break;
                if (canLeft && (early || !canRight)) set(pads[left--],0);
                else set(pads[right++],0);
            }
        }
        propose(pads);
    }
    return options;
}

std::vector<uint32_t> extendDrift(const Line& line, int shared)
{
    if (line.hits.size() < 2 || shared < 0) return {};
    const int end = std::min(int(line.inputs.size()),line.hits.back().frame);
    const auto pad = [&](int i){ return line.inputs[i].player; };
    const auto pressed = [&](int i){ return pad(i) & ~(i ? pad(i-1) : 0u) & (A|B|C|R|Z); };
    for (int i = shared+2; i < end; ++i)
    {
        const auto drift = pad(i-1);
        if (!(pressed(i) & (A|B|R)) || travel(drift,pad(i)) <= 90*90) continue;
        // Leave a held jump alone, but never take the stick away
        // from the jump press or another command to make room.
        const int coast = opposed(drift,pad(i)) ? 4 : 2;
        if (i-coast < shared) continue;
        int from = i;
        while (from > i-coast && !pressed(from-1) && travel(drift,pad(from-1)) <= 32*32) --from;
        if (from != i-coast) continue;

        // Releasing early can still land this hit but leave us short
        // of the next one. If we resume the same drift, try holding it
        // a little longer before taking off or starting the next attack.
        int next = i+1;
        while (next < end && !(pressed(next) & (A|B|C|R))) ++next;
        if (next == end || next < i+4 || (pad(next-1) & 0xffff0000u) ||
            travel(drift,pad(next-1)) > 32*32 || travel(drift,pad(next-2)) > 32*32) continue;
        const int extra = 2*coast;
        if (int(line.inputs.size())+extra > maxLength) continue;
        std::vector<uint32_t> result;
        for (const auto& input : line.inputs) result.push_back(input.player);
        for (int k = from; k < i; ++k) result[k] &= 0xffff0000u;
        result.insert(result.begin()+next,extra,pad(next-1));
        return result;
    }
    return {};
}

std::vector<std::vector<uint32_t>> coastIntoAttack(const std::vector<uint32_t>& lead)
{
    std::vector<std::vector<uint32_t>> options;
    const int end = int(lead.size());
    int press = end-1;
    while (press > 0 && !(lead[press] & (A|B|C|R))) --press;
    if (press <= 0 || !(lead[press] & A) || !opposed(lead[press-1],lead[press])) return options;

    // When the jump needs all of its drift, releasing early to make
    // the attack on time can miss a roll. Carry the drift one frame
    // past jump release and delay the attack instead. Preserve the
    // jump button even when centering the stick on the way into it.
    const auto drift = lead[press-1] & 0xffff;
    for (int gap : {3,2})
    {
        const int at = press+1+gap;
        if (at >= end) continue;
        auto pads = lead;
        for (int i = 2; i < press; ++i)
            if (!(pads[i-1] & 0xffff) && !(pads[i-2] & (A|B|C|R)) && opposed(pads[i-2],pads[i]))
                pads[i-2] &= 0xffff0000;
        std::fill(pads.begin()+press,pads.end(),0);
        pads[press] = drift;
        pads[at] = lead[press];
        options.push_back(pads);
        if (at+3 < end)
        {
            std::fill(pads.begin()+at+3,pads.end(),drift);
            options.push_back(std::move(pads));
        }
    }
    return options;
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
        // Attacking well into a double jump doesn't demand the rapid
        // two-button motion of a DJC. Its actual timing is tested below.
        if (jump >= 0 && frame-jump <= 6 && (p.character == 6 || p.character == 11))
            execution.note(frame-jump <= 2 ? Execution::QuickCancel : Execution::Cancel,frame);
        else if (before.p.air && std::abs(before.body.vx) > 12)
            execution.note(Execution::Drift,frame);
    }
    // The jump animation can end naturally before an attack. Attacking
    // out of a normal fall no longer cancels the jump.
    if (p.action != 0x18 && p.action != 0x19) jump = -1;
}

Execution controls(const Line& line, Execution cost, int samples)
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
        if (frame >= samples) break;
        ++frame;
        const auto pad = pair.player;
        // The joystick has a radius of 80. A single direction press
        // from neutral is ordinary. Crossing most of the gate in one
        // sample (including down to up) or snapping back is different.
        // Remember the last deflection through neutral frames. Two
        // full sweeps in quick succession are hard even with enough
        // time for the stick to pass through center on each sweep.
        const int elapsed = frame-lastDirection;
        // A fast release can overshoot center. Crossing zero on
        // either axis is common when moving along the rim too. Only
        // count a reversal between two committed positions on that
        // axis. A large movement from rest is a tap, not a turn.
        auto across = [](int a,int b) {
            return (a <= -55 && b >= 55) || (a >= 55 && b <= -55);
        };
        auto reverses = [&](uint32_t a) {
            return across(x(a),x(pad)) || across(y(a),y(pad));
        };
        const bool cross = elapsed <= 4 && reverses(direction);
        const bool turn = travel(0,prev) >= 55*55 && travel(0,pad) >= 55*55 && travel(prev,pad) >= 98*98;
        // Players occasionally cross in one poll while a button stays
        // down. That is one continuous gesture when both directions
        // are held. A new command on the crossing or an immediate
        // correction requires the thumb and button to line up exactly.
        const bool reversal = reverses(prev);
        const bool heldTurn = reversal && frame > 2 && frame < int(line.inputs.size()) &&
            !(pad & ~prev & (A|B|C|R|Z)) && travel(prior,prev) <= 35*35 &&
            travel(pad,line.inputs[frame].player) <= 35*35;
        if (reversal && !heldTurn) cost.note(E::Reversal,frame);
        else if (turn || (cross && elapsed == 2))
        {
            if (frame-lastTurn <= 2) cost.note(E::Whip,frame);
            // One neutral sample between two fast sweeps must cost
            // at least as much as allowing two samples to cross.
            else if (cross && frame-lastCross <= 7) cost.note(E::Switchback,frame);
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

RouteRank::RouteRank(const Route& route)
{
    // The weakest response determines placement. Break ties by giving
    // each choice equal weight at its own fork. Splitting one roll into
    // four movies shouldn't make that roll count four times as much.
    for (const auto& branch : route)
    {
        worst = std::min(worst,branch.placement());
        average += std::ldexp(double(branch.placement()),-2*int(branch.chases.size()));
        unconfirmed |= branch.returnUnconfirmed();
    }
}

namespace
{
using Iter = Route::iterator;

int decisionFrame(Iter first, Iter end)
{
    // A finished branch stops placing constraints on the controller.
    // Compare the others even if the shortest branch has already ended.
    const auto longest = std::max_element(first,end,[](const Line& a,const Line& b){
        return a.inputs.size() < b.inputs.size();
    });
    for (size_t i = 0; i < longest->inputs.size(); ++i)
        for (auto it = first; it != end; ++it)
            if (i < it->inputs.size() && it->inputs[i].player != longest->inputs[i].player)
                return int(i)+1;
    return 0;
}

bool checkFork(Iter first, Iter end, size_t depth, int minReaction)
{
    if (end-first == 1) return first->chases.size() == depth;
    if (end-first < 4 || first->chases.size() <= depth) return false;
    const auto& landing = first->chases[depth];
    const int decision = decisionFrame(first,end);
    if (decision && decision <= landing.frame+minReaction) return false;

    auto it = first;
    for (auto choice : techChoices)
    {
        auto begin = it;
        while (it != end && it->response(depth) == choice)
        {
            auto& event = it->chases[depth];
            if (event.frame != landing.frame || event.conditional != landing.conditional) return false;
            event.decision = decision;
            ++it;
        }
        if (it == begin || !checkFork(begin,it,depth+1,minReaction)) return false;
    }
    return it == end;
}
}

bool coverage(Route& route, int minReaction)
{
    return checkFork(route.begin(),route.end(),0,minReaction);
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
           4*times(Turn) + 2*times(Cancel) +
           2*(times(Flick)+times(RapidTap)+times(Narrow)+times(Vertical)+times(Sensitive)) +
           std::min(2,times(Drift)+times(Walk)+times(Landing));
}

Difficulty Execution::level() const
{
    // A single exact link or instant double-jump cancel can be learned.
    // Repeated ones are a different proposition on an analog controller.
    const int score = effort();
    if (times(Reversal) || times(Whip) || times(Read) || times(TightLink)+times(Precision) >= 2 ||
        times(QuickCancel) >= 2 || score >= 15) return Difficulty::TAS;
    if (score >= 5 || times(Turn) || times(Flick)) return Difficulty::Hard;
    return score >= 2 ? Difficulty::Medium : Difficulty::Easy;
}
}
