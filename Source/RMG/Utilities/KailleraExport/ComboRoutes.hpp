#pragma once

#include "ComboDifficulty.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <utility>

namespace KailleraExport::Combo
{
// Search keys contain one byte per new move. Track the first free
// choice and the next link separately. With only one free move the
// two prefixes coincide and each visit is recorded just once.
class RouteHistory
{
    std::map<std::string,int> visits;
public:
    void record(const std::string& key, size_t fixed)
    {
        ++visits[key.substr(0,fixed+1)];
        if (key.size() > fixed+1) ++visits[key.substr(0,fixed+2)];
    }
    std::pair<int,int> counts(const std::string& key, size_t fixed) const
    {
        const auto count = [&](size_t length) {
            auto it = visits.find(key.substr(0,length));
            return it == visits.end() ? 0 : it->second;
        };
        return {count(fixed+1),count(fixed+2)};
    }
    int penalty(const std::string& key, size_t fixed, bool practical = false) const
    {
        const auto [first,pair] = counts(key,fixed);
        // In promise() units one repeat costs about a dozen frames
        // of advantage. Allow a second timing for the practical pass
        // to find more forgiving inputs. Cap the penalty so a clearly
        // better approach can still win.
        const int cost = std::min(1250,220*first+280*pair);
        return practical ? std::max(0,cost-500) : cost;
    }
};

// A result can have several controller tracks and a drill can land
// several hits. Compare the decisions a player has to make. At a tech
// fork only the shared setup belongs to every branch.
struct RouteChoice
{
    std::vector<Move> moves;
    Difficulty level;
    int placement;
    bool chase, risky, deferred;

    RouteChoice(const Route& route, const RouteRank& rank, Difficulty difficulty, bool defer)
        : level(difficulty), placement(rank.worst), chase(route.size() > 1),
          risky(rank.unconfirmed), deferred(defer)
    {
        const auto& line = route.front();
        for (const auto& hit : line.hits)
        {
            if (chase && hit.frame > line.chases.front().frame) break;
            if (hit.newMove) moves.push_back(hit.move);
        }
    }

    bool ko() const { return placement >= Line::koScore(false); }
    int tier() const
    {
        if (ko()) return level == Difficulty::TAS ? 3 : 4;
        if (placement >= Line::likelyKO) return 2;
        if (placement > Line::onstage) return 1;
        return 0;
    }

    bool sameSetup(const RouteChoice& other) const
    {
        return !chase && !other.chase && moves.size() >= 3 && moves.size() == other.moves.size() &&
               std::equal(moves.begin(),moves.end()-1,other.moves.begin());
    }

    // Keep every confirmed kill, a genuinely easier ending, and every
    // two-move option. A risky return never displaces a safe launch.
    bool redundant(const RouteChoice& better) const
    {
        return !ko() && !better.risky && better.placement > placement &&
               better.level <= level && sameSetup(better);
    }

    int overlap(const RouteChoice& other, size_t fixed) const
    {
        // Leave out the final attack. Sharing a standard finisher is
        // fine if the paths to it are different.
        const size_t end = moves.size() - (!chase && moves.size() > fixed+1);
        const size_t last = other.moves.size() - (!other.chase && other.moves.size() > fixed+1);
        int penalty = sameSetup(other) ? 6 : 0;
        for (size_t i = fixed; i < std::min({end,last,fixed+3}); ++i)
        {
            if (moves[i] != other.moves[i]) break;
            penalty += 2;
        }
        // A difficult two-move link can also recur after different
        // openers. Count it once, even in a long series of up airs.
        for (size_t i = fixed+1; i < end; ++i)
            for (size_t j = fixed+1; j < last; ++j)
                if (moves[i-1] == other.moves[j-1] && moves[i] == other.moves[j])
                    return penalty + 2;
        return penalty;
    }
};

// Input is already sorted by outcome, execution and time, with one
// recording per displayed move string at the chosen difficulty. Use
// its rank as the cost of moving a different setup up the list.
inline std::vector<size_t> variedOrder(const std::vector<RouteChoice>& rows, size_t fixed, size_t pinned)
{
    std::vector<size_t> pending, order;
    for (size_t i = 0; i < rows.size(); ++i)
        if (i == pinned || std::none_of(pending.begin(),pending.end(),[&](size_t j){
            return rows[i].redundant(rows[j]);
        })) pending.push_back(i);

    const auto directKO = [&](size_t i) {
        return rows[i].ko() && !rows[i].risky && !rows[i].chase;
    };
    std::vector<int> cost(rows.size()), closest(rows.size());
    for (size_t i = 0; i < pending.size(); ++i)
    {
        const auto j = pending[i];
        // Don't trade a large launch for a tiny push over the edge
        // just to mix up the order. About one body width buys a place.
        cost[j] = int(i) - (rows[j].ko() ? 0 : rows[j].placement / 450);
    }
    while (!pending.empty())
    {
        const auto winner = std::min_element(pending.begin(),pending.end(),[&](size_t i,size_t j){
            const auto& a = rows[i];
            const auto& b = rows[j];
            if (a.deferred != b.deferred) return !a.deferred;
            if (a.tier() != b.tier()) return a.tier() > b.tier();
            return cost[i] < cost[j];
        });
        const size_t best = *winner;
        order.push_back(best);
        pending.erase(winner);
        for (auto i : pending)
        {
            const int overlap = rows[i].overlap(rows[best],fixed);
            cost[i] += overlap;
            if (directKO(best)) closest[i] = std::max(closest[i],overlap);
        }
    }
    // A cluster of quick KOs can still push a different opening down
    // the list. Within a run of equally difficult, safe direct KOs,
    // show the least repeated setups first. Score against earlier
    // picks only, so the first example of each setup keeps priority.
    for (auto first = order.begin(); first != order.end(); )
    {
        auto last = first+1;
        if (directKO(*first))
        {
            while (last != order.end() && directKO(*last) && rows[*last].level == rows[*first].level)
                ++last;
            if (last != first+1)
                std::stable_sort(first,last,[&](size_t a,size_t b){ return closest[a] < closest[b]; });
        }
        first = last;
    }
    return order;
}
}
