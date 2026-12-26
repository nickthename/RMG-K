#include "Model.hpp"
#include "../Library.hpp"

#include <algorithm>


namespace practice
{
bool tech(int a) { return a == 0x49 || a == 0x4a || a == 0x51; }
bool missed(int a) { return a == 0x43 || a == 0x44; }

static Response reaction(const Fighter& f)
{
    if (missed(f.action)) return Response::Miss;
    if (f.action == 0x51) return Response::InPlace;
    if (!tech(f.action)) return Response::Any;
    // TechF/B are relative to facing. Report stage left/right to match LabRat.
    return (f.action == 0x49) == (f.facing > 0) ? Response::Right : Response::Left;
}

static bool attack(int a)
{
    return (a >= 0xbe && a <= 0xd5) || (a >= 0xa9 && a <= 0xaa) ||
           (a >= 0x4f && a <= 0x50) || (a >= 0x5c && a <= 0x5f) || a >= 0xdc;
}

static bool validPorts(int a, int b)
{
    return a >= 0 && a < 4 && b >= 0 && b < 4 && a != b;
}

static bool missedChase(const Timeline& frames, size_t i, const Query& q)
{
    constexpr int grace = 8;
    const auto& start = frames[i];
    int recovery = start.ports[q.opponent].action;
    bool canGetUp = missed(recovery);
    int freeFrames = 0;
    for (int n = 1; n <= maxTechChaseFrames && i+n < frames.size(); ++n)
    {
        const auto& frame = frames[i+n];
        if (frame.game != start.game || frame.number != start.number + n) return false;
        for (int port : {q.player, q.opponent})
        {
            const auto& f = frame.ports[port];
            if (!f.present || f.stocks != start.ports[port].stocks || f.action <= 9) return false;
        }

        // A fresh hit still counts after the combo counter resets. Capture
        // states include command grabs and exclude an empty grab animation.
        const auto& before = frames[i+n-1].ports[q.opponent];
        const auto& o = frame.ports[q.opponent];
        if (o.damage > before.damage || o.hits > before.hits ||
            (o.action >= 0xab && o.action <= 0xbc)) return false;

        if (o.action == recovery) continue;
        // Follow an immediate stand, roll or get-up attack out of a missed
        // tech. Staying prone consumes the same short window as neutral.
        if (canGetUp && ((o.action >= 0x47 && o.action <= 0x48) ||
                         (o.action >= 0x4b && o.action <= 0x50)))
        {
            recovery = o.action;
            canGetUp = false;
            freeFrames = 0;
            continue;
        }
        if (o.action != 0x45 && o.action != 0x46) canGetUp = false;
        if (++freeFrames == grace) return true;
    }
    return false; // The recording or current conversion batch ended too soon.
}

CORE_EXPORT std::vector<Opportunity> search(const Timeline& frames, const Query& q)
{
    std::vector<Opportunity> results;
    if (!validPorts(q.player, q.opponent)) return results;
    const int window = std::clamp(q.window, 1, 600);
    for (size_t i = 1; i < frames.size(); ++i)
    {
        const auto& now = frames[i];
        const auto& prev = frames[i - 1];
        if (now.game != prev.game || now.number != prev.number + 1) continue;
        const auto& p = now.ports[q.player];
        const auto& o = now.ports[q.opponent];
        const auto& pp = prev.ports[q.player];
        const auto& po = prev.ports[q.opponent];
        if (!p.present || !o.present || !pp.present || !po.present) continue;
        if (int(po.damage) < q.minDamage || int(po.damage) > q.maxDamage ||
            int(q.event == Event::ComboEnd ? po.hits : o.hits) < q.minHits) continue;

        // StateFrame has no attacker field. Correlate a damage edge with the
        // attack on this frame or the one just before hitstop. Never count
        // every frame of the same animation as another hit.
        int action = p.action;
        bool found = false;
        switch (q.event)
        {
        case Event::Hit:
        case Event::HitTaken:
        {
            bool taken = q.event == Event::HitTaken;
            const auto& victim = taken ? p : o;
            const auto& before = taken ? pp : po;
            action = taken ? o.action : p.action;
            if (!attack(action)) action = taken ? po.action : pp.action;
            found = attack(action) && victim.damage > before.damage && victim.stocks == before.stocks;
            break;
        }
        case Event::Move: found = p.action != pp.action && (attack(p.action) || q.firstAction >= 0); break;
        case Event::Shielded:
            if (!attack(action)) action = pp.action;
            found = attack(action) && o.action == 0x9b && po.action != 0x9b;
            break;
        case Event::Grab: found = p.action == 0xa7 && pp.action != 0xa7; break;
        case Event::Tech: found = tech(o.action) && !tech(po.action); break;
        case Event::Miss: found = missed(o.action) && !missed(po.action); break;
        case Event::TechChase:
        case Event::MissedChase:
            // A late hit can knock them down while we're KO'd or respawning.
            found = (tech(o.action) || missed(o.action)) && !tech(po.action) && !missed(po.action) &&
                    p.action > 9 && o.stocks == po.stocks && p.stocks == pp.stocks &&
                    (q.event == Event::TechChase || missedChase(frames, i, q));
            break;
        case Event::Ledge: found = p.action == 0x54 && pp.action != 0x54; break;
        case Event::Landing: found = pp.air && !p.air; break;
        case Event::ComboEnd: found = po.hits >= 2 && !o.hits && o.stocks == po.stocks; break;
        case Event::LostStock: found = p.stocks < pp.stocks; break;
        case Event::AtFrame: found = now.number == q.frame; break;
        }
        if (!found || (q.firstAction >= 0 && (action < q.firstAction || action > q.lastAction))) continue;

        Opportunity row{i, action, -2, Response::Any};
        for (size_t j = i; j < frames.size(); ++j)
        {
            const auto& next = frames[j];
            const auto& f = next.ports[q.opponent];
            if (next.game != now.game || !f.present || next.number != now.number + int(j - i)) break;
            if (f.stocks < po.stocks || (f.action <= 4 && po.action > 4))
            {
                row.koAfter = int(j - i);
                break;
            }
            if (row.response == Response::Any && (j == i ||
                f.action != frames[j-1].ports[q.opponent].action))
            {
                row.response = reaction(f);
                const auto& chaser = next.ports[q.player];
                if ((row.response == Response::Left || row.response == Response::Right) &&
                    chaser.present && f.x != chaser.x)
                {
                    const bool away = (row.response == Response::Right) == (f.x > chaser.x);
                    row.relative = away ? Response::Away : Response::Toward;
                }
            }
            if (int(j - i) == window)
            {
                row.koAfter = -1;
                break;
            }
        }
        if (q.outcome == Outcome::KO && row.koAfter < 0) continue;
        if (q.outcome == Outcome::Survived && row.koAfter != -1) continue;
        if (q.response == Response::AnyTech)
        {
            if (row.response == Response::Any || row.response == Response::Miss) continue;
        }
        else if (q.response != Response::Any && row.response != q.response && row.relative != q.response) continue;
        results.push_back(row);
    }
    return results;
}

CORE_EXPORT bool samePosition(const Frame& a, const Frame& b, int player, int opponent)
{
    if (!validPorts(player, opponent)) return false;
    for (int port : {player, opponent})
    {
        const Fighter& x = a.ports[port];
        const Fighter& y = b.ports[port];
        if (!x.present || !y.present || x.action != y.action || x.character != y.character ||
            x.damage != y.damage || x.stocks != y.stocks || x.facing != y.facing ||
            x.x != y.x || x.y != y.y) return false;
    }
    return true;
}

CORE_EXPORT int align(const Timeline& rmgr, size_t index, const Timeline& recording, int player, int opponent)
{
    if (index >= rmgr.size() || rmgr.size() < 12) return -1;
    const size_t from = std::min(index > 15 ? index - 15 : 0, rmgr.size() - 12);
    const size_t count = std::min<size_t>(31, rmgr.size() - from);
    int match = -1;
    for (size_t i = 0; i + count <= recording.size(); ++i)
    {
        size_t j = 0;
        for (; j < count; ++j)
            if (recording[i].game != recording[i+j].game ||
                !samePosition(rmgr[from+j], recording[i+j], player, opponent)) break;
        if (j == count)
        {
            if (match >= 0) return -1;
            match = int(i + index - from);
        }
    }
    return match;
}
}
