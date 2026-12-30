#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <memory>
#include <vector>

namespace practice
{
// Common projection of the RMGR StateFrame and the live frame sampler.
// record is the next .krec input after this frame, or -1 until paired.
struct Fighter
{
    bool present = false;
    bool human = false;
    uint8_t character = 0;
    int8_t stocks = 0;
    uint16_t action = 0;
    int facing = 0;
    float x = 0, y = 0, vy = 0;
    uint32_t damage = 0, hits = 0;
    uint16_t stun = 0;
    uint32_t hitlag = 0; // live state only
    bool air = false;
};

struct Frame
{
    int record = -1;
    int stage = 0;
    int game = 1;
    int number = 0;
    std::array<Fighter, 4> ports{};
    bool finalKO = false; // live only, match ended on this stock loss
};

using Timeline = std::vector<Frame>;
constexpr size_t maxFrames = 360000;

enum class Event
{
    Hit, HitTaken, Move, Shielded, Grab, Tech, Miss, Ledge, Landing,
    ComboEnd, LostStock, AtFrame, TechChase, MissedChase
};
// A missed tech can lead directly into a get-up animation. Leave room for both.
constexpr int maxTechChaseFrames = 96;
enum class Outcome { Any, Survived, KO };
enum class Response { Any, Left, Right, InPlace, Miss, AnyTech, Away, Toward };
struct Query
{
    int player = 0, opponent = 1;
    Event event = Event::Hit;
    int firstAction = -1, lastAction = -1;
    int minDamage = 0, maxDamage = 999;
    int minHits = 0, frame = 1;
    int window = 180;
    Outcome outcome = Outcome::Any;
    Response response = Response::Any;
};

struct Opportunity
{
    size_t index;
    int action;
    int koAfter; // -1 survived, -2 truncated
    Response response;
    Response relative = Response::Any; // roll direction from the chaser at contact
};

bool tech(int action);
bool missed(int action);
std::vector<Opportunity> search(const Timeline&, const Query&);
bool samePosition(const Frame&, const Frame&, int player, int opponent);
// Find a unique matching run of frames, even when a recording covers several games.
int align(const Timeline& rmgr, size_t index, const Timeline& recording, int player, int opponent);
bool readRmgr(const std::string& bytes, Timeline& frames, std::string& error);

enum class Tech { Recorded, Random, Left, Right, InPlace, Miss, Forward, Backward, AsFound };
enum class DI { Recorded, None, Low, Medium, High, Max, Random, AsFound };
enum class Direction { Away, Toward, Left, Right, Up, Down, Random };
enum class Escape
{
    Recorded, Neutral, Jump, Nair, UpB, DownB, FastFall, Shield, UpTilt,
    NeutralB, Jab, DownTilt, Fair, Bair, Uair, Dair
};

struct Defense
{
    std::array<Tech, 5> techs{};
    std::array<int, 4> weights{30, 30, 30, 10};
    DI di = DI::Recorded;
    Direction direction = Direction::Away;
    bool playback = true;
    int firstHit = 1;
    Escape escape = Escape::Recorded;
};

// Let the game drain buffered music before saving the practice checkpoint.
constexpr int musicLeadRecords = 12;
namespace combo { struct Lesson; }

struct Drill
{
    int player = 0, opponent = 1;
    Frame start;   // checkpoint at the beginning of the recorded lead-in
    Frame handoff; // first record the user controls
    int duration = 240; // minimum frames from handoff to automatic retry, zero for manual
    Defense defense;
    bool music = false, playlist = false;
    // Optional acceleration from this installation's own conversion worker.
    int resumeRecord = -1;
    std::shared_ptr<std::vector<unsigned char>> resume;
    // Snapshot of the visible search results at this handoff, in list order.
    std::vector<std::shared_ptr<const combo::Lesson>> lessons;
    int selected = 0;
    const combo::Lesson* lesson() const
    {
        return selected >= 0 && selected < int(lessons.size()) ? lessons[selected].get() : nullptr;
    }
};
}
