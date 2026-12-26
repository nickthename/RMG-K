#include "ComboWorker.hpp"
#include "ComboPlanner.hpp"
#include "ComboWire.hpp"
#include "PifReplay.hpp"
#include "PracticeArchive.hpp"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace KailleraExport
{
namespace
{
using namespace Combo;
using practice::Fighter;
using practice::Tech;

// The CLI worker owns one core. Run on a clean VI boundary, where the
// rollback API can advance hidden frames and restore states synchronously.
// No renderer, input device sampling or network session participates.
struct Checkpoint
{
    static constexpr int capacity = 17 << 20;
    std::unique_ptr<unsigned char[]> bytes{new unsigned char[capacity]};
    Snapshot state{};
};

const uint32_t* ram;
size_t length;

struct Game
{
    EmulatorProxy& core;
    const PracticeArchive& archive;
    int player, opponent, record;
    practice::Sampler sampler{};
    Checkpoint root{};
    int frames = 0;
    int currentHits = 1;

    void save(Checkpoint& dest)
    {
        dest.state = {dest.bytes.get(),Checkpoint::capacity,0,GetPifReplayFrameIndex()};
        if (core.coreDoCommand(M64CMD_ROLLBACK_SAVE_STATE,0,&dest.state) != M64ERR_SUCCESS ||
            dest.state.len < 1 || dest.state.len > Checkpoint::capacity || dest.state.buffer != dest.bytes.get())
            throw std::runtime_error("Unable to save the combo checkpoint.");
    }

    void load(Snapshot state)
    {
        SeekPifReplay(state.frame);
        if (core.coreDoCommand(M64CMD_ROLLBACK_LOAD_STATE,0,&state) != M64ERR_SUCCESS)
            throw std::runtime_error("Unable to restore the combo checkpoint.");
    }

    void vi()
    {
        ResetPifReplayFrameSync();
        ++frames;
        if (core.coreDoCommand(M64CMD_ROLLBACK_RUN_FRAME,0,nullptr) != M64ERR_SUCCESS)
            throw std::runtime_error("Unable to advance the game.");
    }

    void step(Pads pads)
    {
        const int before = GetPifReplayFrameIndex();
        SetPifReplayPads(player,pads.player,opponent,pads.opponent);
        for (int i = 0; i < 12; ++i)
        {
            vi();
            if (before != GetPifReplayFrameIndex()) return;
        }
        throw std::runtime_error("The game stopped polling controllers.");
    }

    void seek(bool continuing)
    {
        const auto& timeline = archive.frames;
        const auto it = std::lower_bound(timeline.begin(),timeline.end(),record,
            [](const auto& frame,int n){ return frame.record < n; });
        if (it == timeline.end() || it->record != record)
            throw std::runtime_error("Choose an indexed replay frame.");

        // An opener can already be partway through a drill. Replay from
        // before this stun sequence and count impacts with the same game
        // attack ID and instance. Only damage after the cursor is awarded.
        auto from = it;
        while (continuing && from != timeline.begin() && (from-1)->game == it->game &&
               record-from->record < maxLength && stunned(from->ports[opponent].action) &&
               from->ports[opponent].stun) --from;
        practice::Drill d;
        d.start.record = from->record;
        d.music = true;
        archive.resumePoint(d);
        if (d.resume) load({d.resume->data(),int(d.resume->size()),0,d.resumeRecord});
        std::map<std::pair<int,int>,int> contacts;
        int count = -1;
        while (GetPifReplayFrameIndex() < record && frames < record*3+1000 && !IsPifReplayFinished())
        {
            vi();
            if (from == it || GetPifReplayFrameIndex() < from->record) continue;
            const auto info = sampler.inspect(ram,length,opponent);
            if (info.damagePlayer == player && info.damageCount != count)
                currentHits = ++contacts[{info.damageId,info.instance}];
            count = info.damageCount;
        }
        if (GetPifReplayFrameIndex() != record || !ram)
            throw std::runtime_error("Unable to reach the selected replay frame.");
        const auto f = sampler.sample(ram,length,record);
        if (!practice::samePosition(*it,f,player,opponent) ||
            !f.ports[player].human || !f.ports[opponent].human)
            throw std::runtime_error("Could not reproduce both human players at this frame. Check the ROM and recording.");
        if (f.ports[player].action <= 9 || f.ports[opponent].action <= 9)
            throw std::runtime_error("Pick a frame with both fighters in play.");
        save(root);
        frames = 0;
    }

    Position read()
    {
        const auto f = sampler.sample(ram,length,GetPifReplayFrameIndex());
        return {f.ports[player],f.ports[opponent],sampler.inspect(ram,length,player),
                sampler.inspect(ram,length,opponent)};
    }

    void restore(const Line& line, int end)
    {
        load(root.state);
        for (int i = 0; i < end; ++i) step(line.inputs[i]);
    }
};

void send(const char* prefix, const QJsonObject& j)
{
    const auto packet = QJsonDocument(j).toJson(QJsonDocument::Compact);
    fprintf(stdout,"%s %s\n",prefix,packet.constData());
    fflush(stdout);
}

struct Node
{
    Position s;
    Line line;
    TargetInput guard;
    bool edge = false;
    int time() const { return int(line.inputs.size()); }
    int moves() const { return guard.moves; }
    int damage() const { return line.hits.empty() ? 0 : line.hits.back().damage; }
    Move last() const { return line.hits.empty() ? Other : line.hits.back().move; }
    int value() const { return 1000000*line.ko + damage()*1000 - (line.hits.empty() ? 0 : line.hits.back().frame); }
};

using Nodes = std::vector<Node>;

std::string sequence(const Node& n)
{
    std::string key;
    for (const auto& hit : n.line.hits) if (hit.newMove) key += char(hit.move);
    return key;
}

int sign(float delta) { return delta < 0 ? -1 : 1; }

int promise(const Node& n)
{
    const auto& p = n.s.p;
    const auto& d = n.s.d;
    const auto& b = n.s.body;
    const float lift = p.air && p.vy > 0 ? p.vy*p.vy/(2*std::max(1.f,b.gravity)) : 0;
    const float dx = std::abs(d.x-p.x), dy = d.y-p.y;
    const float gap = std::min(28.f,float(d.stun+d.hitlag));
    const float reach = p.air && !b.jumps ? std::clamp((lift+600-dy)/160,-9.f,0.f) : 0;
    const float mobility = p.air ? std::min(3,b.jumps*2) + std::min(2.f,lift/450) : 3.5f;
    const float distance = std::hypot(dx,dy);
    const float late = std::max(0.f,dx-390-gap*std::max(b.drift,b.runSpeed));
    const float away = n.s.victim.launchX * sign(d.x-p.x);
    const float chase = std::max(0.f,away-b.drift);
    const float score = n.damage() + .40f*gap - distance/180 + mobility + reach - late/110
                        + (n.edge ? 10 : -.13f*chase);
    return int(score*100) - n.time()*2;
}

// A shift of a few frames can change the platform under a launch, and
// the same combo can leave a fresh jump or send the attacker offstage.
auto bucket(const Node& n)
{
    const auto& s = n.s;
    auto bin = [](float f, int step) { return int(std::round(f/step)); };
    return std::tuple{n.last(),n.damage(),s.p.air,s.p.facing,s.body.jumps,s.d.stun/4,
        bin(s.d.x-s.p.x,120),bin(s.d.y-s.p.y,110),bin(s.body.vx,16),bin(s.p.vy,15),
        bin(s.p.x,160),bin(s.p.y,160)};
}

Nodes beam(Nodes& all, size_t width)
{
    std::stable_sort(all.begin(),all.end(),[](const auto& a,const auto& b){ return promise(a) > promise(b); });
    std::set<decltype(bucket(Node{}))> seen;
    std::map<std::string,int> counts;
    Nodes result;
    for (int quota : {1,2,4,8})
        for (const auto& n : all)
        {
            if (result.size() >= width) return result;
            auto key = sequence(n);
            if (counts[key] >= quota || !seen.emplace(bucket(n)).second) continue;
            ++counts[key];
            result.push_back(n);
        }
    return result;
}

struct Search
{
    Game& game;
    const Options opt;
    std::string error;
    QElapsedTimer update;
    int trials = 0;
    int projected = 0;
    int startDamage = 0;
    bool success = false;
    bool chasing = false;
    std::map<std::string,int> returned;
    std::map<std::string,int> printed;
    std::map<std::string,Node> alternatives;
    int bestDamage = -1;
    Arena stage;
    Nodes landings;
    Node fallback;
    int stopAt = 0;

    // A rollback state contains the entire RDRAM. Bound the cache size
    // independently of the number of nodes. Reuse even a partial prefix
    // only if both controllers match exactly. Final verification always
    // starts at the user's original checkpoint.
    struct SavedPrefix
    {
        std::unique_ptr<Checkpoint> checkpoint;
        std::vector<Pads> inputs;
        int used = 0, score = 0;
    };
    std::array<SavedPrefix,8> recent;
    std::unique_ptr<Checkpoint> lastHit;
    SavedPrefix* bestInBatch = nullptr;
    int generation = 0;

    void cache(const Node& n)
    {
        if (n.time() < 20) return;
        const int score = promise(n);
        if (bestInBatch && score <= bestInBatch->score) return;
        // Reserve one slot for the strongest child. Keep common
        // ancestors warm when different branches use them repeatedly.
        if (!bestInBatch)
            bestInBatch = &*std::min_element(recent.begin(),recent.end(),
                [](const auto& a,const auto& b){ return a.used < b.used; });
        auto& best = *bestInBatch;
        best.used = ++generation;
        best.score = score;
        best.inputs = n.line.inputs;
        if (!best.checkpoint) best.checkpoint = std::make_unique<Checkpoint>();
        game.save(*best.checkpoint);
    }

    void restore(const Node& n, size_t end = maxLength)
    {
        end = std::min(end,n.line.inputs.size());
        size_t start = 0;
        SavedPrefix* match = nullptr;
        for (auto& entry : recent)
        {
            const auto& prefix = entry.inputs;
            if (prefix.size() > start && prefix.size() <= end &&
                std::equal(prefix.begin(),prefix.end(),n.line.inputs.begin()))
            {
                match = &entry;
                start = prefix.size();
            }
        }
        if (match) match->used = ++generation;
        game.load(match ? match->checkpoint->state : game.root.state);
        for (size_t i = start; i < end; ++i) game.step(n.line.inputs[i]);
    }

    Search(Game& game,const Options& options) : game(game),opt(options) {}

    bool outOfTime() const { return game.frames >= stopAt; }

    void progress(bool done = false)
    {
        if (done || !update.isValid() || update.elapsed() > 400)
        {
            send("SEARCH",{{"trials",trials},{"projected",projected},{"frames",game.frames},
                           {"chasing",chasing},{"done",done}});
            update.start();
        }
    }

    bool credit(Node& n)
    {
        const auto& s = n.s;
        const int count = n.moves();
        if (s.victim.damagePlayer != game.player || !n.guard.hit(opt,s.p,s.d,s.victim)) return false;
        const auto& hit = n.guard.uses[n.guard.index];
        const bool fresh = count != n.moves();
        if (opt.limit && hit.count > opt.limit) return false;
        if (fresh && n.moves() == 1 && opt.first != Continue && !matches(opt.first,hit.move)) return false;
        if (fresh && n.moves() == 2 && !matches(opt.second,hit.move)) return false;
        n.line.hits.push_back({hit.move,n.time(),int(s.d.damage)-startDamage,fresh});
        return true;
    }

    bool step(Node& n, uint32_t pad, Tech choice = Tech::Recorded)
    {
        if (n.time() >= maxLength) return false;
        const auto before = n.s.d;
        Pads pads{pad,n.guard.input(opt,before,choice)};
        game.step(pads);
        const auto after = game.read();
        n.line.inputs.push_back(pads);
        if (!after.p.present || !after.d.present || after.p.action <= 9 ||
            after.p.damage > n.s.p.damage || after.d.damage < before.damage) return false;
        const bool hit = after.d.damage > before.damage ||
                         (after.victim.damageCount != n.s.victim.damageCount && after.d.hits > before.hits);
        n.s = after;
        if (hit && !credit(n)) return false;
        if (after.d.action <= 3 || after.d.stocks < before.stocks)
        {
            n.line.ko = true;
            n.line.koFrame = n.time();
        }
        return true;
    }

    bool goals(const Node& n) const
    {
        return n.moves() && (n.moves() >= 2 || opt.second == Any) && matches(opt.finish,n.last());
    }

    // A spike that strands the attacker below a ledge should not come
    // first. After the last hit, try steering back and using a remaining
    // jump. Keep a changed ending only if the same KO occurs on the same
    // frame, with no further hit and a demonstrated landing.
    void recover(Line& line, const Position& end, int start, bool saved)
    {
        line.koFrame = int(line.inputs.size());
        line.returned = !end.p.air && end.p.action > 9;
        if (line.returned || stage.floors.empty()) return;
        if (start > line.koFrame) return;
        if (saved) game.load(lastHit->state);
        else game.restore(line,start);
        auto s = game.read();
        auto inputs = line.inputs;
        for (int i = start; i < std::min(maxLength,line.koFrame+85); ++i)
        {
            const auto& p = s.p;
            uint32_t pad = 0;
            if (p.air)
            {
                const float projectedX = p.x+6*s.body.vx;
                float best = 1e9f, dx = 0, dy = 0;
                for (const auto& f : stage.floors)
                {
                    const float margin = std::min(180.f,(f.right-f.left)*.4f);
                    const float x = std::clamp(projectedX,f.left+margin,f.right-margin);
                    const float y = f.height(x)-p.y;
                    const float cost = std::abs(x-projectedX)+1.5f*std::max(0.f,y);
                    if (cost >= best) continue;
                    best = cost;
                    dx = x-projectedX;
                    dy = y;
                }
                if (std::abs(dx) > 50) pad = stick(sign(dx)*80,0);
                if (s.body.jumps && canStart(s) && p.vy <= 0 && dy > 7*p.vy-120 &&
                    (std::abs(dx) > 180 || dy > 0)) pad |= C;
            }
            if (i >= line.koFrame) inputs.push_back({});
            inputs[i].player = pad;
            game.step(inputs[i]);
            const auto now = game.read();
            if (!now.p.present || now.p.action <= 9 || now.p.stocks < p.stocks ||
                now.p.damage > p.damage) return;
            if (i < line.koFrame)
            {
                const bool ko = now.d.action <= 3 || now.d.stocks < s.d.stocks;
                if (!now.d.present || ko != (i+1 == line.koFrame) ||
                    now.d.damage > s.d.damage || now.d.hits > s.d.hits) return;
            }
            if (i+1 >= line.koFrame && !now.p.air)
            {
                line.inputs = std::move(inputs);
                line.returned = true;
                return;
            }
            s = now;
        }
    }

    // Rewind to the user's original checkpoint, not a trial checkpoint.
    // The exact two tracks sent to the viewer must reproduce each hit and
    // each selected tech. Refuse a line with gaps or late excess multihits.
    bool verify(const Node& n, Line& result)
    {
        if (!n.moves() || !n.time()) return false;
        const auto& line = n.line;
        game.load(game.root.state);
        auto prev = game.read();
        size_t next = line.hits.front().frame == 0 ? 1 : 0;
        bool sawTech = false, conditional = false, ko = false;
        const int start = std::max(line.hits.back().frame,
            line.techFrame < 0 ? 0 : line.techFrame+opt.reaction);
        bool saved = false;
        for (int i = 0; i < n.time(); ++i)
        {
            if (i == start && prev.p.air && (line.ko || possibleKO(n.s,stage)))
            {
                if (!lastHit) lastHit = std::make_unique<Checkpoint>();
                game.save(*lastHit);
                saved = true;
            }
            const auto& d = prev.d;
            game.step(line.inputs[i]);
            const auto now = game.read();
            if (!now.p.present || !now.d.present || now.p.action <= 9 || now.p.damage > prev.p.damage)
                return false;
            const bool hit = now.d.damage > d.damage ||
                             (now.victim.damageCount != prev.victim.damageCount && now.d.hits > d.hits);
            const bool landedNow = landed(d) == Tech::Recorded && landed(now.d) != Tech::Recorded;
            if (next && next < line.hits.size())
            {
                if (!locked(d) && !(d.stun == 1 && landedNow && !hit)) return false;
                if (landedNow)
                {
                    if (sawTech || i+1 != line.techFrame || landed(now.d) != line.tech) return false;
                    sawTech = true;
                    conditional = !locked(d);
                }
            }
            if (hit)
            {
                if (next >= line.hits.size() || now.victim.damagePlayer != game.player) return false;
                const auto& event = line.hits[next++];
                if (event.frame != i+1 || event.damage != int(now.d.damage)-startDamage ||
                    event.move != attack(now.victim.damageId)) return false;
            }
            if (now.d.action <= 3 || now.d.stocks < d.stocks)
            {
                if (!locked(d)) return false;
                ko = true;
            }
            prev = now;
        }
        if (next != line.hits.size() || ko != line.ko || sawTech != (line.tech != Tech::Recorded)) return false;
        result = line;
        result.conditional = conditional;
        // See the last launch in the viewer. The result stops counting at
        // the first escape. Don't turn a later fall or missed tech into a KO.
        bool free = false;
        for (int j = 0; !ko && j < 110 && result.inputs.size() < maxLength; ++j)
        {
            if (!locked(prev.d) || landed(prev.d) != Tech::Recorded) free = true;
            if (free && j >= 24) break;
            game.step({});
            const auto now = game.read();
            if (!now.d.present || !now.p.present || now.p.action <= 9 ||
                now.p.stocks < prev.p.stocks || now.p.damage > prev.p.damage) break;
            if (now.d.damage > prev.d.damage)
            {
                if (!free) return false;
                for (int k = 0; opt.limit && k < n.moves(); ++k)
                    if (n.guard.uses[k].instance == now.victim.instance &&
                        n.guard.uses[k].count >= opt.limit) return false;
                break;
            }
            result.inputs.push_back({});
            ko = now.d.action <= 3 || now.d.stocks < prev.d.stocks;
            if (ko && !free) result.ko = true;
            prev = now;
        }
        if (result.ko) recover(result,prev,start,saved);
        return true;
    }

    void publish(const Node& n, bool flush = false)
    {
        if (!goals(n) || !n.time()) return;
        const bool checkKO = n.line.ko || possibleKO(n.s,stage);
        if (n.moves() == 1 && !checkKO)
        {
            if (n.damage() && (!fallback.time() || n.value() > fallback.value())) fallback = n;
            return;
        }
        const auto key = sequence(n);
        // Once a sequence gets back safely, spend time on new routes or
        // materially faster finishes instead of near-identical timings.
        if (returned.count(key) && n.line.hits.back().frame+6 >= returned[key]) return;
        const int potential = checkKO ? 3000000 - n.time()*1000 + n.damage() : n.value();
        if (printed.count(key) && printed[key] >= potential-5) return;
        // Keep the leader visible as the search progresses. Verifying
        // every weaker permutation immediately would replay the same
        // long prefix hundreds of times before getting to later moves.
        if (!flush && !checkKO && n.damage() <= bestDamage)
        {
            auto it = alternatives.find(key);
            if (it == alternatives.end() || it->second.value() < n.value()) alternatives[key] = n;
            return;
        }
        Line line;
        if (!verify(n,line)) return;
        if (n.moves() == 1 && !line.ko)
        {
            if (n.damage() && (!fallback.time() || n.value() > fallback.value())) fallback = n;
            return;
        }
        const int value = line.score();
        if (printed.count(key) && printed[key] >= value) return;
        bestDamage = std::max(n.damage(),bestDamage);
        if (line.returned) returned[key] = line.hits.back().frame;
        printed[key] = value;
        send("COMBO",{{"branches",QJsonArray{encode(line)}}});
    }

    void finishResults()
    {
        Nodes finals;
        for (auto& pair : alternatives) finals.push_back(std::move(pair.second));
        std::stable_sort(finals.begin(),finals.end(),[](const auto& x,const auto& y){ return x.value() > y.value(); });
        for (const auto& n : finals)
        {
            if (printed.size() >= 18) break;
            publish(n,true);
            progress();
        }
    }

    void rememberLanding(const Node& n)
    {
        if (chasing || n.moves() == 0 || n.moves() == maxMoves ||
            n.time() >= maxLength-10 || landed(n.s.d) == Tech::Recorded) return;
        const auto key = sequence(n);
        const auto& p = n.s.p;
        const int distance = int(std::abs(n.s.d.x-p.x));
        // Waiting at the start of a string often just shifts every event
        // by a few frames. Deduplicate on actual recovery and position.
        for (const auto& c : landings)
        {
            if (sequence(c) == key && c.damage() == n.damage() &&
                c.time()-c.line.hits.back().frame == n.time()-n.line.hits.back().frame &&
                p.action == c.s.p.action && p.facing == c.s.p.facing &&
                std::abs(p.vy-c.s.p.vy) < 5 && std::abs(p.x-c.s.p.x) < 65 && std::abs(p.y-c.s.p.y) < 60 &&
                std::abs(n.s.d.x-c.s.d.x) < 65 && std::abs(n.s.d.y-c.s.d.y) < 60) return;
        }
        if (distance < 3200 && landings.size() < 100) landings.push_back(n);
    }

    // Roll out the actual defender until the last frame on which a new
    // attack could connect. This includes moving platforms, walls, slopes
    // and the vulnerability window of the particular roll or bounce.
    std::vector<Fighter> forecast(const Node& root, bool opening)
    {
        std::vector<Fighter> path{root.s.d};
        Node n = root;
        const auto limit = opening ? 64 : 135;
        for (int i = 0; i < limit; ++i)
        {
            const auto before = n.s.d;
            if (!opening && !locked(before) && !before.stun) break;
            if (!step(n,0) || n.line.ko) break;
            if (landed(before) == Tech::Recorded && landed(n.s.d) != Tech::Recorded)
            {
                rememberLanding(n);
                break;
            }
            // A hit may land on the step that leaves one tick of stun.
            // An interrupt is possible on the *next* step. A roll, on
            // the other hand, has to be punished before it ends.
            if (!opening && (!locked(before) || (!locked(n.s.d) &&
                !(stunned(n.s.d.action) && n.s.d.stun == 1)))) break;
            path.push_back(n.s.d);
        }
        return path;
    }

    void collect(Node& n, Nodes& next, Nodes* results)
    {
        if (n.moves() < maxMoves && !n.line.ko && canStart(n.s) && locked(n.s.d) &&
            landed(n.s.d) == Tech::Recorded && n.time() < maxLength-4)
        {
            const auto& d = n.s.d;
            n.edge = d.air && d.stun >= 10 && !stage.floors.empty() &&
                     std::abs(d.x-n.s.p.x) < 580 && d.y-n.s.p.y < 1100 &&
                     std::none_of(stage.floors.begin(),stage.floors.end(),[&](const auto& f) {
                         return d.x >= f.left && d.x <= f.right && f.height(d.x) <= d.y;
                     });
            cache(n);
            next.push_back(n);
        }
        if (goals(n))
        {
            if (!results) publish(n);
            else if (n.time() > n.line.techFrame && n.line.hits.back().frame > n.line.techFrame)
                results->push_back(n);
        }
    }

    // One trial starts at a saved actionable frame or in a move already
    // under way. Keep playing it through recovery, including all later hits
    // of a drill. The next node can itself lead to another complete search.
    void trial(const Node& root, const Plan& plan, Nodes& next, Nodes* results, bool opening, int window = maxLength)
    {
        ++trials;
        Node n = root;
        const bool continuing = plan.pads.empty();
        bool connected = continuing && n.moves();
        bool grabbed = captured(n.s.d.action);
        bool fast = false;
        int falling = 0;
        const int press = int(plan.pads.size())-1;
        int until = continuing ? 106 : press + startup(n.s.p.character,plan.move) +
                    (plan.move >= UpB ? 54 : plan.move == Dair || plan.move == Nair ? 21 : 11);
        for (int t = 0; t < 200 && n.time() < maxLength; ++t)
        {
            if (!opening && !connected && !grabbed && t >= window) return;
            const auto& p = n.s.p;
            const auto before = n.s.d;
            const auto previousHits = n.line.hits.size();
            const bool canEscape = !locked(before) && (!opening || connected);
            if (canEscape && !before.stun) break;
            uint32_t pad = 0;
            if (p.action == 0xa8)
                pad = stick(p.facing*(plan.move == BThrow ? -80 : 80),0);
            else if (t <= press)
            {
                pad = plan.pads[t];
                if (t < press && plan.fast && p.air && p.vy < 0 && !fast && !(pad & C))
                {
                    pad = stick(0,-80);
                    fast = true;
                }
            }
            else if (p.air)
            {
                pad = stick(plan.drift,0);
                if (p.vy < 0 && p.hitlag <= 1)
                {
                    if (plan.fast && !fast) pad = stick(0,-80);
                    fast = true;
                    if (p.action >= 0xd1 && p.action <= 0xd5 &&
                        (p.hitlag == 1 || falling++ % 8 == 0)) pad |= Z;
                }
            }
            if (!step(n,pad)) return;
            const auto& d = n.s.d;
            const bool impact = n.line.hits.size() > previousHits;
            if (landed(before) == Tech::Recorded && landed(d) != Tech::Recorded)
            {
                if (!impact) rememberLanding(n);
                break;
            }
            if (canEscape)
            {
                if (impact) return;
                break;
            }
            if (landed(before) != Tech::Recorded && landed(d) == Tech::Recorded && !impact && !captured(d.action)) break;
            if (impact) connected = true;
            grabbed = captured(d.action);
            if (n.line.ko || (connected && !grabbed && !locked(d) && !d.stun)) break;
            if (canStart(n.s) && !grabbed)
            {
                if (connected)
                {
                    if (d.stun == 1 && !d.hitlag)
                    {
                        Node landing = n;
                        if (step(landing,0)) rememberLanding(landing);
                    }
                    break;
                }
                if (continuing)
                {
                    if (opening || locked(d)) next.push_back(n);
                    return;
                }
                if (t > press+1 && plan.move != NeutralB) return;
            }
            if (!connected && !grabbed && t >= until) return;
        }
        if (connected && (continuing || n.line.hits.size() > root.line.hits.size()))
            collect(n,next,results);
    }

    struct Batch
    {
        Node root;
        std::vector<Plan> plans;
        int window;
    };

    void attempt(const Node& start, const Checkpoint& checkpoint, const std::vector<Plan>& plans,
                 int window, Nodes& next, Nodes* results)
    {
        const bool opening = !start.moves() && !locked(start.s.d);
        for (const auto& plan : plans)
        {
            if (outOfTime()) break;
            game.load(checkpoint.state);
            trial(start,plan,next,results,opening,window);
            progress();
        }
    }

    void expand(const Node& root, Nodes& next, Nodes* results, int count, bool current = false,
                std::vector<Batch>* reserve = nullptr)
    {
        const bool opening = !root.moves() && !locked(root.s.d);
        if (!current) restore(root);
        bestInBatch = nullptr;
        Checkpoint here;
        game.save(here);
        stage = game.sampler.arena(ram,length);
        const auto path = forecast(root,opening);
        Move required = root.moves() == 0 ? opt.first : root.moves() == 1 ? opt.second : Any;
        if (required == Continue) required = Any;
        if (root.moves() == maxMoves-1 && opt.finish != Any) required = opt.finish;
        // Store only unused controller plans. Widening the search later
        // should not project and count the same timings a second time.
        const int extra = reserve ? (root.moves() ? 16 : 34) : 0;
        auto plans = propose(root.s,path,required,opt.finish,count+extra,opening,stage,&projected,opt.limit);
        const int window = int(path.size())-1;
        if (reserve && int(plans.size()) > count)
        {
            reserve->push_back({root,{plans.begin()+count,plans.end()},window});
            plans.resize(count);
        }
        attempt(root,here,plans,window,next,results);

        // The first actionable frame after an aerial can still be above
        // the stage. Search grounded attacks from an actual landing, with
        // landing lag paid inside the same defender recovery window.
        if (!root.s.p.air || path.size() < 4 || outOfTime() ||
            (required >= Nair && required <= Dair)) return;
        const bool specific = required != Any || opt.finish != Any;
        for (bool fast : {true,false})
        {
            if (outOfTime()) return;
            Node ground = root;
            game.load(here.state);
            bool tapped = false;
            for (size_t wait = 1; wait+1 < path.size(); ++wait)
            {
                const auto& p = ground.s.p;
                const bool tap = fast && p.air && p.vy < 0 && !tapped;
                tapped |= tap;
                if (!step(ground,tap ? stick(0,-80) : 0) || ground.line.ko ||
                    ground.line.hits.size() != root.line.hits.size() ||
                    (!opening && !locked(ground.s.d))) break;
                if (ground.s.p.air || !canStart(ground.s)) continue;
                Checkpoint landed;
                game.save(landed);
                const int width = specific ? std::min(48,count) : std::min(32,count/2);
                const auto attacks = propose(ground.s,{path.begin()+wait,path.end()},required,opt.finish,
                                             width,opening,stage,&projected,opt.limit);
                attempt(ground,landed,attacks,window-int(wait),next,results);
                break;
            }
            if (!tapped || !specific) break;
        }
    }

    void follow(Nodes roots, Nodes* results)
    {
        // Launch Lab's deep beam has room for 28 positions per depth.
        // Visit one position per depth on each pass. This gives a good
        // line a chance to reach move nine on the very first pass.
        const size_t width = chasing ? 5 : 28;
        std::array<Nodes,maxMoves> pending;
        std::array<std::vector<Batch>,maxMoves> wider;
        std::array<std::set<decltype(bucket(Node{}))>,maxMoves> tried;
        for (auto& n : roots)
            if (n.moves() < maxMoves) pending[n.moves()].push_back(std::move(n));
        while (!outOfTime())
        {
            bool worked = false;
            for (int depth = 0; depth < maxMoves && !outOfTime(); ++depth)
            {
                auto& tier = pending[depth];
                auto& retry = wider[depth];
                // A good contact with no deep child is worth refining
                // before searching less promising starts at this depth.
                const bool refine = depth > 0 && depth+2 < maxMoves && !retry.empty() && returned.empty() &&
                    tried[depth].size() == 1 && pending[depth+2].empty() && tried[depth+2].empty();
                const bool again = tier.empty() || refine;
                if (again && retry.empty()) continue;
                if (again && depth == 0 && opt.first != Any &&
                    (std::any_of(pending.begin()+1,pending.end(),[](const auto& v){ return !v.empty(); }) ||
                     std::any_of(wider.begin()+1,wider.end(),[](const auto& v){ return !v.empty(); }))) continue;
                Nodes next;
                if (again)
                {
                    const auto& batch = retry.front();
                    restore(batch.root);
                    bestInBatch = nullptr;
                    Checkpoint here;
                    game.save(here);
                    stage = game.sampler.arena(ram,length);
                    attempt(batch.root,here,batch.plans,batch.window,next,results);
                    retry.erase(retry.begin());
                }
                else
                {
                    Node n = std::move(tier.front());
                    tier.erase(tier.begin());
                    if (!tried[depth].insert(bucket(n)).second) continue;
                    const bool fixed = opt.first != Any && opt.first != Continue;
                    const bool direct = fixed && opt.first < Nair && opt.first != Dash && !n.s.p.air;
                    int count = chasing ? 6 : 8;
                    if (depth == 0) count = direct ? 1 : fixed ? 6 : 15;
                    if (depth == 1 && opt.second != Any) count = 14;
                    else if (depth == 1 && !chasing && opt.first != Any) count = 15;
                    const bool save = !chasing && tried[depth].size() <= 3 && (!depth || n.s.d.stun >= 7);
                    expand(n,next,results,count,false,save ? &retry : nullptr);
                }
                worked = true;
                for (auto& child : next)
                {
                    const int moves = child.moves();
                    if (moves < maxMoves && !tried[moves].count(bucket(child)))
                        pending[moves].push_back(std::move(child));
                }
                if (depth+1 < maxMoves && !next.empty())
                    pending[depth+1] = beam(pending[depth+1],width);
            }
            if (!worked) break;
        }
    }

    struct Answer
    {
        Nodes links, results;
        Line best;
        int bestCandidate = -1;
        bool empty() const { return links.empty() && results.empty(); }
    };

    bool prepare(const Node& landing, std::array<Node,4>& roots, std::array<Checkpoint,4>& saved);
    void punish(Node n, const Checkpoint& saved, const std::vector<uint32_t>& shared, Answer& answer);
    bool bundle(std::array<Answer,4>& answers);
    void chase();

    void run()
    {
        progress();
        game.seek(opt.first == Continue);
        stage = game.sampler.arena(ram,length);
        stopAt = 30000;
        Node root;
        root.s = game.read();
        startDamage = root.s.d.damage;
        const bool underway = opt.first == Continue && stunned(root.s.d.action) &&
                              root.s.d.stun && root.s.victim.damagePlayer == game.player;
        if (underway)
        {
            if (!credit(root)) throw std::runtime_error("Could not identify the active hit.");
            root.guard.uses[0].count = game.currentHits;
        }
        Nodes starts;
        if (canStart(root.s))
            starts.push_back(root);
        else
        {
            const int dir = sign(root.s.d.x-root.s.p.x);
            for (auto plan : {Plan{Continue,{},0,true},Plan{Continue,{},80*dir,true},
                              Plan{Continue,{},-80*dir,true},Plan{Continue,{},0,false},Plan{BThrow,{},0,true}})
            {
                if (plan.move == BThrow && action(root.s.p.action) != Grab) continue;
                if (!root.s.p.air && (plan.drift || !plan.fast)) continue;
                game.load(game.root.state);
                trial(root,plan,starts,nullptr,!underway && !locked(root.s.d));
            }
        }
        follow(beam(starts,5),nullptr);
        finishResults();
        chase();
        if (printed.empty() && fallback.time())
        {
            Line line;
            if (verify(fallback,line)) send("OPENER",{{"branches",QJsonArray{encode(line)}}});
        }
        progress(true);
        success = true;
    }
};

// Fork before the landing. Supplying the roll direction late keeps the
// specified hitlag DI intact. The game, not the requested controller
// direction, decides which branch this is.
bool Search::prepare(const Node& landing, std::array<Node,4>& roots, std::array<Checkpoint,4>& saved)
{
    static constexpr Tech choices[]{Tech::InPlace,Tech::Left,Tech::Right,Tech::Miss};
    const int t = landing.time();
    const int from = std::max(landing.line.hits.back().frame,t-4);
    // Only the last few defender inputs differ. Replay the shared
    // prefix once, even when the landing occurs late in a long route.
    restore(landing,from);
    Checkpoint fork;
    game.save(fork);
    for (size_t k = 0; k < roots.size(); ++k)
    {
        if (k) game.load(fork.state);
        auto& n = roots[k];
        n = landing;
        const auto choice = choices[k];
        n.line.tech = choice;
        n.line.techFrame = t;
        n.guard.chased = true;
        const int x = choice == Tech::Left ? -80 : choice == Tech::Right ? 80 : 0;
        for (int i = from; i < t; ++i)
        {
            auto& pads = n.line.inputs[i];
            if (choice != Tech::Miss && !pads.opponent)
                pads.opponent = stick(x,0) | ((t-i)%2 ? Z : 0);
            game.step(pads);
        }
        n.s = game.read();
        if (landed(n.s.d) != choice) return false;
        game.save(saved[k]);
    }
    return true;
}

void Search::punish(Node n, const Checkpoint& saved, const std::vector<uint32_t>& shared, Answer& answer)
{
    bestInBatch = nullptr;
    game.load(saved.state);
    bool caught = false;
    for (int i = 0; i < 115; ++i)
    {
        const bool common = i < int(shared.size());
        if (!common && canStart(n.s)) break;
        if (!locked(n.s.d)) break;
        const auto hits = n.line.hits.size();
        const auto& p = n.s.p;
        const auto pad = common ? shared[i] : p.action == 0xa8 ? stick(80*p.facing,0) : 0;
        if (!step(n,pad)) return;
        if (hits != n.line.hits.size()) caught = true;
        if (n.line.ko) break;
    }
    if (caught)
        collect(n,answer.links,&answer.results);
    else if (landed(n.s.d) != Tech::Recorded && canStart(n.s))
        expand(n,answer.links,&answer.results,opt.reaction < 10 ? 40 : 24,true);
}

bool Search::bundle(std::array<Answer,4>& answers)
{
    for (auto& a : answers)
    {
        std::stable_sort(a.results.begin(),a.results.end(),[](const auto& x,const auto& y){ return x.value() > y.value(); });
        for (const auto& option : a.results)
        {
            if (option.value() <= a.bestCandidate) break;
            Line line;
            if (!verify(option,line)) continue;
            // Verification may find a KO during the launch. Compare
            // candidates and verified finishes on their own scales.
            a.bestCandidate = option.value();
            if (a.best.hits.empty() || line.score() > a.best.score())
                a.best = std::move(line);
            break;
        }
        if (a.best.hits.empty()) return false;
    }
    QJsonArray branches;
    std::string key = "T";
    int value = 0;
    const auto& first = answers.front().best;
    for (const auto& a : answers)
    {
        const auto& line = a.best;
        const int cut = std::min({line.techFrame+opt.reaction,int(line.inputs.size()),int(first.inputs.size())});
        for (int i = 0; i < cut; ++i)
            if (line.inputs[i].player != first.inputs[i].player) return false;
        for (const auto& h : line.hits) if (h.newMove) key += char(h.move);
        key += '/';
        value += line.score();
        branches.append(encode(line));
    }
    if (!printed.count(key) || printed[key] < value)
    {
        send("COMBO",{{"branches",branches}});
        printed[key] = value;
    }
    return true;
}

void Search::chase()
{
    if (landings.empty()) return;
    chasing = true;
    progress();
    // Try to close the gap to the platform before the reaction. Aim near
    // the middle: a plan that only covers one roll is not a result.
    auto rank = [](const Node& n) {
        return n.damage()*10 - int(std::abs(n.s.d.x-n.s.p.x)+std::abs(n.s.d.y-n.s.p.y)) / 2;
    };
    std::stable_sort(landings.begin(),landings.end(),[&](const auto& a, const auto& b){ return rank(a)>rank(b); });
    const int end = game.frames + (printed.empty() ? 16000 : 10500);
    stopAt = end;
    int found = 0;
    for (const auto& landing : landings)
    {
        if (outOfTime() || found >= 2) break;
        std::array<Checkpoint,4> saved;
        std::array<Node,4> roots;
        if (!prepare(landing,roots,saved)) continue;

        const int delay = std::min(opt.reaction,18);
        const int dir = sign(landing.s.d.x-landing.s.p.x);
        const int distance = int(std::abs(landing.s.d.x-landing.s.p.x));
        const int run = std::clamp(int(landing.s.body.runSpeed),20,100);
        // Determine how much of the reaction window is already consumed
        // by a grounded attack. Trying to run during those locked frames
        // would repeat the exact same punish search for every direction.
        game.load(saved[0].state);
        Node neutral = roots[0];
        int busy = 0;
        while (busy < delay && neutral.s.p.action >= 0xbe && neutral.s.p.action <= 0xd0 &&
               !neutral.s.p.air && step(neutral,0)) ++busy;
        const int dash = std::clamp(distance/run-5,0,delay-busy);
        std::vector<std::vector<uint32_t>> ideas;
        auto approach = [&](int frames, int x, int wait = 0){
            std::vector<uint32_t> pads(delay);
            for (int i = busy+wait; i < std::min(delay,busy+wait+frames); ++i) pads[i] = stick(x,0);
            if (std::find(ideas.begin(),ideas.end(),pads) == ideas.end()) ideas.push_back(std::move(pads));
        };
        approach(dash,80*dir);
        approach(0,0);
        approach(delay,80*dir);
        approach(dash-3,80*dir);
        approach(dash+3,80*dir);
        approach(delay,45*dir);
        approach(delay,80*dir,std::max(0,delay-busy-distance/run));
        approach(4,-80*dir);
        approach(5,80*dir);
        for (auto shared : ideas)
        {
            if (outOfTime()) break;
            std::array<Answer,4> answers;
            // Check the short in-place window and then the more distant
            // roll. Missing either rules out this entire shared prefix.
            punish(roots[0],saved[0],shared,answers[0]);
            if (answers[0].empty()) continue;
            if (opt.reaction > delay)
            {
                const auto& first = answers[0].results.empty() ? answers[0].links.front() : answers[0].results.front();
                for (int k = delay; k < opt.reaction; ++k)
                {
                    const int frame = landing.time()+k;
                    shared.push_back(frame < first.time() ? first.line.inputs[frame].player : 0);
                }
                answers[0] = {};
                punish(roots[0],saved[0],shared,answers[0]);
                if (answers[0].empty()) continue;
            }
            for (int i : {dir > 0 ? 2 : 1,dir > 0 ? 1 : 2,3})
            {
                punish(roots[i],saved[i],shared,answers[i]);
                if (answers[i].empty() || outOfTime()) break;
            }
            if (std::any_of(answers.begin(),answers.end(),[](const auto& a){ return a.empty(); })) continue;

            // A punish is an ordinary node: pursue up to the same nine
            // connected moves independently in *each* branch. No branch
            // can relax the opener, second move, finisher or hit limit.
            bool complete = bundle(answers);
            for (auto& answer : answers)
            {
                if (answer.links.empty() || outOfTime()) continue;
                stopAt = std::min(end,game.frames+2800);
                follow(beam(answer.links,3),&answer.results);
                stopAt = end;
                if (answer.results.empty()) break;
                complete |= bundle(answers);
            }
            if (complete)
            {
                ++found;
                break;
            }
        }
    }
}

}

bool FindCombos(EmulatorProxy& core, const KrecData& data, const PracticeArchive& archive,
                const std::filesystem::path& rom, const QString& config, std::string* error)
{
    auto fail = [&](const char* reason){ if (error) *error = reason; return false; };
    const auto json = QJsonDocument::fromJson(config.toUtf8()).object();
    Options opt;
    if (!settings(json,opt)) return fail("Invalid Combo Finder settings.");
    const int player = json["player"].toInt(-1), opponent = json["opponent"].toInt(-1);
    const int record = json["record"].toInt(-1);
    const int n = data.header.numPlayers;
    if (n < 2 || n > 4 || player < 0 || player >= n || opponent < 0 || opponent >= n ||
        player == opponent || record < 1 || record >= data.totalInputFrames ||
        data.inputData.size() != size_t(data.totalInputFrames)*4*n)
        return fail("Choose two active ports and a frame in the match.");
    QFile file(rom);
    QCryptographicHash hash(QCryptographicHash::Md5);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) ||
        archive.digest() != QString::fromLatin1(hash.result().toHex())) return fail("Combo Finder ROM mismatch.");
    Game game{core,archive,player,opponent,record};
    game.sampler.variant = practice::identify(archive.digest().toStdString());
    if (int(game.sampler.variant) == 0) return fail("Unsupported game.");
    auto hook = core.replayBoundary();
    if (!hook) return fail("The bundled emulator core is required.");
    InitializePifReplay(&data);
    core.setPifCallback(PifReplayCallback);
    hook([](const uint32_t* words,size_t bytes){ ram = words; length = bytes; });
    Search solver{game,opt};
    RollbackCallbacks callbacks{&solver, [](void*){ return 1; }, [](void* ctx){
        Search& search = *static_cast<Search*>(ctx);
        try { search.run(); }
        catch (const std::exception& e) { search.error = e.what(); }
        return 0;
    },nullptr,nullptr,0};
    const auto result = core.coreDoCommand(M64CMD_ROLLBACK_EXECUTE,0,&callbacks);
    hook(nullptr);
    ram = nullptr;
    if (!solver.error.empty()) return fail(solver.error.c_str());
    if (result != M64ERR_SUCCESS || !solver.success) return fail("Cannot run Combo Finder on this system.");
    return true;
}
}
