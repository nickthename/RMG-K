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
#include <limits>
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
    Motion motion;
    Difficulty level = Difficulty::Easy;
    bool edge = false;
    int effort = 0;
    int time() const { return int(line.inputs.size()); }
    int moves() const { return guard.moves; }
    int damage() const { return line.hits.empty() ? 0 : line.hits.back().damage; }
    Move last() const { return line.hits.empty() ? Other : line.hits.back().move; }
    int value() const { return line.score(); }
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
    // A route worth extending still needs a reachable next hit. Keep
    // pressure toward either edge, including approaches from center.
    const float pressure = std::clamp(n.line.distance/640.f,-10.f,6.f);
    const float score = pressure + .40f*gap - distance/180 + mobility + reach - late/110
                        + (n.edge ? 10 : -.13f*chase);
    return int(score*100) - n.time()*2 - n.effort*130;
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
    const bool practical;
    std::string error;
    QElapsedTimer update;
    int trials = 0;
    int projected = 0;
    int checks = 0, checkFrames = 0;
    int startDamage = 0;
    bool success = false;
    bool chasing = false;
    // Keep the best score at each difficulty limit. One easy version
    // and one very strong TAS version mustn't obscure a stronger Medium
    // version. The unrestricted search uses only the last slot.
    struct Best
    {
        int score = std::numeric_limits<int>::min();
        int safeAt = 0;
        bool beats(int potential,int frame) const
        {
            return score >= potential-5 || (safeAt && frame+6 >= safeAt);
        }
    };
    using Rankings = std::array<Best,int(Difficulty::TAS)+1>;
    std::map<std::string,Rankings> printed;
    std::map<std::pair<std::string,Difficulty>,Node> alternatives;
    bool safeFinish = false;
    int bestPosition = -1, recoveryFrames = 0;
    Arena stage;
    Nodes landings;
    Node fallback, origin;
    int stopAt = 0;
    int practiceFrames = 0, aerialFrames = 0;
    struct Example
    {
        Line line;
        Execution rating;
        Difficulty best;
        std::vector<Line> timings;
        bool triedOriginal = false;
        bool triedAerial = false;
    };
    std::map<std::string,Example> examples;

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
    std::unique_ptr<Checkpoint> lastHit, escape;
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

    Search(Game& game,const Options& options,bool practical) : game(game),opt(options),practical(practical) {}

    // Local timing tests are extra work. They must not shorten the search
    // just because an earlier candidate happened to need more tests.
    int spent() const { return game.frames-checkFrames; }
    bool outOfTime() const { return spent() >= stopAt; }

    void progress(bool done = false)
    {
        if (done || !update.isValid() || update.elapsed() > 400)
        {
            send("SEARCH",{{"trials",trials},{"projected",projected},{"frames",game.frames},{"checks",checks},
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
        if (practical) n.motion.observe(n.s,after,n.time());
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

    struct Approach { float dx = 0, climb = 0; };

    static Approach nearestFloor(const Arena& arena, float x, float y)
    {
        float best = 1e9f;
        Approach aim;
        for (const auto& f : arena.floors)
        {
            const float margin = std::min(180.f,(f.right-f.left)*.4f);
            const float land = std::clamp(x,f.left+margin,f.right-margin);
            const float climb = f.height(land)-y;
            const float cost = std::abs(land-x)+1.5f*std::max(0.f,climb);
            if (cost >= best) continue;
            best = cost;
            aim = {land-x,climb};
        }
        return aim;
    }

    static uint32_t homePad(const Position& s, const Arena& arena)
    {
        if (!s.p.air) return 0;
        const auto [dx,dy] = nearestFloor(arena,s.p.x+6*s.body.vx,s.p.y);
        uint32_t pad = std::abs(dx) > 50 ? stick(sign(dx)*80,0) : 0;
        if (s.body.jumps > 0 && canStart(s) && s.p.vy <= 0 && dy > 7*s.p.vy-120 &&
            (std::abs(dx) > 180 || dy > 0)) pad |= C;
        return pad;
    }

    // A spike that strands the attacker below a ledge should not come
    // first. After the last hit, try steering back and using a remaining
    // jump. Keep a changed ending only if the same KO occurs on the same
    // frame, with no further hit and a demonstrated landing.
    void recover(Line& line, const Position& end, int start, bool saved, bool gentle)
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
            const uint32_t pad = homePad(s,stage);
            if (i >= line.koFrame) inputs.push_back({});
            inputs[i].player = gentle ? steer(inputs,i,pad) : pad;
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

    // Test neighboring timings from just before the command. Move
    // the attacker's remaining inputs together so a directional press
    // keeps its stick and a jump keeps its duration. The target still
    // uses the recorded DI. Only require this link, not the later route
    // or exactly the same damage, position or frame of impact.
    std::unique_ptr<Checkpoint> beforePress;
    enum class Window { Open, Sensitive, Narrow, Precision, Exact };
    std::map<std::vector<uint64_t>,Window> windows;
    Window window(const Line& line, int from, int index, const Hit& hit, const Position& before)
    {
        // Shared prefixes (including both controllers) have identical
        // timing windows. Do not retest them for every later finisher.
        std::vector<uint64_t> key{uint64_t(from),uint64_t(index),uint64_t(hit.frame),uint64_t(hit.move)};
        for (int i = 0; i < std::min(int(line.inputs.size()),hit.frame+2); ++i)
            key.push_back(uint64_t(line.inputs[i].player)<<32 | line.inputs[i].opponent);
        auto it = windows.find(key);
        if (it != windows.end()) return it->second;
        const int x = int8_t(line.inputs[index].player>>8);
        const int start = game.frames;
        if (!beforePress) beforePress = std::make_unique<Checkpoint>();
        game.save(*beforePress);
        auto connects = [&](int shift, int adjust) {
            ++checks;
            auto s = before;
            for (int i = from; i < hit.frame+std::max(0,shift); ++i)
            {
                if (!locked(s.d)) break;
                // Waiting holds the previous input. Moving earlier drops
                // samples immediately before the press, not the press.
                const int at = i < index + std::min(0,shift) ? i : std::max(index-1,i-shift);
                auto pad = at < int(line.inputs.size()) ? line.inputs[at].player : 0;
                if (adjust && i >= index)
                {
                    if (int8_t(pad>>8) != x || (pad & (A|B|R))) adjust = 0;
                    else pad = (pad & ~0xff00u) | stick(x+adjust,0);
                }
                game.step({pad,i < hit.frame ? line.inputs[i].opponent : 0});
                const auto next = game.read();
                if (!next.p.present || !next.d.present || next.p.action <= 9 || next.p.damage > s.p.damage)
                    return false;
                if (next.d.damage > s.d.damage ||
                    (next.victim.damageCount != s.victim.damageCount && next.d.hits > s.d.hits))
                    return next.victim.damagePlayer == game.player && attack(next.victim.damageId) == hit.move &&
                           (next.victim.instance != before.victim.instance || attack(before.victim.damageId) != hit.move);
                if (landed(s.d) == Tech::Recorded && landed(next.d) != Tech::Recorded) break;
                s = next;
            }
            return false;
        };
        auto test = [&](int offset, int adjust = 0) {
            const bool result = connects(offset,adjust);
            game.load(beforePress->state);
            return result;
        };
        // Three contiguous timings are enough to avoid a penalty. A
        // first-actionable-frame press can have plenty of room after it.
        Window result = Window::Open;
        if (test(1))
        {
            if (!test(2) && !test(-1)) result = Window::Narrow;
        }
        else if (!test(-1)) result = Window::Exact;
        else if (index-from < 2 || !test(-2)) result = Window::Narrow;
        // A partial walk or drift can have generous timing yet require
        // a very specific deflection. Try 10% of the gate either way,
        // without retiming the attack or changing its directional input.
        if (result != Window::Exact && std::abs(x) >= 30 && std::abs(x) <= 55 &&
            !(line.inputs[index].player & (A|B|R)) && index+1 < hit.frame &&
            int8_t(line.inputs[index+1].player>>8) == x && int8_t(line.inputs[index-1].player>>8) != x)
        {
            const bool more = test(0,8), less = test(0,-8);
            if (!more && !less) result = Window::Precision;
            else if (more != less && result == Window::Open) result = Window::Sensitive;
        }
        checkFrames += game.frames-start;
        windows.emplace(std::move(key),result);
        return result;
    }

    // Try the defender's own remaining jumps and special from the first
    // interrupt, not from the end of a neutral fall. The original clip
    // stays intact; none of these speculative inputs count as a true KO.
    void testRecovery(Line& line, const Arena& arena)
    {
        const auto start = game.read();
        const auto character = start.d.character;
        const bool multi = character == 8 || character == 10;
        const bool noLift = character == 6 || character == 10;
        enum RecoveryPath { JumpNow, DriftFirst, Vertical, SpecialFirst, Reach, Deep, Quick, Rising, LongDrift };
        std::set<std::vector<uint32_t>> losses;
        int lateSpecial = -1;
        for (auto path : {JumpNow,DriftFirst,Vertical,SpecialFirst,Reach,Deep,Quick,Rising,LongDrift})
        {
            if (noLift && path >= SpecialFirst) continue;
            if (path == LongDrift && (lateSpecial < 0 || character >= 11)) continue;
            // Low recoveries can require using up-B on the way up,
            // well before the double jump peaks. Test two such timings
            // when the defender still has a regular double jump.
            const int jumpCancel = path == Quick ? 6 : path == Rising ? 12 : 0;
            if (jumpCancel && (multi || !start.victim.jumps || character >= 11)) continue;
            // A high launch leaves time to drift closer. Try spending
            // up-B about seven frames of free fall below the target floor.
            const int delay = path == DriftFirst ? 6 : (path == Reach || path == Vertical) ? 12 : 0;
            const float climb = path == Deep ? 7*start.victim.fall : path == DriftFirst ? 300.f : -60.f;
            if (path != JumpNow) game.load(escape->state);
            auto s = start;
            int sinceJump = 999, special = -1;
            std::vector<uint32_t> inputs;
            ++checks;
            for (int t = 0; t < 210; ++t)
            {
                const auto& d = s.d;
                const auto& v = s.victim;
                const auto [dx,dy] = nearestFloor(arena,d.x,d.y);
                const int dir = sign(dx);
                const float vy = d.vy+v.launchY;
                uint32_t pad = std::abs(dx) > 35 ? stick(80*dir,0) : 0;
                // Some characters benefit from carrying their launch
                // higher before spending a jump, others need one now.
                const bool jump = v.jumps > 0 && path != SpecialFirst && sinceJump >= (multi ? 12 : 6) &&
                    (!delay || (vy <= 0 && t >= delay) || dy > 280) &&
                    (sinceJump > 90 || vy <= 0);
                const bool reachedHeight = dy > climb || (path == Reach && std::abs(dx) > 650);
                const bool specialReady = jumpCancel ? sinceJump == jumpCancel :
                    sinceJump > 6 && vy <= 0 && reachedHeight;
                const bool useSpecial = path == LongDrift ? t == lateSpecial :
                                        path == SpecialFirst || (!v.jumps && specialReady);
                if (special >= 0)
                {
                    // Aim Fire Fox after charging and give Quick Attack
                    // a neutral followed by a second direction.
                    const int age = t-special;
                    if (character == 1)
                        pad = dy > std::abs(dx) ? stick(24*dir,80) :
                              dy > -180 ? stick(63*dir,55) : stick(80*dir,0);
                    if (character == 9)
                        pad = age < 9 ? stick(46*dir,70) : age < 14 ? 0 : stick(80*dir,0);
                }
                else if (jump && t%2 == 0)
                {
                    pad |= C;
                    sinceJump = 0;
                }
                else if (character == 10 && path == Vertical && !v.jumps && t%42 == 0)
                    pad |= B; // Pound can extend Jigglypuff's horizontal reach.
                else if (!noLift && useSpecial)
                {
                    pad = B | stick(dir*(path == Vertical ? 18 : 48),75);
                    special = t;
                    // A few more drift frames can make the difference
                    // between landing and passing under the platform.
                    // Time this from the first low attempt, as the nearest
                    // floor can change abruptly during the descent.
                    if (path == Deep) lateSpecial = t+3;
                }
                ++sinceJump;
                inputs.push_back(pad);
                game.step({homePad(s,arena),pad});
                s = game.read();
                if (!s.d.present || !s.p.present || s.d.damage > start.d.damage || s.d.hits > start.d.hits)
                    return;
                if (s.p.action <= 9 || s.p.stocks < start.p.stocks)
                {
                    // This route lost the attacking stock before we could
                    // evaluate the defender's return. Don't credit a kill.
                    line.attackerAtRisk = true;
                    return;
                }
                if (s.d.action <= 3 || s.d.stocks < start.d.stocks)
                {
                    if (losses.insert(std::move(inputs)).second) ++line.attempts;
                    break;
                }
                if (!s.d.air || s.d.action == 0x54 || s.d.action == 0x55)
                {
                    ++line.attempts;
                    line.recovery = Recovery::Recovered;
                    return;
                }
                if (t == 209) return; // a timeout is inconclusive
            }
        }
        // PK Thunder needs a steered loop. Unknown Remix specials and
        // characters with unusual recoveries must not get a false verdict.
        if (character < 11 && (line.attempts >= 2 || (character == 6 && !start.victim.jumps)))
            line.recovery = Recovery::Failed;
    }

    // Rewind to the user's original checkpoint, not a trial checkpoint.
    // The exact two tracks sent to the viewer must reproduce each hit and
    // each selected tech. Refuse a line with gaps or late excess multihits.
    bool verify(const Node& n, Line& result, Execution& rating, bool simplified = false)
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
        bool measured = false, probe = false;
        Arena finishStage;
        auto measure = [&](int frame) {
            if (measured || frame < line.hits.back().frame || ko ||
                (locked(prev.d) && landed(prev.d) == Tech::Recorded)) return;
            measured = true;
            finishStage = game.sampler.arena(ram,length);
            result.distance = stageDistance(finishStage,prev.d.x,prev.d.y);
            if (!prev.d.air || landed(prev.d) != Tech::Recorded) result.distance = std::min(0,result.distance);
            // Keep recovery checks independent of the combo beam. A
            // failed return can take nine complete trajectories. Leave
            // room to test later routes even after several such launches.
            if (result.distance > 0 && recoveryFrames < 24000)
            {
                if (!escape) escape = std::make_unique<Checkpoint>();
                game.save(*escape);
                probe = true;
            }
        };
        result = line;
        result.distance = 0;
        // A plan drifts after contact to set up a possible next move.
        // When ending the route here, steer back instead. Only change the
        // suffix after the last hit and the shared tech reaction window.
        const bool guide = !line.ko && n.line.distance > 0 && !possibleKO(n.s,stage);
        Window strictest = Window::Open;
        int cue = 0;
        Motion motion;
        for (int i = 0; i < n.time(); ++i)
        {
            measure(i);
            if (i == start && prev.p.air && (line.ko || possibleKO(n.s,stage)))
            {
                if (!lastHit) lastHit = std::make_unique<Checkpoint>();
                game.save(*lastHit);
                saved = true;
            }
            const auto& d = prev.d;
            // Test attacks, jumps and directional changes between two
            // contacts. Count only the tightest window per new move.
            // Don't retime a recorded opener or an extra hit of a drill.
            if (next > 0 && next < line.hits.size() && line.hits[next].newMove &&
                i+1 < line.hits[next].frame && strictest != Window::Exact && locked(d) &&
                (line.techFrame < 0 || i >= line.techFrame || line.hits[next].frame < line.techFrame))
            {
                const int from = std::max(line.hits[next-1].frame, i >= line.techFrame ? line.techFrame : -1);
                for (int k = i == from ? i+1 : i+2; k <= i+2 && k < line.hits[next].frame; ++k)
                {
                    const auto press = line.inputs[k].player, held = line.inputs[k-1].player;
                    const bool button = (press & ~held & (A|B|C|R)) != 0;
                    const bool steer = std::abs(int8_t(press>>8)-int8_t(held>>8)) >= 32 ||
                                       std::abs(int8_t(press)-int8_t(held)) >= 50;
                    if (!button && !steer) continue;
                    const auto slack = window(line,i,k,line.hits[next],prev);
                    if (slack > strictest) { strictest = slack; cue = k+1; }
                    if (strictest == Window::Exact) break;
                }
            }
            if (guide && i >= start) result.inputs[i].player = steer(result.inputs,i,homePad(prev,stage));
            game.step(result.inputs[i]);
            const auto now = game.read();
            motion.observe(prev,now,i+1);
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
                if (strictest == Window::Exact) motion.execution.note(Execution::TightLink,cue);
                if (strictest == Window::Precision) motion.execution.note(Execution::Precision,cue);
                if (strictest == Window::Narrow) motion.execution.note(Execution::Narrow,cue);
                if (strictest == Window::Sensitive) motion.execution.note(Execution::Sensitive,cue);
                strictest = Window::Open;
            }
            if (now.d.action <= 3 || now.d.stocks < d.stocks)
            {
                if (!locked(d)) return false;
                ko = true;
            }
            prev = now;
        }
        if (next != line.hits.size() || ko != line.ko || sawTech != (line.tech != Tech::Recorded)) return false;
        result.conditional = conditional;
        // See the last launch in the viewer. The result stops counting at
        // the first escape. Don't turn a later fall or missed tech into a KO.
        bool free = false;
        for (int j = 0; !ko && j < 110 && result.inputs.size() < maxLength; ++j)
        {
            measure(int(result.inputs.size()));
            if (!locked(prev.d) || landed(prev.d) != Tech::Recorded) free = true;
            if (free && j >= 24) break;
            const int at = int(result.inputs.size());
            const auto pad = guide && at >= start ? steer(result.inputs,at,homePad(prev,stage)) : 0u;
            game.step({pad,0});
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
            result.inputs.push_back({pad,0});
            ko = now.d.action <= 3 || now.d.stocks < prev.d.stocks;
            if (ko && !free) result.ko = true;
            prev = now;
        }
        if (result.ko)
        {
            result.distance = 0;
            recover(result,prev,start,saved,practical || simplified);
        }
        else if (probe)
        {
            const int before = game.frames;
            game.load(escape->state);
            testRecovery(result,finishStage);
            recoveryFrames += game.frames-before;
            checkFrames += game.frames-before;
        }
        rating = controls(result,motion.execution);
        return true;
    }

    bool improves(const std::string& key, Difficulty level, int score, int safeAt = 0)
    {
        auto& ranks = printed[key];
        auto first = ranks.begin()+int(practical ? level : Difficulty::TAS);
        if (first->score >= score) return false;
        for (auto it = first; it != ranks.end(); ++it)
        {
            it->score = std::max(it->score,score);
            if (safeAt && (!it->safeAt || safeAt < it->safeAt)) it->safeAt = safeAt;
        }
        safeFinish |= safeAt > 0;
        return true;
    }

    void publish(Node& n, bool flush = false)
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
        const int potential = checkKO ? Line::koScore(true,n.time()) : n.value();
        const auto it = printed.find(key);
        const int last = n.line.hits.back().frame;
        const bool beaten = it != printed.end() && it->second.back().beats(potential,last);
        if (beaten && !practical)
        {
            // A faster KO can demand impossible inputs. Preserve distinct
            // setups for the same finish so we can relax them independently.
            auto found = examples.find(key);
            if (checkKO && found != examples.end() && found->second.line.returned &&
                found->second.best > Difficulty::Medium && found->second.timings.size() < 4)
            {
                auto& ex = found->second;
                const auto sameSetup = [&](const Line& other) {
                    return other.hits.size() == n.line.hits.size() &&
                        std::equal(other.hits.begin(),other.hits.end()-1,n.line.hits.begin(),
                            [](const Hit& a,const Hit& b){ return a.frame == b.frame; });
                };
                if (!sameSetup(ex.line) && std::none_of(ex.timings.begin(),ex.timings.end(),sameSetup))
                    ex.timings.push_back(n.line);
            }
            return;
        }
        if (beaten && it->second[int(n.level)].beats(potential,last)) return;
        // Keep the leader visible as the search progresses. Verifying
        // every weaker permutation immediately would replay the same
        // long prefix hundreds of times before getting to later moves.
        if (!flush && (beaten || (!checkKO && n.value() <= bestPosition)))
        {
            auto& other = alternatives[{key,n.level}];
            if (!other.time() || n.value() > other.value()) other = n;
            return;
        }
        Line line;
        Execution rating;
        if (!verify(n,line,rating)) return;
        if (n.moves() == 1 && !line.ko)
        {
            if (n.damage() && (!fallback.time() || n.value() > fallback.value())) fallback = n;
            return;
        }
        if (practical)
        {
            // Carry measured timing windows into the next layer of the
            // beam. Recovery steering after a KO isn't part of a prefix.
            for (auto factor : {Execution::TightLink,Execution::Precision,Execution::Narrow,Execution::Sensitive})
                n.motion.execution.evidence[factor] = rating.evidence[factor];
            const auto prefix = controls(n.line,n.motion.execution);
            n.level = prefix.level();
            n.effort = prefix.effort();
        }
        if (!improves(key,rating.level(),line.score(),line.returned ? last : 0)) return;
        bestPosition = std::max(n.value(),bestPosition);
        send("COMBO",{{"branches",QJsonArray{encode(line,rating)}}});
        if (!practical && n.moves() > 1)
        {
            if (rating.level() <= Difficulty::Medium) examples.erase(key);
            else
            {
                auto& example = examples[key];
                example = {std::move(line),rating,rating.level(),{}};
                if (example.line.returned)
                {
                    simplify(example,example.line,10500);
                    // Try one release or falling aerial while this KO is
                    // fresh. Save individual edits for the ranked pass.
                    simplifyAerials(example,true);
                }
            }
        }
    }

    // When the opener is fixed, diversity starts at the first free
    // follow-up. Keep the best exits and leave room for other approaches.
    std::string family(const std::string& key) const
    {
        return key.substr(0,opt.first == Any ? 1 : opt.second == Any ? 2 : 3);
    }

    void finishResults()
    {
        Nodes finals;
        for (auto& pair : alternatives) finals.push_back(std::move(pair.second));
        std::stable_sort(finals.begin(),finals.end(),[](const auto& x,const auto& y){ return x.value() > y.value(); });
        std::map<std::string,int> starts, setups;
        auto count = [&](const std::string& key) {
            ++starts[family(key)];
            ++setups[key.substr(0,key.size()-1)];
        };
        for (const auto& [key,ranks] : printed) count(key);
        // Start with the strongest launches, capping minor variations
        // of the very same setup. Reserve places for other starts, then
        // fill any unused slots with the best remaining candidates.
        constexpr size_t limit = 28;
        for (int pass = 0; pass < 3; ++pass)
        {
            for (auto& n : finals)
            {
                if (!n.time()) continue;
                const auto key = sequence(n);
                const bool fresh = !printed.count(key);
                if (fresh)
                {
                    if (printed.size() >= limit) continue;
                    if (pass == 0 && (printed.size() >= 20 || setups[key.substr(0,key.size()-1)] >= 3)) continue;
                    if (pass == 1 && starts[family(key)] >= 2) continue;
                }
                publish(n,true);
                n = {};
                if (fresh && printed.count(key)) count(key);
                progress();
            }
        }
        // Retest the recorded moves from the original handoff. Keep
        // different executions when both actually produce the finish.
        std::vector<Example*> ranked;
        for (auto& [key,example] : examples) ranked.push_back(&example);
        std::stable_sort(ranked.begin(),ranked.end(),[](const auto* a,const auto* b) {
            return a->line.score() > b->line.score();
        });
        // Budget the alternative aerials separately. A very precise
        // first KO shouldn't displace easier routes from the deep beam.
        for (auto* example : ranked) simplifyAerials(*example,false);
        for (auto* example : ranked)
        {
            if (practiceFrames >= 15500) break;
            if (!example->triedOriginal) simplify(*example,example->line,15500);
            for (const auto& timing : example->timings)
                if (example->best > Difficulty::Medium) simplify(*example,timing,15500);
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
        if (practical)
        {
            const auto rating = controls(n.line,n.motion.execution);
            n.level = rating.level();
            if (n.level == Difficulty::TAS) return;
            n.effort = rating.effort();
        }
        n.line.distance = projectedDistance(n.s,stage);
        const bool extend = n.moves() < maxMoves && !n.line.ko && canStart(n.s) && locked(n.s.d) &&
                            landed(n.s.d) == Tech::Recorded && n.time() < maxLength-4;
        if (extend)
        {
            const auto& d = n.s.d;
            n.edge = d.air && d.stun >= 10 && !stage.floors.empty() &&
                     std::abs(d.x-n.s.p.x) < 580 && d.y-n.s.p.y < 1100 &&
                     std::none_of(stage.floors.begin(),stage.floors.end(),[&](const auto& f) {
                         return d.x >= f.left && d.x <= f.right && f.height(d.x) <= d.y;
                     });
            cache(n);
        }
        if (goals(n))
        {
            if (!results) publish(n);
            else if (n.time() > n.line.techFrame && n.line.hits.back().frame > n.line.techFrame)
                results->push_back(n);
        }
        if (extend && n.level != Difficulty::TAS) next.push_back(n);
    }

    // Aim for a single Z-cancel after contact, as the hit pause can
    // consume a press made on approach. A missed prediction is paid
    // for by the actual landing lag in this trial.
    bool nearFloor(const Position& s) const
    {
        const auto& p = s.p;
        const float x = p.x+4*s.body.vx;
        const float reach = -6*p.vy+21*s.body.gravity;
        for (const auto& floor : stage.floors)
        {
            if (x < floor.left || x > floor.right) continue;
            const float gap = p.y-floor.height(x);
            if (gap >= 0 && gap <= reach) return true;
        }
        return false;
    }

    // Follow the same moves from the actual handoff. Recreate the
    // defender's DI at each new contact, even when its frame or launch
    // direction changes. The old controller track is just a proposal.
    bool replayInputs(const Line& model, int last, const std::vector<uint32_t>& pads,
                      Line& line, Execution& rating, bool retime)
    {
        Node n = origin;
        game.load(game.root.state);
        bool cancelled = false, connected = false;
        ++trials;
        while (n.time() < std::min(maxLength,last+10) && n.line.hits.size() < model.hits.size())
        {
            if (n.moves() && !locked(n.s.d)) return false;
            const auto& p = n.s.p;
            auto pad = n.time() < last ? pads[n.time()] : 0u;
            // A falling aerial can land several frames earlier. Delay
            // its single landing cancel until after impact so hitlag
            // can't consume it. Discard old Z taps even after landing.
            if (retime) pad &= ~Z;
            if (!p.air || (pad & A)) cancelled = connected = false;
            if (p.air && p.action >= 0xd1 && p.action <= 0xd5)
            {
                pad &= ~Z;
                if (!cancelled && (!retime || connected) && p.vy < 0 && p.hitlag <= 1 && nearFloor(n.s))
                {
                    pad |= Z;
                    cancelled = true;
                }
            }
            const auto hit = n.line.hits.size();
            if (!step(n,pad)) return false;
            if (hit < n.line.hits.size())
            {
                if (model.hits[hit].move != n.line.hits[hit].move ||
                    model.hits[hit].newMove != n.line.hits[hit].newMove) return false;
                connected = true;
            }
            if (n.line.ko) break;
        }
        if (n.line.hits.size() != model.hits.size() || !goals(n)) return false;
        // Finish the last hit's DI before testing the launch and return.
        while (!n.line.ko && n.s.d.hitlag > 1)
            if (!step(n,0) || n.line.hits.size() != model.hits.size()) return false;
        n.line.distance = projectedDistance(n.s,stage);
        if (!verify(n,line,rating,true)) return false;
        if (model.returned) return line.returned;
        if (model.ko) return line.ko;
        return line.placement() >= model.placement() - 50;
    }

    int retry(Example& example, const Line& source, const std::vector<uint32_t>& pads, bool retime)
    {
        const int start = game.frames, before = spent();
        Line line;
        Execution rating;
        const bool valid = replayInputs(example.line,source.hits.back().frame,pads,line,rating,retime);
        checkFrames += spent()-before;
        progress();
        if (valid && rating.level() < example.best)
        {
            send("COMBO",{{"branches",QJsonArray{encode(line,rating)}}});
            example.best = rating.level();
        }
        return game.frames-start;
    }

    void simplifyAerials(Example& example, bool firstOnly)
    {
        constexpr int budget = 5500;
        if (example.best <= Difficulty::Medium || aerialFrames >= budget) return;
        auto options = aerialAlternatives(example.line);
        for (size_t i = example.triedAerial ? 1 : 0; i < options.size(); ++i)
        {
            aerialFrames += retry(example,example.line,options[i],true);
            example.triedAerial = true;
            if (firstOnly || aerialFrames >= budget || example.best <= Difficulty::Medium) break;
        }
    }

    void simplify(Example& example, const Line& source, int budget)
    {
        if (practiceFrames >= budget) return;
        const bool alternate = &source != &example.line;
        if (!alternate) example.triedOriginal = true;
        const int earlier = alternate || example.rating.times(Execution::QuickCancel) ? 3 : 0;
        std::vector<uint32_t> previous;
        for (const auto [coast,lead] : {std::pair{4,earlier}, {4,0}, {2,earlier}, {2,0}})
        {
            if (practiceFrames >= budget) break;
            auto pads = practiceInputs(source,coast,lead);
            if (pads == previous) continue;
            previous = std::move(pads);
            const auto best = example.best;
            practiceFrames += retry(example,source,previous,false);
            if (example.best <= Difficulty::Medium || (alternate && example.best < best)) break;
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
        bool fast = false, cancelled = false;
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
                if (t < press && plan.fast && p.air && p.vy < 0 && !fast && !(pad & C) &&
                    (!practical || press-t >= 3 || plan.move == Dair))
                {
                    pad = practical ? steer(n.line.inputs,n.time(),stick(0,-80)) : stick(0,-80);
                    fast = pad != 0;
                }
                else if (practical && t < press && !(pad & C)) pad = steer(n.line.inputs,n.time(),pad);
            }
            else if (p.air)
            {
                pad = stick(plan.drift,0);
                if (p.vy < 0 && p.hitlag <= 1)
                {
                    if (plan.fast && !fast) pad = stick(0,-80);
                    if (practical) pad = steer(n.line.inputs,n.time(),pad);
                    fast |= !practical || int8_t(pad) < -53;
                    if (p.action >= 0xd1 && p.action <= 0xd5 && (practical ?
                        connected && !cancelled && nearFloor(n.s) : p.hitlag == 1 || falling++ % 8 == 0))
                    {
                        pad |= Z;
                        cancelled = true;
                    }
                }
                else if (practical) pad = steer(n.line.inputs,n.time(),pad);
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

    std::vector<Batch> closers;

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

    enum class Pass { Follow, Finisher, Punish };
    void expand(const Node& root, Nodes& next, Nodes* results, int count, Pass pass,
                std::vector<Batch>* reserve = nullptr)
    {
        const bool opening = !root.moves() && !locked(root.s.d);
        // The punish starts in the live state after the shared reaction.
        if (pass != Pass::Punish) restore(root);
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
        const int more = pass == Pass::Follow && !chasing && root.moves() ? 24 : 0;
        auto plans = propose(root.s,path,required,opt.finish,count+extra+more,opening,stage,&projected,opt.limit,practical);
        if (practical)
            for (auto& plan : plans) prepareStick(plan.pads);
        const int window = int(path.size())-1;
        if (int(plans.size()) > count+extra)
        {
            // Keep the normal setup search intact. Save high-pressure
            // attacks that lost out on frame advantage for a closing pass.
            auto first = plans.begin()+count+extra;
            std::stable_sort(first,plans.end(),[](const auto& a,const auto& b){ return a.pressure > b.pressure; });
            std::vector<Plan> finish;
            for (auto i = first; i != plans.end(); ++i)
            {
                if (i->pressure <= 0 || finish.size() >= 3) break;
                if (!matches(opt.finish,i->move)) continue;
                if (std::any_of(finish.begin(),finish.end(),[&](const auto& p){ return p.move == i->move; })) continue;
                finish.push_back(std::move(*i));
            }
            if (!finish.empty()) closers.push_back({root,std::move(finish),window});
            plans.resize(count+extra);
        }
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
                auto attacks = propose(ground.s,{path.begin()+wait,path.end()},required,opt.finish,
                                             width,opening,stage,&projected,opt.limit,practical);
                if (practical)
                    for (auto& plan : attacks) prepareStick(plan.pads);
                attempt(ground,landed,attacks,window-int(wait),next,results);
                break;
            }
            if (!tapped || !specific) break;
        }
    }

    void tryFinishers()
    {
        if (closers.empty()) return;
        std::stable_sort(closers.begin(),closers.end(),[](const auto& a,const auto& b) {
            return a.plans.front().pressure > b.plans.front().pressure;
        });
        stopAt = spent() + (practical ? 2800 : 4500);
        std::set<std::string> seen;
        Nodes launches;
        for (const auto& batch : closers)
        {
            if (outOfTime()) break;
            const auto key = sequence(batch.root);
            if (!seen.insert(key).second) continue;
            std::vector<Plan> unused;
            for (const auto& plan : batch.plans)
            {
                auto found = printed.find(key+char(plan.move));
                if (found == printed.end() || !found->second.back().safeAt) unused.push_back(plan);
            }
            if (unused.empty()) continue;
            restore(batch.root);
            bestInBatch = nullptr;
            Checkpoint here;
            game.save(here);
            stage = game.sampler.arena(ram,length);
            Nodes next;
            attempt(batch.root,here,unused,batch.window,next,nullptr);
            for (auto& n : next)
                if (n.line.distance > 0) launches.push_back(std::move(n));
        }
        tryOffstage(launches);
    }

    // A strong launch can leave enough stun for one more hit in open
    // space. Try a few distinct setups without scheduling more closers.
    void tryOffstage(Nodes& launches)
    {
        stopAt = spent() + (practical ? 1100 : 1700);
        for (const auto& n : beam(launches,5))
        {
            if (outOfTime()) break;
            Nodes next;
            expand(n,next,nullptr,10,Pass::Finisher);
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
                const bool refine = depth > 0 && depth+2 < maxMoves && !retry.empty() && !safeFinish &&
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
                    int count = chasing ? 6 : 10;
                    if (depth == 0) count = direct ? 1 : fixed ? 6 : 15;
                    if (depth == 1 && opt.second != Any) count = 14;
                    else if (depth == 1 && !chasing && opt.first != Any) count = 15;
                    const bool save = !chasing && tried[depth].size() <= 3 && (!depth || n.s.d.stun >= 7);
                    expand(n,next,results,count,Pass::Follow,save ? &retry : nullptr);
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
        if (results) return;
        // Multihits and long juggles can exhaust the beam while a
        // launch is one attack away from a KO. Reserve a few attempts
        // for grounded takeoffs against opponents already offstage.
        Nodes launches;
        for (auto& tier : pending)
            for (auto& n : tier)
                if (!n.s.p.air && n.s.d.air && n.line.distance > 0 && n.s.d.stun >= 8 &&
                    stageDistance(stage,n.s.d.x,n.s.d.y) > 0 && !tried[n.moves()].count(bucket(n)))
                    launches.push_back(std::move(n));
        tryOffstage(launches);
    }

    struct Answer
    {
        Nodes links, results;
        Line best;
        Execution rating;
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
        stopAt = practical ? 24000 : 37000;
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
        origin = root;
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
        tryFinishers();
        finishResults();
        chase();
        if (printed.empty() && fallback.time())
        {
            Line line;
            Execution rating;
            if (verify(fallback,line,rating)) send("OPENER",{{"branches",QJsonArray{encode(line,rating)}}});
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
        expand(n,answer.links,&answer.results,opt.reaction < 10 ? 40 : 24,Pass::Punish);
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
            Execution rating;
            if (!verify(option,line,rating)) continue;
            // Verification may find a KO during the launch. Compare
            // candidates and verified finishes on their own scales.
            a.bestCandidate = option.value();
            if (a.best.hits.empty() || line.score() > a.best.score())
            {
                a.best = std::move(line);
                a.rating = rating;
            }
            break;
        }
        if (a.best.hits.empty()) return false;
    }
    QJsonArray branches;
    std::string key = "T";
    int value = 0;
    Difficulty hardest = Difficulty::Easy;
    const int decision = decisionFrame({&answers[0].best,&answers[1].best,&answers[2].best,&answers[3].best});
    if (decision && decision <= answers[0].best.techFrame+opt.reaction) return false;
    for (const auto& a : answers)
    {
        const auto& line = a.best;
        for (const auto& h : line.hits) if (h.newMove) key += char(h.move);
        key += '/';
        value += line.score();
        auto rating = a.rating;
        if (decision && decision <= int(line.inputs.size()))
            reaction(rating,decision-1-line.techFrame,line.techFrame);
        hardest = std::max(hardest,rating.level());
        branches.append(encode(line,rating));
    }
    if (improves(key,hardest,value))
        send("COMBO",{{"branches",branches}});
    return true;
}

void Search::chase()
{
    if (landings.empty()) return;
    chasing = true;
    progress();
    // Try to close the gap to the platform before the reaction. Aim near
    // the middle: a plan that only covers one roll is not a result.
    auto rank = [&](const Node& n) {
        const int gap = int(std::abs(n.s.d.x-n.s.p.x)+std::abs(n.s.d.y-n.s.p.y));
        // Give longer setups a chance to turn a forced landing into a
        // finish. Reserve room for a follow-up after the first punish.
        const int edge = stageDistance(stage,n.s.d.x,n.s.d.y);
        return std::min(n.moves(),maxMoves-2)*60 + edge/5 - gap/2;
    };
    std::stable_sort(landings.begin(),landings.end(),[&](const auto& a, const auto& b){ return rank(a)>rank(b); });
    const int end = spent() + (printed.empty() ? 16000 : 10500);
    stopAt = end;
    int found = 0;
    for (const auto& landing : landings)
    {
        if (outOfTime() || found >= 2) break;
        std::array<Checkpoint,4> saved;
        std::array<Node,4> roots;
        if (!prepare(landing,roots,saved)) continue;

        // Even if the user allows a read, try to give them time to
        // see the tech in the practice-oriented pass.
        const int delay = std::clamp(opt.reaction,practical ? 15 : 0,18);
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
                stopAt = std::min(end,spent()+2800);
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
    Search solver{game,opt,json["practical"].toBool()};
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
