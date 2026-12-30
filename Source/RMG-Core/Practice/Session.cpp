#define CORE_INTERNAL
#include "Session.hpp"
#include "Combo.hpp"
#include "Defense.hpp"
#include "Menu.hpp"
#include "ComboMeter.hpp"
#include "Emulation.hpp"
#include "Kaillera.hpp"
#include "Library.hpp"
#include "Plugins.hpp"
#include "Replay/Smash64Memory.hpp"
#include "RollbackNetcode.hpp"
#include "RomSettings.hpp"
#include "m64p/Api.hpp"
#include "n02_client.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <bit>
#include <chrono>
#include <cmath>
#include <mutex>
#include <optional>
#include <thread>

namespace practice
{
namespace
{
namespace ssb = rmgk::replay::smash64;
using rmgk::replay::RdramView;
using Callback = void (*)(const uint32_t*, size_t);
using SetBoundary = void (*)(Callback);

// Only the mailbox crosses threads. All memory, pad and snapshot access is
// confined to the emulation thread of a non-streaming playback.
struct Mailbox
{
    std::mutex mutex;
    Status state;
    std::optional<Drill> next;
    Timeline completed;
    std::atomic<bool> cancel{false}, retry{false}, stopping{false};
} mailbox;

constexpr uint32_t start = 0x10000000, up = 0x08000000, down = 0x04000000,
                   left = 0x02000000, right = 0x01000000;
constexpr uint32_t aButton = 0x80000000, bButton = 0x40000000;

struct Run
{
    SetBoundary hook = nullptr;
    Sampler sampler;
    std::optional<Drill> drill;
    Timeline scan;
    bool started = false, failed = false, leave = false, next = false;
    uint32_t held = right; // Require release after using D-right to advance a playlist.
    int menu = -1, picker = -1;
    int repeatDelay = 0;
    uint32_t consumed = 0;
    float originalVolume = 0;
    bool muted = false, checkpointMuted = false;
    int cursor = 0, attempt = 0, elapsed = 0, lastRecord = -1;
    int retryGrace = 0;
    Frame live;
    Defender defender;
    combo::TargetInput response;
    ComboMeter meter;
    int comboX = 0, selection = 0;
    bool nativeMeter = false;
    std::shared_ptr<const ComboSprites> sprites;
    bool watching = false, watchRequested = false, matching = true;
    int slowdown = 1, lastDamage = -1, lastDemoFrame = -1;
    combo::Pads pads{};
    std::chrono::steady_clock::time_point nextFrame{};
    CoreRollbackState snapshot;
    std::vector<unsigned char> storage;
} run;

}

CORE_EXPORT ssb::RomVariant identify(std::string md5)
{
    for (auto& c : md5) c = char(std::toupper(static_cast<unsigned char>(c)));
    // Same ROM layout allowlist as the RMGR recorder (#310).
    if (md5 == "2B2D6B295106C54216B7FC7A2F14346E") return ssb::RomVariant::Remix;
    if (md5 == "F7C52568A31AADF26E14DC2B6416B2ED") return ssb::RomVariant::VanillaNa;
    if (md5 == "66DB457B130D31A286A23D6E4DD9726E") return ssb::RomVariant::VanillaJp;
    if (md5 == "C963D69990F4D7755D83E052E8158330") return ssb::RomVariant::Te16Na;
    return ssb::RomVariant::Unknown;
}

namespace
{
void fail(const char* message)
{
    run.failed = true;
    std::lock_guard lock(mailbox.mutex);
    mailbox.state = {Phase::Error, run.attempt, 0, message};
}

}

// FTStruct -> attributes -> FTSprites. Decode only the active fighter's
// 8x10 CI4 tile with its current costume palette, straight from this game.
CORE_EXPORT StockIcon Sampler::stock(const uint32_t* words, size_t bytes, int port) const
{
    StockIcon result{};
    const RdramView ram(words,bytes);
    auto match = ssb::ReadMatchInfo(ram,variant);
    if (!match || port<0 || port>3) return result;
    auto info = ssb::ReadPortMatchInfo(ram,match->matchInfoPtr,port);
    if (!info || !info->seated) return result;
    auto ptr = [&](uint32_t address){ return ram.ReadU32(address).value_or(0); };
    const auto ft = ptr(ptr(match->matchInfoPtr+0x78+port*0x74)+0x84);
    const auto sprites = ptr(ptr(ft+0x9c8)+0x340);
    const auto sprite = ptr(sprites);
    const auto palette = ptr(ptr(sprites+4)+4*info->costumeId);
    const auto bitmap = ptr(sprite+52);
    const auto pixels = ptr(bitmap+8);
    if (ptr(sprite+4)!=0x0008000a || ptr(bitmap)!=0x00080010 || !palette || !pixels) return result;
    for (unsigned y=0; y<10; ++y)
    {
        // N64 texture memory swaps the two 32-bit halves on odd rows.
        const auto row = ptr(pixels+y*8+(y%2)*4);
        for (unsigned x=0; x<8; ++x)
        {
            const auto index = (row >> (28-x*4)) & 15;
            result[y*8+x] = ram.ReadU16(palette+index*2).value_or(0);
        }
    }
    return result;
}

CORE_EXPORT combo::Detail Sampler::inspect(const uint32_t* words, size_t bytes, int port) const
{
    combo::Detail d;
    const RdramView ram(words,bytes);
    const auto match = ssb::ReadMatchInfo(ram,variant);
    if (!match || port < 0 || port > 3) return d;
    const auto s = ssb::ReadPortPlayerState(ram,match->matchInfoPtr,port);
    if (!s) return d;
    d.ticks = s->actionFrameCounter;
    d.vx = s->velocityX;
    d.jumps = s->jumpsRemaining;
    d.x = s->stickX;
    d.y = s->stickY;
    const auto obj = ram.ReadU32(match->matchInfoPtr+0x78+port*0x74);
    if (!obj) return d;
    const auto ft = ram.ReadU32(*obj+0x84);
    if (!ft) return d;
    // FTStruct::damage_player, damage_count, damage_stat_flags and
    // damage_stat_count. Only the low ten bits of GMStatFlags are the ID.
    d.damagePlayer = int(ram.ReadU32(*ft+0x80c).value_or(~0u));
    d.damageCount = ram.ReadU16(*ft+0x810).value_or(0);
    d.damageId = ram.ReadU16(*ft+0x828).value_or(0) & 1023;
    d.instance = ram.ReadU16(*ft+0x82a).value_or(0);
    // Unlike status_total_tics this animation clock pauses in hitlag.
    d.animation = ram.ReadF32(*obj+0x78).value_or(-1);
    d.launchX = ram.ReadF32(*ft+0x54).value_or(0);
    d.launchY = ram.ReadF32(*ft+0x58).value_or(0);
    // The Z timer counts through hitlag. AttackAir's motion flag 1
    // selects aerial landing lag until the autocancel window opens.
    d.sinceZ = ram.ReadU32(*ft+0x160).value_or(65536);
    d.landingLag = s->actionStateId >= 0xd1 && s->actionStateId <= 0xd5 &&
                   ram.ReadU32(*ft+0x180).value_or(0) != 0;
    const auto attr = ram.ReadU32(*ft+0x9c8);
    if (!attr) return d;
    const auto value = [&](int off) {
        const float v = ram.ReadF32(*attr+off).value_or(0);
        return v >= 0 && v <= 1000 ? v : 0.f;
    };
    d.walk = value(0x20);
    d.traction = value(0x24);
    d.dashSpeed = value(0x28);
    d.brake = value(0x2c);
    d.runSpeed = value(0x30);
    d.squat = value(0x34);
    d.jumpX = value(0x38);
    d.jumpMul = value(0x3c);
    d.jumpBase = value(0x40);
    d.doubleX = value(0x44);
    d.doubleY = value(0x48);
    d.accel = value(0x4c);
    d.drift = value(0x50);
    d.friction = value(0x54);
    d.gravity = value(0x58);
    d.fall = value(0x5c);
    d.fast = value(0x60);
    return d;
}

CORE_EXPORT combo::Arena Sampler::arena(const uint32_t* words, size_t bytes) const
{
    // Read the active floor group in the same coordinate system as the
    // fighters. No assumption about the stage ID or the platform layout
    // of a particular mod. Ignore unrecognised / incomplete layouts.
    if (variant == ssb::RomVariant::Unknown) return {};
    const RdramView ram(words,bytes);
    const bool jp = variant == ssb::RomVariant::VanillaJp || variant == ssb::RomVariant::Te16Jp;
    const uint32_t base = jp ? 0x8012ee90u : 0x80131300u;
    auto pointer = [&](uint32_t addr) {
        auto p = ram.ReadU32(addr).value_or(0);
        return ram.TranslateAddress(p) && !(p&3) ? p : 0u;
    };
    const auto objects = pointer(base+4), lines = pointer(base+0x4c);
    const auto info = pointer(base+0x6c), vertices = pointer(base+0x70);
    const auto ids = pointer(base+0x74), links = pointer(base+0x78);
    const auto count = ram.ReadU16(base+0x48).value_or(0);
    if (!objects || !lines || !info || !vertices || !ids || !links || count > 128) return {};
    combo::Arena result;
    const auto stage = pointer(base);
    auto bound = [&](int offset){ return int16_t(ram.ReadU16(stage+offset).value_or(0)); };
    if (stage && bound(0x74) > bound(0x76) && bound(0x78) > bound(0x7a))
    {
        result.top = bound(0x74);
        result.bottom = bound(0x76);
        result.right = bound(0x78);
        result.left = bound(0x7a);
    }
    for (unsigned i = 0; i < count; ++i)
    {
        const auto line = ram.ReadU16(lines+2*i).value_or(0xffff);
        if (line >= 1024) return {};
        const auto group = ram.ReadU8(info+10*line).value_or(0xff);
        if (group == 0xff) return {};
        const auto obj = pointer(objects+4*group);
        if (!obj) return {};
        const auto status = ram.ReadU32(obj+0x84).value_or(0);
        if (status >= 3) continue;
        const bool moving = status || pointer(obj+0x70);
        const float dx = moving ? ram.ReadF32(obj+0x1c).value_or(0) : 0;
        const float dy = moving ? ram.ReadF32(obj+0x20).value_or(0) : 0;
        if (!(std::abs(dx) < 30000 && std::abs(dy) < 30000)) return {};
        const auto start = ram.ReadU16(links+line*4);
        const auto size = ram.ReadU16(links+line*4+2).value_or(0);
        if (!start || size < 2 || size > 128 || result.floors.size()+size > 512) return {};
        float x = 0, y = 0;
        for (unsigned j = 0; j < size; ++j)
        {
            const auto index = ram.ReadU16(ids+2*(*start+j));
            if (!index) return {};
            const auto px = ram.ReadU16(vertices+6*(*index)), py = ram.ReadU16(vertices+6*(*index)+2);
            if (!px || !py) return {};
            const float u = dx + int16_t(*px), v = dy + int16_t(*py);
            if (j && x != u)
                result.floors.push_back({std::min(x,u),std::max(x,u),x < u ? y : v,(v-y)/(u-x)});
            x = u;
            y = v;
        }
    }
    return result;
}

CORE_EXPORT Frame Sampler::sample(const uint32_t* words, size_t bytes, int record)
{
    const RdramView ram(words, bytes);
    Frame result;
    result.record = record;
    auto match = ssb::ReadMatchInfo(ram, variant);
    // A side or bottom blast on the last stock can set End on the
    // very same poll as Dead. Read that transition once, before the
    // VS screen freezes. A timeout or a reset isn't a knockout.
    const bool ending = inGame && match && match->gameStatus == 5 && !match->matchWasReset &&
                        (match->gameType & 2);
    if (!match || ssb::ReadCurrentScreen(ram, variant) != ssb::kVsBattleScreenId ||
        (match->gameStatus != 1 && !ending))
    {
        if (!match || (match->gameStatus != 2 && match->gameStatus != 3)) inGame = false;
        return result;
    }
    if (!inGame)
    {
        ++game;
        number = 0;
        inGame = true;
    }
    result.stage = match->stageId;
    result.game = game;
    result.number = number++;
    for (int i = 0; i < 4; ++i)
    {
        const auto port = ssb::ReadPortMatchInfo(ram, match->matchInfoPtr, i);
        if (!port || !port->seated) continue;
        const auto s = ssb::ReadPortPlayerState(ram, match->matchInfoPtr, i);
        if (!s) continue;
        auto& f = result.ports[i];
        f.present = true;
        f.human = port->slotType == 0;
        f.character = port->characterId;
        f.stocks = port->stocksRemaining;
        f.action = s->actionStateId;
        f.x = s->positionX;
        f.y = s->positionY;
        f.vy = s->velocityY;
        f.facing = s->facingDirection;
        f.air = s->groundedState != 0;
        f.damage = s->damagePercent;
        f.hits = port->comboHitCount;
        f.stun = s->hitstunCounter;
        // The sampler has validated both pointers. FTStruct + 0x40 is
        // hitlag_tics, distinct from the hitstun counter in StateFrame.
        auto obj = ram.ReadU32(match->matchInfoPtr + 0x78 + i * 0x74);
        if (obj)
            if (auto ft = ram.ReadU32(*obj + 0x84)) f.hitlag = ram.ReadU32(*ft + 0x40).value_or(0);
    }
    if (ending)
    {
        inGame = false;
        if (std::none_of(result.ports.begin(),result.ports.end(),[](const Fighter& f) {
            return f.present && f.stocks == -1 && f.action <= 3;
        })) return Frame{record};
        result.finalKO = true;
    }
    return result;
}

namespace
{
bool startsKO(const Fighter& before, const Fighter& now, const RdramView& ram)
{
    // DeadDown through DeadUpFall. Star KOs start well before the stock
    // count changes, so trigger once on entry into the animation.
    if (!before.present || before.action <= 3) return false;
    if (now.present) return now.action <= 3 || now.stocks < before.stocks;

    // The last stock can end the match before the sampler sees a KO frame.
    const auto match = ssb::ReadMatchInfo(ram, run.sampler.variant);
    if (!match || ssb::ReadCurrentScreen(ram, run.sampler.variant) != ssb::kVsBattleScreenId)
        return false;
    const auto port = ssb::ReadPortMatchInfo(ram, match->matchInfoPtr, run.drill->opponent);
    return port && port->seated && port->stocksRemaining < before.stocks;
}

void updateRetryGrace(const Fighter& before, const Fighter& now, const RdramView& ram)
{
    constexpr int comboFrames = 30, koFrames = 60;
    if (run.retryGrace > 0) --run.retryGrace;
    if (run.elapsed >= 0 && startsKO(before, now, ram))
    {
        run.retryGrace = koFrames;
        return;
    }

    // Hitstun shares storage with other moves, so only read it in damage states.
    // The combo counter itself can linger after the opponent regains control.
    const bool stunned = now.action >= 0x25 && now.action <= 0x39 && (now.hitlag || now.stun);
    const bool captured = now.action >= 0xab && now.action <= 0xbc;
    const bool hit = before.present && before.stocks == now.stocks &&
                     (now.damage > before.damage || now.hits > before.hits);
    if (now.present && (stunned || captured || hit))
        run.retryGrace = std::max(run.retryGrace, comboFrames);
}

void initMeter(const uint32_t* words, size_t bytes)
{
    const RdramView ram(words,bytes);
    const int port = run.drill->opponent;
    const bool remix = run.sampler.variant == ssb::RomVariant::Remix;
    run.nativeMeter = remix && ssb::HasRemixComboMeter(ram);
    if (run.nativeMeter) return;

    // Match the default VS position above the defender's percent.
    // Prefer the game's active positions for centered / reordered HUDs.
    run.comboX = 55 + 70*port;
    if (remix || run.sampler.variant == ssb::RomVariant::VanillaNa)
    {
        const auto table = ram.ReadU32(0x80131588).value_or(0);
        const auto center = ram.ReadU32(table + 4*port).value_or(0);
        if (center >= 45 && center <= 275) run.comboX = int(center);
    }
}

void resetAttempt(bool watch = false)
{
    const auto& d = *run.drill;
    run.live = d.start;
    run.retryGrace = 0;
    updateRetryGrace({}, run.live.ports[d.opponent], {});
    run.cursor = d.start.record;
    run.elapsed = run.cursor - d.handoff.record;
    run.muted = run.checkpointMuted;
    run.watching = watch;
    run.watchRequested = false;
    run.matching = true;
    run.pads = {};
    run.meter = {};
    run.response = {};
    run.lastDamage = -1;
    run.lastDemoFrame = -1;
    run.nextFrame = {};
    if (!watch) ++run.attempt;
    run.defender.reset(d.defense, uint32_t(run.cursor) ^ uint32_t(run.attempt));
}

// A drill starts mid-match, after Smash has already created the timer sprites.
// Infinite time stops the countdown and announcer, but the existing HUD object
// must be hidden separately. Leave the stock rules and elapsed match ticks alone.
void disableMatchClock(const uint32_t* words, size_t bytes)
{
    const RdramView ram(words, bytes);
    const auto variant = run.sampler.variant;
    const auto match = ssb::ReadMatchInfo(ram, variant);
    if (!match || match->gameStatus != 1 || ssb::ReadCurrentScreen(ram, variant) != ssb::kVsBattleScreenId)
        return;

    const auto timer = ssb::FindMatchTimerGObj(ram, variant);
    if (!(match->gameType & 1) && !timer) return;

    // Host-order RDRAM words. SCBattleState.time_limit is the byte at +6.
    auto* live = const_cast<uint32_t*>(words);
    if (auto offset = ram.TranslateAddress(match->matchInfoPtr + 4))
    {
        auto& settings = live[*offset / 4];
        settings = (settings & ~0xff00u) | (100u << 8); // SCBATTLE_TIMELIMIT_INFINITE
    }
    if (!timer) return;
    if (auto offset = ram.TranslateAddress(*timer + 0x7c))
        live[*offset / 4] |= 1u; // GObj.flags |= GOBJ_FLAG_HIDDEN
}

// syAudioSetBGMVolumeFade uses three consecutive words (timer, volume,
// rate). Ask the game's audio thread to set the sequence volume on its
// next tick. This updates already sounding notes and leaves SFX alone.
void updateMusic(const uint32_t* words, size_t bytes)
{
    const bool mute = !run.drill->music;
    if (!mute && !run.muted) return;
    const auto variant = run.sampler.variant;
    if (variant == ssb::RomVariant::Unknown) return;
    const bool jp = variant == ssb::RomVariant::VanillaJp;
    const size_t timer = jp ? 0x9a968 : 0x9d978;
    if (!words || bytes < timer + 12) return;
    // Verify syAudioSetBGMVolume's stores to both globals in this build.
    const auto* code = words + (jp ? 0x20948 : 0x20ba8) / 4;
    if (code[0] != (0xe4260000u | ((timer+4) & 0xffff)) ||
        code[3] != (0xac200000u | (timer & 0xffff))) return;
    // The core supplies live, writable host-order RDRAM at the VI boundary.
    // Restrict writes to an identified local drill after validating the mix.
    auto* mix = const_cast<uint32_t*>(words) + timer / 4;
    const auto volume = std::bit_cast<float>(mix[1]);
    if (!(volume >= 0 && volume <= 30720) || mix[0] > 3600) return;
    if (mute && run.muted && !volume && (!mix[0] || !mix[2])) return;
    if (mute && !run.muted) run.originalVolume = volume;
    mix[1] = std::bit_cast<uint32_t>(mute ? 0.f : run.originalVolume);
    mix[2] = 0;
    mix[0] = 1;
    run.muted = mute;
}

void menuInput(uint32_t pad);

void publish()
{
    const auto& d = *run.drill;
    std::lock_guard lock(mailbox.mutex);
    if (!mailbox.cancel)
    {
        mailbox.state = {Phase::Playing, run.attempt, run.elapsed, {}, run.menu,
                         d.duration, d.defense, run.leave, d.music, d.playlist, run.next, run.picker};
        auto& s = mailbox.state;
        s.comboHits = run.meter.hits;
        s.comboX = run.comboX;
        s.player = d.player;
        s.sprites = run.sprites;
        if (d.lesson())
        {
            s.selected = run.selection;
            s.count = int(d.lessons.size());
            s.lesson = d.lessons[run.selection];
            s.watching = run.watching;
            s.slowdown = run.slowdown;
            s.demoLength = int(s.lesson->line.inputs.size());
            s.demoFrame = std::max(0,run.cursor-d.handoff.record);
            if (run.watching)
            {
                s.playerPad = run.pads.player;
                s.opponentPad = run.pads.opponent;
            }
        }
    }
}

void lessonFrame(const uint32_t* words, size_t bytes)
{
    const auto& d = *run.drill;
    if (run.elapsed < 0) return;
    const auto& target = run.live.ports[d.opponent];
    if (!run.watching)
    {
        const auto info = run.sampler.inspect(words,bytes,d.opponent);
        if (info.damageCount != run.lastDamage && info.damagePlayer == d.player &&
            (run.lastDamage >= 0 || (combo::stunned(target.action) && target.stun)))
            run.response.hit(d.lesson()->options,run.live.ports[d.player],target,info);
        run.lastDamage = info.damageCount;
        return;
    }
    // Pace just the demonstration. Do not change the user's emulator
    // speed, throttle, or the timing of an actual practice attempt.
    if (run.slowdown > 1)
    {
        using namespace std::chrono;
        if (run.nextFrame > steady_clock::now()) std::this_thread::sleep_until(run.nextFrame);
        run.nextFrame = steady_clock::now() + microseconds(1000000*run.slowdown/60);
    }
}

// Check the visible core against the solver's events. A wrong move,
// damage total or roll must never silently become a demonstration.
bool demoMatches(const Drill& d, const uint32_t* words, size_t bytes)
{
    const auto& line = d.lesson()->line;
    const int frame = run.cursor-d.handoff.record;
    if (frame <= run.lastDemoFrame) return true;
    run.lastDemoFrame = frame;
    const auto& target = run.live.ports[d.opponent];
    for (const auto& chase : line.chases)
        if (frame == chase.frame && combo::landed(target) != chase.choice) return false;
    const auto hit = std::lower_bound(line.hits.begin(),line.hits.end(),frame,
        [](const auto& h,int at){ return h.frame < at; });
    if (hit == line.hits.end() || hit->frame != frame || frame == 0) return true;
    const auto info = run.sampler.inspect(words,bytes,d.opponent);
    return target.present && info.damagePlayer == d.player && combo::attack(info.damageId) == hit->move &&
           int(target.damage)-int(d.handoff.ports[d.opponent].damage) == hit->damage;
}

// Stay at a single VI. Only the host pad and graphics plugin run here.
// In particular, no PIF records, audio tasks or retry timers advance.
void pauseForMenu()
{
    using namespace std::chrono;
    while (run.menu >= 0 && !mailbox.cancel && !mailbox.stopping)
    {
        const auto next = steady_clock::now() + milliseconds(16);
        publish();
        if (!CorePluginsRedrawScreen()) return fail("Unable to redraw the practice menu.");
        std::this_thread::sleep_until(next);
        if (mailbox.cancel || mailbox.stopping) return;
        uint32_t pad = 0;
        if (!CoreRollbackSampleInput(&pad, sizeof(pad), 1))
            return fail("Controller 1 cannot be sampled by the active input plugin.");
        menuInput(pad);
    }
}

void boundary(const uint32_t* words, size_t bytes)
{
    if (run.failed || run.leave || mailbox.cancel || !CoreIsKailleraPlaybackMode() || n02::playbackIsStream()) return;
    int record = n02::playbackGetCurrentFrame();
    if (!run.started)
    {
        run.started = true;
        int target = run.drill ? run.drill->start.record : n02::playbackGetTotalFrames();
        if (run.drill && run.drill->resume && run.drill->resumeRecord > record &&
            run.drill->resumeRecord < target)
        {
            auto& bytes = *run.drill->resume;
            CoreRollbackState saved{bytes.data(), int(bytes.size()), 0, run.drill->resumeRecord};
            if (!CoreRollbackLoadGameState(saved) || !n02::playbackSeekToFrame(saved.frame))
                return fail("Could not restore the local checkpoint.");
            record = saved.frame;
        }
        if (target > record) CoreStartPlaybackSeek(target);
    }
    if (!run.drill)
    {
        // Multiple VIs can share the same PIF cursor. Only the first is
        // addressable by a seek to that cursor.
        if (record == run.lastRecord) return;
        run.lastRecord = record;
        auto frame = run.sampler.sample(words, bytes, record);
        if (std::none_of(frame.ports.begin(), frame.ports.end(),
                         [](const Fighter& f) { return f.present; })) return;
        if (run.scan.size() >= maxFrames) return fail("Recording exceeds the 360,000 frame scan limit.");
        run.scan.push_back(frame);
        return;
    }

    const Drill& d = *run.drill;
    if (!run.attempt)
    {
        if (record < d.start.record)
        {
            // Let the sequence player and queued audio settle during silent
            // seek. A retry then restores an already quiet checkpoint.
            if (record >= d.start.record - musicLeadRecords) updateMusic(words, bytes);
            return;
        }
        auto frame = run.sampler.sample(words, bytes, record);
        if (record != d.start.record || !samePosition(frame, d.start, d.player, d.opponent) ||
            !frame.ports[d.player].human || !frame.ports[d.opponent].human ||
            std::max(d.player, d.opponent) >= CoreGetKailleraNumPlayers())
            return fail("The replay did not reach the saved human players and positions. Check the ROM and recording settings.");
        // Capture the untimed state once so every retry starts without a clock.
        disableMatchClock(words, bytes);
        run.storage.resize(17u << 20);
        if (!CoreRollbackSaveFullStateInto(run.snapshot, run.storage.data(), int(run.storage.size()), record))
            return fail("Unable to capture the practice checkpoint.");
        run.checkpointMuted = run.muted;
        run.drill->start = frame;
        initMeter(words,bytes);
        run.selection = d.selected;
        if (d.lesson()) run.slowdown = d.lesson()->slowdown;
        resetAttempt();
    }
    else
    {
        if (run.menu >= 0)
        {
            pauseForMenu();
            if (run.failed || mailbox.cancel || mailbox.stopping) return;
            if (run.leave) return publish();
        }
        // Sample before testing the deadline so a hit on the last frame counts.
        auto next = run.sampler.sample(words, bytes, run.cursor);
        // Resuming a recorded pause clears the hidden flag on every HUD object.
        if (!run.live.ports[d.player].present && next.ports[d.player].present)
            disableMatchClock(words, bytes);
        updateRetryGrace(run.live.ports[d.opponent], next.ports[d.opponent], {words, bytes});
        run.live = next;
        if (run.elapsed >= 0) ++run.elapsed;
        const bool switching = run.selection != d.selected;
        if (run.watching && !switching && !demoMatches(d,words,bytes))
            return fail("The demonstration went out of sync. Choose an earlier frame and search again.");
        // The loop timer is a minimum. A long branch can include a roll
        // that outlasts the usual hitstun grace period.
        const bool finishedLine = !d.lesson() || run.cursor-d.handoff.record >= int(d.lesson()->line.inputs.size());
        const bool expired = !run.watching && finishedLine && d.duration > 0 && run.elapsed >= d.duration;
        const bool watched = run.watching && finishedLine;
        if (mailbox.retry.exchange(false) || switching || run.watchRequested || watched || (expired && !run.retryGrace))
        {
            if (!CoreRollbackLoadGameState(run.snapshot))
                return fail("Could not restore the practice checkpoint.");
            run.drill->selected = run.selection;
            resetAttempt(run.watchRequested);
        }
        else if (run.elapsed < 0)
        {
            // A VI need not consume exactly one input record. Pauses also
            // consume pads without advancing the match frame counter.
            run.elapsed = run.cursor - d.handoff.record;
            if (run.elapsed > 0 || (run.elapsed == 0 &&
                (!samePosition(run.live, d.handoff, d.player, d.opponent) ||
                 !run.live.ports[d.player].human || !run.live.ports[d.opponent].human)))
                return fail("The recorded lead-in diverged before takeover. Try an earlier moment.");
        }
    }
    updateMusic(words, bytes);
    if (run.elapsed >= 0 && !run.nativeMeter)
    {
        // Remix clears the VS counter for the SCORE +/-1 sprites. The
        // game can keep reporting the last streak through the KO.
        const auto& target = run.live.ports[d.opponent];
        if (target.action <= 9 || run.live.ports[d.player].action <= 9)
            run.meter = {};
        else run.meter.update(target.hits);
    }
    if (d.lesson()) lessonFrame(words,bytes);
    publish();
}
}

CORE_EXPORT bool queue(const Drill* d)
{
    if (!n02::isPlaybackActive() || n02::playbackIsStream()) return false;
    if (d && !d->lessons.empty())
    {
        if (d->playlist || d->selected < 0 || d->selected >= int(d->lessons.size())) return false;
        for (const auto& clip : d->lessons)
            if (!clip || clip->line.inputs.empty() || clip->line.inputs.size() > combo::maxLength ||
                (clip->slowdown != 1 && clip->slowdown != 2 && clip->slowdown != 4)) return false;
    }
    if (d && (d->player < 0 || d->player >= 4 || d->opponent < 0 || d->opponent >= 4 ||
              d->opponent == d->player || d->start.record < 1 ||
              d->start.record >= n02::playbackGetTotalFrames() ||
              d->handoff.record < d->start.record || d->handoff.record >= n02::playbackGetTotalFrames() ||
              d->duration < 0 || d->duration > 3600)) return false;
    std::lock_guard lock(mailbox.mutex);
    mailbox.stopping = mailbox.cancel = mailbox.retry = false;
    mailbox.state = {Phase::Waiting, 0, 0, {}};
    mailbox.next = d ? std::make_optional(*d) : std::nullopt;
    mailbox.completed.clear();
    return true;
}

CORE_EXPORT void cancel()
{
    std::lock_guard lock(mailbox.mutex);
    mailbox.cancel = true;
    mailbox.next.reset();
    mailbox.state = {};
}

void requestStop() { mailbox.stopping = true; }

CORE_EXPORT void retry() { mailbox.retry = true; }

CORE_EXPORT Status status()
{
    std::lock_guard lock(mailbox.mutex);
    return mailbox.state;
}

CORE_EXPORT Timeline takeScan()
{
    std::lock_guard lock(mailbox.mutex);
    return std::move(mailbox.completed);
}

void beginFile()
{
    {
        std::lock_guard lock(mailbox.mutex);
        if (mailbox.state.phase != Phase::Waiting || mailbox.cancel) return;
        run.drill = std::move(mailbox.next);
        mailbox.state.phase = run.drill ? Phase::Seeking : Phase::Scanning;
    }
    CoreRomSettings rom{};
    if (CoreGetCurrentRomSettings(rom)) run.sampler.variant = identify(rom.MD5);
    if (run.sampler.variant == ssb::RomVariant::Unknown)
        return fail("Practice supports Smash Remix 2.0.1, Smash 64 US/JP and 19XX TE 1.6 US.");
    if (run.drill && run.sampler.variant == ssb::RomVariant::Remix)
        run.sprites = comboSprites(run.drill->player);
    run.hook = reinterpret_cast<SetBoundary>(CoreGetLibrarySymbol(
        (CoreLibraryHandle)m64p::Core.GetHandle(), "set_replay_boundary_callback"));
    if (!run.hook) return fail("Update the bundled emulator core to enable replay practice.");
    run.hook(boundary);
}

void endFile()
{
    if (run.hook) run.hook(nullptr);
    if (run.hook && !run.failed && !mailbox.cancel)
    {
        std::lock_guard lock(mailbox.mutex);
        if (run.drill && !run.attempt)
            mailbox.state = {Phase::Error, 0, 0, "Recording ended before the practice checkpoint."};
        else
        {
            mailbox.completed = std::move(run.scan);
            mailbox.state.phase = Phase::Done;
        }
    }
    run = {};
}

namespace
{
void menuInput(uint32_t pad)
{
    uint32_t nav = pad;
    const auto x = int8_t(pad >> 8), y = int8_t(pad);
    if (y > 50) nav |= up;
    else if (y < -50) nav |= down;
    else if (x > 50) nav |= right;
    else if (x < -50) nav |= left;
    const auto press = nav & ~run.held;
    run.held = nav;
    auto& drill = *run.drill;
    const bool browsing = drill.lessons.size() > 1;
    const int last = browsing ? menu::Combo : menu::Return;
    const bool resume = (press & start) || (run.picker < 0 && (press & bButton));
    if (resume || (run.menu == menu::Return && (press & aButton)))
    {
        run.leave = !resume;
        run.defender.configure(drill.defense);
        run.consumed = pad & (aButton | bButton | up | down | left | right);
        run.menu = run.picker = -1;
        return;
    }

    if (run.picker < 0 && (press & (up | down)))
    {
        const int delta = press & up ? last : 1;
        do run.menu = (run.menu + delta) % (last + 1);
        while (!menu::enabled(run.menu, drill.defense));
        return;
    }
    if (run.menu == menu::Combo)
    {
        const int count = int(drill.lessons.size());
        if (press & (left|right))
            run.selection = (run.selection + (press & left ? count-1 : 1)) % count;
        if (press & aButton)
        {
            run.watchRequested = true;
            run.menu = -1;
            run.consumed = pad & aButton;
        }
        return;
    }
    const auto setting = menu::setting(run.menu,drill.defense,drill.lesson() != nullptr);
    if (run.picker >= 0)
    {
        if (press & (aButton | bButton))
        {
            if (!(press & bButton)) menu::select(drill, run.menu, run.picker);
            run.picker = -1;
            return;
        }
        // Repeat only inside the grid. Holding A never selects twice.
        constexpr uint32_t directions = up | down | left | right;
        if (!(nav & directions)) return;
        if (press & directions) run.repeatDelay = 18;
        else if (--run.repeatDelay > 0) return;
        else run.repeatDelay = 5;
        const int dy = (nav & up) ? -1 : (nav & down) ? 1 : 0;
        const int dx = dy ? 0 : (nav & left) ? -1 : 1;
        run.picker = setting.move(run.picker, dx, dy);
        return;
    }

    if (run.menu != menu::Return && (press & (left | right | aButton)))
    {
        const int index = menu::current(run.menu, drill.defense, drill.duration, drill.music);
        if (press & aButton)
        {
            run.picker = index;
            run.repeatDelay = 18;
        }
        else
        {
            const int delta = press & left ? -1 : 1;
            menu::select(drill, run.menu, (index + delta + setting.count) % setting.count);
        }
    }
}
}

// Called once per input record by the file-only PIF path. The normal playback
// cursor stays parked at the checkpoint. Read just the pads by index so chat,
// port changes and the end of the original recording cannot end a new attempt.
bool overrideInput(uint32_t* values, int players)
{
    if (!run.attempt || mailbox.cancel || run.failed || n02::playbackIsStream()) return false;
    const auto& d = *run.drill;
    const int count = std::min(players, 4);
    if (count <= std::max(d.player, d.opponent)) return false;
    if (run.leave)
    {
        std::fill_n(values, count, 0);
        return true;
    }
    n02::playbackCopyPads(run.cursor++, values, count);
    uint32_t pad = 0;
    if (!CoreRollbackSampleInput(&pad, sizeof(pad), 1))
    {
        fail("Controller 1 cannot be sampled by the active input plugin.");
        return false;
    }
    const auto press = pad & ~run.held;
    run.held = pad;
    run.consumed &= pad;
    if (press & start) run.menu = d.lessons.size() > 1 ? menu::Combo : menu::Techs;
    else if (press & left) mailbox.retry = true;
    else if (d.lesson() && (press & right)) run.watchRequested = true;
    else if (d.lessons.size() > 1 && (press & up))
    {
        run.selection = (run.selection+1) % int(d.lessons.size());
        run.watchRequested = true;
    }
    else if (d.lesson() && (press & down))
    {
        run.slowdown = run.slowdown == 4 ? 1 : run.slowdown*2;
        run.nextFrame = {};
    }
    else if (d.playlist && (press & right))
    {
        run.next = run.leave = true;
        std::fill_n(values, count, 0);
        publish();
        return true;
    }
    if (run.elapsed >= 0)
    {
        if (d.lesson())
        {
            const auto& clip = *d.lesson();
            const int i = run.cursor-1-d.handoff.record;
            const bool inRange = i >= 0 && i < int(clip.line.inputs.size());
            auto pads = inRange ? clip.line.inputs[i] : combo::Pads{};
            if (!run.watching)
            {
                const auto actual = pad & ~(start | left | right | up | down | run.consumed);
                const auto& config = d.defense;
                const bool original = config.di == DI::AsFound && config.techs.front() == Tech::AsFound &&
                    !config.playback && config.escape == Escape::Neutral;
                // A changed defense can shift the next contact even if the
                // player matches the demonstration. Keep both response
                // clocks running so either setting can change mid-combo.
                run.matching &= original && inRange && actual == pads.player;
                const auto choice = clip.line.response(run.response.responses);
                const auto reply = run.response.input(clip.options,run.live.ports[d.opponent],choice);
                const auto found = run.matching ? pads.opponent : reply;
                const auto custom = run.defender.input(run.live.ports[d.opponent],run.live.ports[d.player],
                                                       values[d.opponent],found);
                pads.opponent = original ? found : custom;
                pads.player = actual;
            }
            run.pads = pads;
            values[d.player] = pads.player;
            values[d.opponent] = pads.opponent;
            return true;
        }
        values[d.player] = pad & ~(start | left | (d.playlist ? right : 0u) | run.consumed);
        values[d.opponent] = run.defender.input(run.live.ports[d.opponent],
                                                run.live.ports[d.player], values[d.opponent]);
    }
    return true;
}
}
