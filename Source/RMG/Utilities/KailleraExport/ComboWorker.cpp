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
    int time() const { return int(line.inputs.size()); }
    int moves() const { return guard.moves; }
    int damage() const { return line.hits.empty() ? 0 : line.hits.back().damage; }
    Move last() const { return line.hits.empty() ? Other : line.hits.back().move; }
    int value() const { return 50000*line.ko + damage()*100 + moves()*8 - time(); }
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
    const float distance = std::abs(d.x-p.x) + .55f*std::abs(d.y-p.y);
    const int margin = int(d.stun+d.hitlag) - int(std::max(0.f,distance-300)/45);
    return std::min(35,margin)*5 + n.damage()*2 + n.moves()*12 - n.time()/8;
}

// Diversify the beam by landed moves first, then keep alternate positions
// and timings for the same string. Do not keep a savestate per proposal.
Nodes beam(Nodes& all, size_t width)
{
    std::stable_sort(all.begin(),all.end(),[](const auto& a,const auto& b){ return promise(a) > promise(b); });
    std::set<std::tuple<std::string,int,int,int,int,int>> seen;
    std::map<std::string,int> counts;
    Nodes result;
    for (int quota : {1,2,4,8})
        for (const auto& n : all)
        {
            if (result.size() >= width) return result;
            auto key = sequence(n);
            const auto& s = n.s;
            if (counts[key] >= quota || !seen.emplace(key,int((s.d.x-s.p.x)/125),int((s.d.y-s.p.y)/140),
                s.d.stun/4,sign(s.p.vy),s.p.facing).second) continue;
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
    int startDamage = 0;
    bool success = false;
    bool chasing = false;
    std::map<std::string,int> printed;
    Nodes landings;
    Node fallback;
    int stopAt = 0;

    Search(Game& game,const Options& options) : game(game),opt(options) {}

    bool outOfTime() const { return game.frames >= stopAt; }

    void progress(bool done = false)
    {
        if (done || !update.isValid() || update.elapsed() > 400)
        {
            send("SEARCH",{{"trials",trials},{"frames",game.frames},{"chasing",chasing},{"done",done}});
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
        if (after.d.action <= 3 || after.d.stocks < before.stocks) n.line.ko = true;
        return true;
    }

    bool goals(const Node& n) const
    {
        return n.moves() && (n.moves() >= 2 || opt.second == Any) && matches(opt.finish,n.last());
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
        for (int i = 0; i < n.time(); ++i)
        {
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
            if (now.d.action <= 3 || now.d.stocks < d.stocks) ko = true;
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
            if (!now.d.present || !now.p.present) break;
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
        return true;
    }

    void publish(const Node& n)
    {
        if (!goals(n) || !n.time()) return;
        if (n.moves() == 1 && !n.line.ko)
        {
            if (n.damage() && (!fallback.time() || n.value() > fallback.value())) fallback = n;
            return;
        }
        const auto key = sequence(n);
        if (printed.count(key) && printed[key] >= n.value()) return;
        if (printed.size() >= 90 && n.value() < 3000) return;
        Line line;
        if (!verify(n,line)) return;
        printed[key] = n.value();
        send("COMBO",{{"branches",QJsonArray{encode(line)}}});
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

    void collect(const Node& n, Nodes& next, Nodes* results)
    {
        if (goals(n))
        {
            if (!results) publish(n);
            else if (n.time() > n.line.techFrame && n.line.hits.back().frame > n.line.techFrame)
                results->push_back(n);
        }
        if (n.moves() < maxMoves && !n.line.ko && canStart(n.s) && locked(n.s.d) &&
            landed(n.s.d) == Tech::Recorded && n.time() < maxLength-4)
            next.push_back(n);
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
            else if (p.air && !p.hitlag)
            {
                pad = stick(plan.drift,0);
                if (plan.fast && p.vy < 0)
                {
                    if (!fast) pad = stick(0,-80);
                    fast = true;
                    if (p.action >= 0xd1 && p.action <= 0xd5 && falling++ % 4 == 0) pad |= Z;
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
            if (canEscape) break;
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

    void expand(const Node& root, Nodes& next, Nodes* results, int count, bool current = false)
    {
        const bool opening = !root.moves() && !locked(root.s.d);
        if (!current) game.restore(root.line,root.time());
        Checkpoint here;
        game.save(here);
        const auto path = forecast(root,opening);
        Move required = root.moves() == 0 ? opt.first : root.moves() == 1 ? opt.second : Any;
        if (required == Continue) required = Any;
        if (root.moves() == maxMoves-1 && opt.finish != Any) required = opt.finish;
        auto attempt = [&](const Node& start, const Checkpoint& checkpoint,
                           const std::vector<Fighter>& track, int width)
        {
            for (const auto& plan : propose(start.s,track,required,opt.finish,width,opening))
            {
                if (outOfTime()) break;
                game.load(checkpoint.state);
                trial(start,plan,next,results,opening,int(track.size())-1);
                progress();
            }
        };
        attempt(root,here,path,count);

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
                attempt(ground,landed,{path.begin()+wait,path.end()},width);
                break;
            }
            if (!tapped || !specific) break;
        }
    }

    void follow(Nodes roots, Nodes* results)
    {
        for (int depth = 0; depth < maxMoves && !roots.empty() && !outOfTime(); ++depth)
        {
            Nodes next;
            for (const auto& n : roots)
            {
                if (outOfTime()) break;
                const bool first = !n.moves();
                const bool goal = n.moves() == 1 && opt.second != Any;
                const bool punish = landed(n.s.d) != Tech::Recorded;
                expand(n,next,results,first ? 164 : punish ? 72 : goal ? 60 : chasing ? 20 : 36);
            }
            roots = beam(next,chasing ? 3 : 9);
        }
    }

    struct Answer
    {
        Nodes links, results;
        Line best;
        int value = -1;
        bool empty() const { return links.empty() && results.empty(); }
    };

    bool prepare(Node& n, Tech choice, Checkpoint& saved);
    void punish(Node n, const Checkpoint& saved, const std::vector<uint32_t>& shared, Answer& answer);
    bool bundle(std::array<Answer,4>& answers);
    void chase();

    void run()
    {
        progress();
        game.seek(opt.first == Continue);
        stopAt = 48000;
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
bool Search::prepare(Node& n, Tech choice, Checkpoint& saved)
{
    const int t = n.time();
    n.line.tech = choice;
    n.line.techFrame = t;
    n.guard.chased = true;
    if (choice != Tech::Miss)
    {
        const int x = choice == Tech::Left ? -80 : choice == Tech::Right ? 80 : 0;
        for (int i = std::max(n.line.hits.back().frame,t-4); i < t; ++i)
        {
            auto& pad = n.line.inputs[i].opponent;
            if (pad) continue;
            pad = stick(x,0) | ((t-i)%2 ? Z : 0);
        }
    }
    game.restore(n.line,t);
    n.s = game.read();
    if (landed(n.s.d) != choice) return false;
    game.save(saved);
    return true;
}

void Search::punish(Node n, const Checkpoint& saved, const std::vector<uint32_t>& shared, Answer& answer)
{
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
        expand(n,answer.links,&answer.results,64,true);
}

bool Search::bundle(std::array<Answer,4>& answers)
{
    for (auto& a : answers)
    {
        std::stable_sort(a.results.begin(),a.results.end(),[](const auto& x,const auto& y){ return x.value() > y.value(); });
        for (const auto& option : a.results)
        {
            if (option.value() <= a.value) break;
            Line line;
            if (!verify(option,line)) continue;
            a.value = option.value();
            a.best = std::move(line);
            break;
        }
        if (a.value < 0) return false;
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
        value += a.value;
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
    static constexpr Tech choices[]{Tech::InPlace,Tech::Left,Tech::Right,Tech::Miss};
    const int end = game.frames + 32000;
    stopAt = end;
    int found = 0;
    for (const auto& landing : landings)
    {
        if (outOfTime() || found >= 3) break;
        std::array<Checkpoint,4> saved;
        std::array<Node,4> roots;
        bool valid = true;
        for (int i = 0; i < 4; ++i)
        {
            roots[i] = landing;
            if (!prepare(roots[i],choices[i],saved[i])) { valid = false; break; }
        }
        if (!valid) continue;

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
                stopAt = std::min(end,game.frames+4500);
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
