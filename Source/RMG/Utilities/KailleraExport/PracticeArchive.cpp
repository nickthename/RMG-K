#include "PracticeArchive.hpp"
#include "EmulatorProxy.hpp"
#include "KrecParser.hpp"
#include "PifReplay.hpp"
#include <RMG-Core/Directories.hpp>
#include <RMG-Core/Compression.hpp>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QImageReader>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace KailleraExport
{
namespace
{
// Private multi-game RMGR revision. All numeric fields are little endian.
// The trailing index keeps conversion streaming and random access O(1).
const QByteArray magic("RMGR\x80" "LAB", 8);
constexpr int maxInput = 64 << 20;
constexpr int maxIndex = 96 << 20;
constexpr int maxPicture = 512 << 10;
constexpr int maxState = 17 << 20;

void configure(QDataStream& stream)
{
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
}

QDataStream& operator<<(QDataStream& out, const practice::Frame& frame)
{
    out << frame.record << frame.game << frame.number << frame.stage;
    for (const auto& f : frame.ports)
        out << f.present << f.human << f.character << f.stocks << f.action << f.facing
            << f.x << f.y << f.vy << f.damage << f.hits << f.stun << f.hitlag << f.air;
    return out;
}

QDataStream& operator>>(QDataStream& in, practice::Frame& frame)
{
    in >> frame.record >> frame.game >> frame.number >> frame.stage;
    for (auto& f : frame.ports)
        in >> f.present >> f.human >> f.character >> f.stocks >> f.action >> f.facing
           >> f.x >> f.y >> f.vy >> f.damage >> f.hits >> f.stun >> f.hitlag >> f.air;
    return in;
}

QString cachePath(const QByteArray& inputs, const QByteArray& rom)
{
    // Never deserialize emulator snapshots from shared replay files.
    const auto key = QCryptographicHash::hash(inputs + rom + "practice-v1", QCryptographicHash::Sha256);
    return QString::fromStdU32String(CoreGetUserCacheDirectory().u32string()) +
           "/Practice/" + QString::fromLatin1(key.toHex()) + ".seek";
}

struct Capture
{
    EmulatorProxy* core;
    practice::Sampler sampler;
    QSaveFile output, cache;
    QByteArray index;
    QDataStream entries{&index, QIODevice::WriteOnly};
    QImage screen;
    std::vector<unsigned char> buffer;
    int total, count = 0, last = -1, lastSave = -1800, ticks = 0;
    std::string error;

    void fail(const char* reason)
    {
        error = reason;
        core->stop();
    }

    void checkpoint(int record)
    {
        if (!cache.isOpen() || record - lastSave < 1800) return;
        lastSave = record;
        buffer.resize(maxState);
        struct { unsigned char* buffer; int len, checksum, frame; }
            state{buffer.data(), maxState, 0x46554c4c, record};
        if (core->coreDoCommand(M64CMD_ROLLBACK_SAVE_STATE, 0, &state) != M64ERR_SUCCESS ||
            state.len <= 0 || state.len > maxState) return;
        auto compressed = qCompress(state.buffer, state.len, 1);
        QDataStream stream(&cache);
        configure(stream);
        stream << record << int(compressed.size());
        cache.write(compressed);
    }

    void step(const uint32_t* words, size_t bytes)
    {
        const int record = GetPifReplayFrameIndex();
        if (record == last || record < 1 || record >= total || !error.empty()) return;
        last = record;
        if (record % 120 == 0)
        {
            fprintf(stderr, "LAB %d %d %d\n", record, total, sampler.game);
            fflush(stderr);
        }
        const auto frame = sampler.sample(words, bytes, record);
        if (!sampler.inGame || std::none_of(frame.ports.begin(), frame.ports.end(),
            [](auto& f) { return f.present; })) return;
        if (count >= int(practice::maxFrames)) return fail("Session exceeds 360,000 playable frames.");
        int w = 0, h = 0;
        core->readScreen(nullptr, &w, &h);
        if (w < 1 || h < 1 || w > 4096 || h > 4096 || w % 4)
            return fail("Could not capture the game display.");
        if (screen.size() != QSize(w,h)) screen = QImage(w,h,QImage::Format_RGB888);
        core->readScreen(screen.bits(), &w, &h);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        QImage view = screen.flipped(Qt::Vertical);
#else
        QImage view = screen.mirrored(false, true);
#endif
        if (w != 320 || h != 240) view = view.scaled(320,240);
        QByteArray jpg;
        QBuffer dest(&jpg);
        dest.open(QIODevice::WriteOnly);
        entries << output.pos() << frame;
        if (!view.save(&dest, "JPEG", 73) || output.write(jpg) != jpg.size())
            return fail("Cannot write the preview. Check free disk space and the JPEG plugin.");
        ++count;
        checkpoint(record);
    }
};

// Worker runs one conversion in its own process. Both callbacks execute on its core thread.
Capture* current = nullptr;
void tick(unsigned int)
{
    ResetPifReplayFrameSync();
    if (IsPifReplayFinished()) return current->core->stop();
    if (++current->ticks > current->total * 3LL + 3600)
        return current->fail("The replay stopped advancing.");
    if (current->ticks == 1)
    {
        int off = 0;
        current->core->coreDoCommand(M64CMD_CORE_STATE_SET, M64CORE_SPEED_LIMITER, &off);
    }
}

QByteArray decompress(const QByteArray& input, int limit)
{
    if (input.size() < 5) return {};
    const auto size = qFromBigEndian<quint32>(input.constData());
    if (!size || size > quint32(limit)) return {};
    QByteArray out(int(size), Qt::Uninitialized);
    if (!CoreZlibInflateExact(input.constData()+4, input.size()-4, out.data(), size)) return {};
    return out;
}
}

bool ExportPractice(EmulatorProxy& core, const KrecData& data, const std::filesystem::path& source,
                    const std::filesystem::path& rom, const std::filesystem::path& destination,
                    std::string* error)
{
    auto fail = [&](const char* why) { if (error) *error = why; return false; };
    QFile input(source), game(rom);
    if (!input.open(QIODevice::ReadOnly) || input.size() > maxInput || !game.open(QIODevice::ReadOnly))
        return fail("Cannot read the ROM or recording.");
    const auto raw = input.readAll();
    QCryptographicHash hash(QCryptographicHash::Md5);
    if (!hash.addData(&game)) return fail("Cannot identify ROM.");
    const auto digest = hash.result();
    Capture c;
    c.core = &core;
    c.total = data.totalInputFrames;
    c.sampler.variant = practice::identify(digest.toHex().toStdString());
    if (int(c.sampler.variant) == 0)
        return fail("Use a .z64 ROM of Smash Remix 2.0.1, Smash 64 US/JP or 19XX TE 1.6 US.");
    if (data.header.numPlayers < 2 || data.header.numPlayers > 4 ||
        data.inputData.size() != size_t(c.total) * 4 * data.header.numPlayers)
        return fail("Expected a complete recording with two to four controller ports.");
    using SetBoundary = void (*)(void (*)(const uint32_t*, size_t));
#ifdef _WIN32
    auto hook = reinterpret_cast<SetBoundary>(GetProcAddress((HMODULE)core.getCoreHandle(), "set_replay_boundary_callback"));
#else
    auto hook = reinterpret_cast<SetBoundary>(dlsym(core.getCoreHandle(), "set_replay_boundary_callback"));
#endif
    if (!hook) return fail("The bundled emulator core is required.");
    c.output.setFileName(QString::fromStdU32String(destination.u32string()));
    if (!c.output.open(QIODevice::WriteOnly)) return fail("Cannot create practice file in the selected folder.");
    c.output.write(magic);
    c.output.write(digest);
    auto compressed = qCompress(raw, 4);
    QDataStream stream(&c.output);
    configure(stream);
    stream << int(compressed.size());
    c.output.write(compressed);
    configure(c.entries);
    c.cache.setFileName(cachePath(raw,digest));
    QDir().mkpath(QFileInfo(c.cache.fileName()).absolutePath());
    if (!c.cache.open(QIODevice::WriteOnly)) fprintf(stderr, "Local seek cache unavailable.\n");
    current = &c;
    InitializePifReplay(&data);
    core.setPifCallback(PifReplayCallback);
    core.setFrameCallback(tick);
    hook([](const uint32_t* words, size_t bytes) { current->step(words,bytes); });
    auto result = core.execute();
    hook(nullptr);
    current = nullptr;
    if (!c.error.empty()) return fail(c.error.c_str());
    if (result != M64ERR_SUCCESS || !IsPifReplayFinished()) return fail("Playback ended before conversion finished.");
    if (!c.count) return fail("No VS matches found. Check that the recording plays in sync with this ROM.");
    auto index = qCompress(c.index, 3);
    c.output.write(index);
    stream << int(index.size()) << c.count;
    if (!c.output.commit()) return fail("Cannot finish the practice file. Check disk space.");
    if (c.cache.isOpen()) c.cache.commit();
    return true;
}

bool PracticeArchive::open(const QString& path, QString& error)
{
    file.close();
    file.setFileName(path);
    error = "Cannot read this practice recording.";
    if (!file.open(QIODevice::ReadOnly)) return false;
    if (file.read(8) != magic)
    {
        error = "This viewer opens practice RMGRs. Choose a KREC to convert it.";
        return false;
    }
    romHash = file.read(16);
    QDataStream stream(&file);
    configure(stream);
    int size = 0, count = 0;
    stream >> size;
    if (size <= 0 || size > maxInput + 65536) return false;
    inputs = decompress(file.read(size), maxInput);
    if (inputs.size() < 272 || !(inputs.startsWith("KRC0") ||
        (inputs.startsWith("KRC1") && inputs.size() >= 400))) return false;
    const auto players = qFromLittleEndian<qint32>(inputs.constData()+268);
    if (players < 2 || players > 4 || !inputs.mid(132,128).contains('\0')) return false;
    const auto start = file.pos();
    if (!file.seek(file.size()-8)) return false;
    stream >> size >> count;
    if (size <= 0 || size > maxIndex || count < 1 || count > int(practice::maxFrames)) return false;
    const qint64 end = file.size()-8-size;
    if (end <= start || !file.seek(end)) return false;
    const auto index = decompress(file.read(size), maxIndex);
    if (index.size() != count * 172) return false;
    QDataStream in(index);
    configure(in);
    offsets.resize(count+1);
    frames.resize(count);
    int record = 0;
    for (int i=0; i<count; ++i)
    {
        auto& f = frames[i];
        in >> offsets[i] >> f;
        if (in.status() != QDataStream::Ok || offsets[i] < start || offsets[i] >= end ||
            (i && offsets[i] <= offsets[i-1]) || f.record <= record || f.record > inputs.size() ||
            f.number < 0 || f.number > count || f.game <= 0 || f.game > int(practice::maxFrames) ||
            (i && f.game < frames[i-1].game) || (i && offsets[i]-offsets[i-1] > maxPicture))
            return false;
        record = f.record;
    }
    offsets.back() = end;
    if (!in.atEnd() || end-offsets[count-1] > maxPicture || image(0).isNull()) return false;
    error.clear();
    return true;
}

QImage PracticeArchive::image(int i)
{
    if (i < 0 || i >= int(frames.size())) return {};
    const auto len = offsets[i+1] - offsets[i];
    if (len > maxPicture || !file.seek(offsets[i])) return {};
    QBuffer data;
    data.setData(file.read(len));
    data.open(QIODevice::ReadOnly);
    QImageReader reader(&data, "JPEG");
    return reader.size() == QSize(320,240) ? reader.read() : QImage{};
}

void PracticeArchive::resumePoint(practice::Drill& drill) const
{
    QFile cache(cachePath(inputs,romHash));
    if (!cache.open(QIODevice::ReadOnly)) return;
    QDataStream in(&cache);
    configure(in);
    qint64 best = -1;
    int length = 0;
    while (!in.atEnd())
    {
        int record, size;
        in >> record >> size;
        if (in.status() != QDataStream::Ok || size < 5 || size > maxState ||
            record >= drill.start.record || cache.bytesAvailable() < size) break;
        best = cache.pos();
        length = size;
        drill.resumeRecord = record;
        if (!cache.seek(best + size)) break;
    }
    if (best < 0 || !cache.seek(best)) return;
    const auto bytes = decompress(cache.read(length), maxState);
    if (!bytes.isEmpty()) drill.resume = std::make_shared<std::vector<unsigned char>>(bytes.begin(),bytes.end());
}

int PracticeArchive::localPort() const
{
    return std::clamp(int(qFromLittleEndian<quint32>(inputs.constData()+264)), 1, 4)-1;
}

QString PracticeArchive::name(int port) const
{
    if (!inputs.startsWith("KRC1")) return {};
    return QString::fromUtf8(inputs.mid(272+32*port,32).split('\0').first()).trimmed();
}
}
