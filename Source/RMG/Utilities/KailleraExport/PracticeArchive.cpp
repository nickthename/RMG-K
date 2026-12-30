#include "PracticeArchive.hpp"
#include "PracticeVideo.hpp"
#include "EmulatorProxy.hpp"
#include "KrecParser.hpp"
#include "PifReplay.hpp"
#include <RMG-Core/Practice/Combo.hpp>
#include <RMG-Core/Directories.hpp>
#include <RMG-Core/Compression.hpp>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QImageReader>
#include <QSaveFile>
#include <QMap>
#include <QLocalSocket>
#include <QCoreApplication>
#include <QtEndian>
#include <algorithm>
#include <cstdio>

namespace KailleraExport
{
namespace
{
// Private multi-game RMGR revision. All numeric fields are little endian.
// The trailing index keeps conversion streaming and random access O(1).
const QByteArray legacy("RMGR\x80" "LAB", 8);
const QByteArray magic("RMGR\x81" "LAB", 8);
constexpr int maxInput = 64 << 20;
constexpr int maxIndex = 96 << 20;
constexpr int entryBytes = 172;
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
    const auto key = QCryptographicHash::hash(inputs + rom + "practice-v2", QCryptographicHash::Sha256);
    return QString::fromStdU32String(CoreGetUserCacheDirectory().u32string()) +
           "/Practice/" + QString::fromLatin1(key.toHex()) + ".seek";
}

// Reuse unchanged pages from the first checkpoint of each game. A restore
// needs at most two inflates, even on the last frame of a long game.
constexpr int page = 4096;

QByteArray decompress(const QByteArray&,int);
QByteArray restore(const QString& path,int target,int& saved)
{
    QFile cache(path);
    if (!cache.open(QIODevice::ReadOnly)) return {};
    QDataStream in(&cache);
    configure(in);
    qint64 base = -1, best = -1;
    int length = 0, baseLength = 0;
    while (!in.atEnd())
    {
        int record = 0, size = 0;
        in >> record >> size;
        if (in.status()!=QDataStream::Ok || record<1 || record>=target ||
            size < -maxState || size>maxState || std::abs(size)<5 ||
            cache.bytesAvailable()<std::abs(size)) break;
        if (size>0)
        {
            base = cache.pos();
            baseLength = size;
        }
        best = cache.pos();
        length = std::abs(size);
        saved = record;
        if (!cache.seek(best+length)) break;
    }
    if (base<0 || !cache.seek(base)) return {};
    auto bytes = decompress(cache.read(baseLength),maxState);
    if (bytes.isEmpty() || best==base) return bytes;
    if (!cache.seek(best)) return {};
    const auto delta = decompress(cache.read(length),maxState);
    if (delta.size()<4 || qFromLittleEndian<quint32>(delta.constData())!=bytes.size()) return {};
    for (int p=4; p<delta.size(); )
    {
        if (p+2>delta.size()) return {};
        const int off = page*qFromLittleEndian<quint16>(delta.constData()+p);
        p+=2;
        const int n = std::min(page,int(bytes.size())-off);
        if (n<=0 || p+n>delta.size()) return {};
        memcpy(bytes.data()+off,delta.constData()+p,n);
        p+=n;
    }
    return bytes;
}

QByteArray thumbnailJpeg(EmulatorProxy* core,QImage& screen)
{
    int w = 0,h = 0;
    core->readScreen(nullptr,&w,&h);
    if (w<1 || h<1 || w>4096 || h>4096 || w%4) return {};
    if (screen.size()!=QSize(w,h)) screen = QImage(w,h,QImage::Format_RGB888);
    core->readScreen(screen.bits(),&w,&h);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    QImage view = screen.flipped(Qt::Vertical);
#else
    QImage view = screen.mirrored(false,true);
#endif
    view = view.scaled(192,144,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    QByteArray jpg;
    QBuffer dest(&jpg);
    dest.open(QIODevice::WriteOnly);
    if (!view.save(&dest,"JPEG",54)) return {};
    return jpg;
}

void video(EmulatorProxy* core,bool on)
{
    // Keep input polling active during a seek. Suppressing screen
    // updates alone still renders every display list at full size.
    const int flags = M64FRAME_OUTPUT_INPUT | (on ? M64FRAME_OUTPUT_VIDEO : M64FRAME_OUTPUT_SKIP_DLIST);
    core->coreDoCommand(M64CMD_FRAME_OUTPUT_SET,flags,nullptr);
}

struct Capture
{
    EmulatorProxy* core;
    practice::Sampler sampler;
    QSaveFile output, cache;
    // Keep the atomic RMGR/cache writers intact. The GUI also gets a temporary
    // copy of the header and thumbnails plus an append-only index and seek log.
    QFile pictures, batches, checkpoints;
    int published = 0, publishedIcons = 0, lastIcon = -1;
    QByteArray index;
    QDataStream entries{&index, QIODevice::WriteOnly};
    QImage screen;
    std::vector<unsigned char> buffer;
    QByteArray base;
    QMap<int,practice::StockIcon> icons;
    int total, count = 0, last = -1, lastSave = -600, ticks = 0;
    int game = 0, thumbnail = 0;
    qint64 pictureStart = 0;
    std::string error;

    void fail(const char* reason)
    {
        error = reason;
        core->stop();
    }

    void publish()
    {
        // A new game's first four frames point at its first thumbnail. Wait
        // for the JPEG before making any of those offsets visible.
        if (!batches.isOpen() || count == published || pictureStart == output.pos()) return;
        QDataStream out(&batches);
        configure(out);
        out << count << output.pos() << int(icons.size() - publishedIcons);
        for (auto i = icons.upperBound(lastIcon); i != icons.cend(); ++i)
        {
            out << i.key();
            for (auto pixel : i.value()) out << quint16(pixel);
            lastIcon = i.key();
        }
        publishedIcons = int(icons.size());
        const auto bytes = (count - published) * entryBytes;
        out.writeRawData(index.constData() + published * entryBytes, bytes);
        if (out.status() != QDataStream::Ok || !batches.flush() || !pictures.flush() ||
            !checkpoints.flush() || pictures.pos() != output.pos())
        {
            batches.close(); // A live preview failure must not spoil the conversion.
            return;
        }
        published = count;
        fprintf(stderr, "LABREADY %d\n", published);
        fflush(stderr);
    }

    void checkpoint(int record, bool first)
    {
        if ((!cache.isOpen() && !checkpoints.isOpen()) || (!first && record-lastSave<600)) return;
        lastSave = record;
        buffer.resize(maxState);
        Snapshot state{buffer.data(), maxState, 0x46554c4c, record};
        if (core->coreDoCommand(M64CMD_ROLLBACK_SAVE_STATE, 0, &state) != M64ERR_SUCCESS ||
            state.len <= 0 || state.len > maxState) return;
        const auto* data = reinterpret_cast<const char*>(buffer.data());
        const bool full = first || base.size()!=state.len;
        QByteArray compressed;
        if (full)
        {
            base = QByteArray(data,state.len);
            compressed = qCompress(base,1);
        }
        else
        {
            QByteArray delta;
            QDataStream out(&delta,QIODevice::WriteOnly);
            configure(out);
            out << state.len;
            for (int pos=0; pos<state.len; pos+=page)
            {
                const int length = std::min(page,state.len-pos);
                if (!memcmp(base.constData()+pos,data+pos,length)) continue;
                out << quint16(pos/page);
                out.writeRawData(data+pos,length);
            }
            compressed = qCompress(delta,1);
        }
        auto write = [&](QFileDevice& dest) {
            if (!dest.isOpen()) return;
            QDataStream stream(&dest);
            configure(stream);
            stream << record << (full ? 1 : -1)*int(compressed.size());
            dest.write(compressed);
        };
        write(cache);
        write(checkpoints);
    }

    void step(const uint32_t* words, size_t bytes)
    {
        const int record = GetPifReplayFrameIndex();
        if (record == last || record < 1 || record >= total || !error.empty()) return;
        last = record;
        if (record % 120 == 0)
        {
            publish();
            fprintf(stderr, "LAB %d %d %d\n", record, total, sampler.game);
            fflush(stderr);
        }
        auto frame = sampler.sample(words, bytes, record);
        if (!sampler.inGame || std::none_of(frame.ports.begin(), frame.ports.end(),
            [](auto& f) { return f.present; })) return;
        if (count >= int(practice::maxFrames)) return fail("Session exceeds 360,000 playable frames.");
        const bool first = game!=frame.game;
        if (first)
        {
            game = frame.game;
            for (int port=0;port<4;port++)
                if (frame.ports[port].present)
                    icons.insert(game*4+port,sampler.stock(words,bytes,port));
            thumbnail = count+4;
            pictureStart = output.pos();
            video(core,true);
        }
        if (count>=thumbnail)
        {
            pictureStart = output.pos();
            const auto jpg = thumbnailJpeg(core,screen);
            if (jpg.isEmpty() || output.write(jpg)!=jpg.size())
                return fail("Cannot write the preview. Check free disk space and the JPEG plugin.");
            if (pictures.isOpen()) pictures.write(jpg);
            thumbnail = count+60;
            video(core,false);
        }
        if (count==thumbnail-4) video(core,true);
        entries << pictureStart << frame;
        ++count;
        checkpoint(record,first);
        if (!published && count == 5) publish();
    }
};

// A short-lived renderer per open viewer. Requests are inclusive ranges of
// input records. The GUI owns the pipe and can supersede a range at any VI.
struct Preview
{
    EmulatorProxy* core = nullptr;
    QLocalSocket socket;
    QString cache, workingCache;
    int first = 0, end = -1, last = -1, total = 0;
    int ports = 0, recorded = 0, handoff = 0, player = 0, opponent = 1;
    std::vector<practice::combo::Pads> track;
    // Keep a few local states behind the playhead for backward steps.
    // A combo also needs a warm-up point just before its first pad.
    QMap<int,QByteArray> checkpoints;
    bool changed = false;
    bool drawing = true;
    QByteArray boot;
    int bootRecord = -1;
    bool started = false;
    QSharedMemory pixels;
    std::array<bool,PracticeVideo::buffers> busy{};
    std::string error;

    void stop(const char* detail = "")
    {
        error = detail;
        core->stop();
    }

    // Receive a bounded track on the private viewer socket. No replay
    // input or persistent seek cache is modified.
    bool changeTrack(int revision, int record)
    {
        auto wait = [&](int bytes) {
            while (socket.bytesAvailable() < bytes)
                if (!socket.waitForReadyRead(3000)) return false;
            return true;
        };
        const int previous = handoff, oldPlayer = player, oldOpponent = opponent;
        int count;
        if (!wait(16) || !PracticeVideo::read(socket,handoff,count) ||
            !PracticeVideo::read(socket,player,opponent) ||
            count < 0 || count > practice::combo::maxLength ||
            (count && (handoff < 1 || handoff >= recorded || player < 0 || player >= ports ||
                       opponent < 0 || opponent >= ports || player == opponent)) ||
            !wait(count*8)) return false;
        const auto data = socket.read(count*8);
        if (data.size() != count*8) return false;
        if (!count) handoff = 0;
        auto old = std::move(track);
        track.resize(count);
        for (int i = 0; i < count; ++i)
        {
            const auto* src = data.constData()+i*8;
            track[i] = {qFromLittleEndian<quint32>(src),qFromLittleEndian<quint32>(src+4)};
        }
        // Keep the unmodified part of the recording, even when changing
        // tracks in the middle of a long seek to the practice cursor.
        int shared = std::min(previous ? previous : recorded,handoff ? handoff : recorded);
        if (handoff && previous == handoff && player == oldPlayer && opponent == oldOpponent)
        {
            // Branches often share a long prefix. A snapshot just before
            // the first different pad is still valid on the new track.
            const auto common = std::mismatch(track.begin(),track.end(),old.begin(),old.end());
            shared = handoff + int(common.first-track.begin());
        }
        while (!checkpoints.isEmpty() && checkpoints.lastKey() > shared)
            checkpoints.remove(checkpoints.lastKey());
        total = count ? std::max(recorded,handoff+count+1) : recorded;
        changed |= record > shared;
        first = 0;
        end = -1;
        return PracticeVideo::send(socket,-1,revision);
    }

    void step()
    {
        int record = GetPifReplayFrameIndex();
        if (record==last || record<1) return;
        do
        {
            last = record;
            render(record);
        } while (last<0 && socket.state()==QLocalSocket::ConnectedState);
        if (record >= handoff && record-handoff < int(track.size()))
        {
            const auto pads = track[record-handoff];
            SetPifReplayPads(player,pads.player,opponent,pads.opponent);
        }
    }

    void cachePosition(int record)
    {
        constexpr int interval = 36;
        const int anchor = (track.empty() ? first : handoff)-5;
        // Also save the run-up to a paused seek. The first backward
        // cache miss is just before the warm-up for that seek.
        if (record < anchor-(track.empty() ? 2*interval : 0) ||
            (record-anchor)%interval || checkpoints.contains(record)) return;
        QByteArray bytes(maxState,Qt::Uninitialized);
        Snapshot state{reinterpret_cast<unsigned char*>(bytes.data()),maxState,0,record};
        if (core->coreDoCommand(M64CMD_ROLLBACK_SAVE_STATE,0,&state)!=M64ERR_SUCCESS ||
            state.len<1 || state.len>maxState) return;
        bytes.resize(state.len);
        bytes.squeeze();
        checkpoints.insert(record,std::move(bytes));
        if (checkpoints.size() > 5)
        {
            // Pin the handoff on a combo. On the original replay drop
            // the most distant checkpoint in either direction.
            auto oldest = checkpoints.begin();
            if (track.empty() && checkpoints.lastKey()-record > record-oldest.key())
                checkpoints.remove(checkpoints.lastKey());
            else
                checkpoints.erase(!track.empty() && oldest.key() == anchor ? ++oldest : oldest);
        }
    }

    void render(int& record)
    {
        if (bootRecord<0)
        {
            boot.resize(maxState);
            Snapshot state{reinterpret_cast<unsigned char*>(boot.data()),maxState,0x46554c4c,record};
            if (core->coreDoCommand(M64CMD_ROLLBACK_SAVE_STATE,0,&state)!=M64ERR_SUCCESS ||
                state.len<1 || state.len>maxState) return stop("Cannot save preview starting point.");
            boot.resize(state.len);
            bootRecord = record;
        }

        if (record%8==0) QCoreApplication::processEvents();
        int slot = 0;
        for (;;)
        {
            if (socket.state()!=QLocalSocket::ConnectedState) return stop();
            if (socket.bytesAvailable()<PracticeVideo::messageBytes)
            {
                // No pixel buffer needed when fast-forwarding to a seek.
                if (record<first) break;
                slot = int(std::find(busy.begin(),busy.end(),false)-busy.begin());
                if (record<=end && slot<PracticeVideo::buffers) break;
                if (!socket.waitForReadyRead(-1)) return stop();
                continue;
            }
            int begin, through;
            if (!PracticeVideo::read(socket,begin,through)) return stop();
            if (begin == -1)
            {
                if (!changeTrack(through,record)) return stop("Invalid combo preview track.");
                continue;
            }
            if (begin==0)
            {
                if (through<0 || through>=PracticeVideo::buffers || !busy[through])
                    return stop("Invalid preview buffer release.");
                busy[through] = false;
                continue;
            }
            if (begin<1 || through<begin || through>=total) return stop("Invalid preview range.");
            // A string of manual steps can outrun the renderer. Keep the
            // entire window the viewer still expects, but stop drawing
            // frames that it would immediately discard. During playback
            // the clock waits for each frame, so its window stays intact.
            if (begin==end+1)
            {
                const int recent = through - PracticeVideo::ahead - PracticeVideo::history;
                if (record < recent-5) first = std::max(first,recent);
                end = through;
                continue;
            }
            first = begin;
            end = through;
            if (changed || first<record || first>record+150)
            {
                int saved = -1;
                // A seek point from the original recording is only usable
                // before our first replacement input.
                const int anchor = track.empty() ? first-5 : std::min(handoff,first)-5;
                QByteArray bytes;
                auto checkpoint = checkpoints.upperBound(first-5);
                if (checkpoint != checkpoints.begin())
                {
                    --checkpoint;
                    saved = checkpoint.key();
                    bytes = checkpoint.value();
                }
                if (bytes.isEmpty() || anchor-saved > 600)
                {
                    // A far-away checkpoint from another seek mustn't
                    // displace a newer one in the local recording cache.
                    int at = -1;
                    QByteArray disk;
                    if (!workingCache.isEmpty()) disk = restore(workingCache,anchor,at);
                    if (disk.isEmpty()) disk = restore(cache,anchor,at);
                    if (!disk.isEmpty() && at > saved)
                    {
                        saved = at;
                        bytes = std::move(disk);
                    }
                }
                if (bytes.isEmpty())
                {
                    bytes = boot;
                    saved = bootRecord;
                }
                if (changed || first<record || saved>record)
                {
                    Snapshot state{reinterpret_cast<unsigned char*>(bytes.data()),int(bytes.size()),0,saved};
                    if (core->coreDoCommand(M64CMD_ROLLBACK_LOAD_STATE,0,&state)!=M64ERR_SUCCESS)
                        return stop("Could not seek in the preview.");
                    SeekPifReplay(saved);
                    last = record = saved;
                }
                changed = false;
            }
        }
        cachePosition(record);
        const bool needVideo = record>=first-5;
        if (drawing!=needVideo)
        {
            drawing = needVideo;
            video(core,drawing);
        }
        if (record<first) return;
        int w = 0, h = 0;
        core->readScreen(nullptr,&w,&h);
        if (w!=PracticeVideo::width || h!=PracticeVideo::height)
            return stop("Unexpected preview resolution.");
        auto* dest = static_cast<uchar*>(pixels.data()) + slot*PracticeVideo::frameBytes;
        core->readScreen(dest,&w,&h);
        busy[slot] = true;
        if (!PracticeVideo::send(socket,record,slot)) return stop();
        socket.flush();
        // Park here before PIF consumes the final input. A later seek back
        // must still be able to resume in this same emulator instance.
        if (record==total-1)
        {
            end = -1;
            last = -1;
            return;
        }
    }
};

Preview* renderer = nullptr;
void previewTick(unsigned int)
{
    ResetPifReplayFrameSync();
    if (!renderer->started)
    {
        renderer->started = true;
        int off = 0;
        renderer->core->coreDoCommand(M64CMD_CORE_STATE_SET,M64CORE_SPEED_LIMITER,&off);
    }
    if (IsPifReplayFinished()) renderer->stop();
}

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
        video(current->core,false);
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
                    std::string* error, const QString& pipe, const PracticeArchive* preview)
{
    auto fail = [&](const char* why) { if (error) *error = why; return false; };
    QFile input(source), game(rom);
    if ((!preview && (!input.open(QIODevice::ReadOnly) || input.size()>maxInput)) || !game.open(QIODevice::ReadOnly))
        return fail("Cannot read the ROM or recording.");
    const auto raw = preview ? preview->inputs : input.readAll();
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
    auto hook = core.replayBoundary();
    if (!hook) return fail("The bundled emulator core is required.");
    if (preview)
    {
        if (preview->digest()!=QString::fromLatin1(digest.toHex())) return fail("Preview ROM mismatch.");
        Preview live;
        live.core = &core;
        live.recorded = live.total = c.total;
        live.ports = data.header.numPlayers;
        live.cache = cachePath(raw,digest);
        if (preview->growing()) live.workingCache = preview->workingDirectory()+"/live.seek";
        live.pixels.setKey(pipe+"-rgb");
        if (!live.pixels.attach() || live.pixels.size()<PracticeVideo::sharedBytes)
            return fail("Cannot attach to the viewer's video buffers.");
        live.socket.connectToServer(pipe);
        if (!live.socket.waitForConnected(5000)) return fail("Cannot connect to viewer.");
        renderer = &live;
        InitializePifReplay(&data);
        core.setPifCallback(PifReplayCallback);
        core.setFrameCallback(previewTick);
        hook([](const uint32_t*,size_t){ renderer->step(); });
        const auto result = core.execute();
        hook(nullptr);
        renderer = nullptr;
        if (!live.error.empty()) return fail(live.error.c_str());
        return result==M64ERR_SUCCESS;
    }
    c.output.setFileName(QString::fromStdU32String(destination.u32string()));
    if (!c.output.open(QIODevice::WriteOnly)) return fail("Cannot create practice file in the selected folder.");
    auto compressed = qCompress(raw, 4);
    auto header = [&](QFileDevice& dest) {
        dest.write(magic);
        dest.write(digest);
        QDataStream out(&dest);
        configure(out);
        out << int(compressed.size());
        dest.write(compressed);
    };
    header(c.output);
    if (qEnvironmentVariableIsSet("RMG_PRACTICE_GROWING"))
    {
        const auto dir = QFileInfo(c.output.fileName()).absolutePath();
        c.pictures.setFileName(dir+"/live.pictures");
        c.checkpoints.setFileName(dir+"/live.seek");
        c.batches.setFileName(dir+"/live.index");
        if (c.pictures.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
            c.checkpoints.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
            c.batches.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            header(c.pictures);
    }
    QDataStream stream(&c.output);
    configure(stream);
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
    // A recording may end fewer than four frames after VS begins.
    if (c.pictureStart==c.output.pos())
    {
        QImage blank(192,144,QImage::Format_RGB32);
        blank.fill(Qt::black);
        if (!blank.save(&c.output,"JPEG")) return fail("Cannot write last preview.");
    }
    c.entries << int(c.icons.size());
    for (auto i=c.icons.cbegin();i!=c.icons.cend();++i)
    {
        c.entries << i.key();
        for (auto pixel : i.value()) c.entries << quint16(pixel);
    }
    auto index = qCompress(c.index, 3);
    c.output.write(index);
    stream << int(index.size()) << c.count;
    if (!c.output.commit()) return fail("Cannot finish the practice file. Check disk space.");
    if (c.cache.isOpen()) c.cache.commit();
    return true;
}

namespace
{
bool validInputs(const QByteArray& inputs)
{
    if (inputs.size() < 272 || !(inputs.startsWith("KRC0") ||
        (inputs.startsWith("KRC1") && inputs.size() >= 400))) return false;
    const auto players = qFromLittleEndian<qint32>(inputs.constData()+268);
    return players >= 2 && players <= 4 && inputs.mid(132,128).contains('\0');
}
}

bool Situation::save(const QString& path, const QByteArray& inputs) const
{
    const auto title = name.toUtf8();
    if (title.isEmpty() || title.size()>512 || romHash.size()!=16 || !validInputs(inputs)) return false;
    QByteArray thumb;
    QBuffer buf(&thumb);
    if (!buf.open(QIODevice::WriteOnly) ||
        !picture.scaled(192,144,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).save(&buf,"JPEG",85))
        return false;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) return false;
    QDataStream stream(&out);
    configure(stream);
    out.write("S64DRL01",8);
    out.write(romHash);
    stream << drill.player << drill.opponent << drill.start << drill.handoff
           << int(title.size()) << int(thumb.size());
    out.write(title);
    out.write(thumb);
    out.write(qCompress(inputs,4));
    return stream.status()==QDataStream::Ok && out.commit();
}

bool Situation::read(const QString& path, QByteArray* inputs)
{
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly) || in.read(8)!="S64DRL01") return false;
    romHash = in.read(16);
    QDataStream stream(&in);
    configure(stream);
    int names = 0, bytes = 0;
    stream >> drill.player >> drill.opponent >> drill.start >> drill.handoff >> names >> bytes;
    if (stream.status()!=QDataStream::Ok || names<1 || names>512 || bytes<1 || bytes>maxPicture ||
        drill.player<0 || drill.player>3 || drill.opponent<0 || drill.opponent>3 ||
        drill.player==drill.opponent || drill.start.record<1 ||
        drill.handoff.record<drill.start.record || drill.handoff.game!=drill.start.game ||
        drill.handoff.number<0 || drill.handoff.number>int(practice::maxFrames)) return false;
    name = QString::fromUtf8(in.read(names));
    QBuffer buf;
    buf.setData(in.read(bytes));
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf,"JPEG");
    if (reader.size()!=QSize(192,144) || !reader.read(&picture) ||
        in.bytesAvailable()<5 || in.bytesAvailable()>maxInput+65536) return false;
    if (inputs)
    {
        *inputs = decompress(in.readAll(),maxInput);
        if (!validInputs(*inputs) || drill.handoff.record>inputs->size()) return false;
    }
    return true;
}

bool PracticeArchive::openHeader(const QString& path, QString& error)
{
    file.close();
    batches.close();
    workingCache.clear();
    file.setFileName(path);
    error = "Cannot read this practice recording.";
    if (!file.open(QIODevice::ReadOnly)) return false;
    auto signature = file.read(8);
    sparse = signature==magic;
    icons.clear();
    if (!sparse && signature!=legacy)
    {
        error = "This viewer opens practice RMGRs. Choose a KREC to convert it.";
        return false;
    }
    romHash = file.read(16);
    QDataStream stream(&file);
    configure(stream);
    int size = 0;
    stream >> size;
    if (size <= 0 || size > maxInput + 65536) return false;
    inputs = decompress(file.read(size), maxInput);
    return validInputs(inputs);
}

QString PracticeArchive::workingDirectory() const
{
    return QFileInfo(file.fileName()).absolutePath();
}

bool PracticeArchive::openGrowing(const QString& directory, QString& error, bool headerOnly)
{
    if (!openHeader(directory+"/live.pictures", error) || !sparse) return false;
    workingCache = directory+"/live.seek";
    if (headerOnly)
    {
        error.clear();
        file.close(); // The HD renderer needs just the original inputs and ROM digest.
        return true;
    }
    batches.setFileName(directory+"/live.index");
    offsets = {file.pos()};
    frames.clear();
    if (!batches.open(QIODevice::ReadOnly)) return false;
    error.clear();
    return true;
}

bool PracticeArchive::appendThrough(int published)
{
    if (!growing() || published <= int(frames.size()) || published > int(practice::maxFrames)) return false;
    QDataStream in(&batches);
    configure(in);
    const int original = int(frames.size());
    const auto oldEnd = offsets.back();
    auto fail = [&] {
        frames.resize(original);
        offsets.resize(original+1);
        offsets.back() = oldEnd;
        return false;
    };
    while (int(frames.size()) < published)
    {
        int count = 0, n = 0;
        qint64 end = 0;
        in >> count >> end >> n;
        const int from = int(frames.size());
        if (count <= from || count > published || end < offsets.back() || end > file.size() ||
            n < 0 || n > 4*(count-from) || !readIcons(in,n)) return fail();
        offsets.pop_back();
        for (int i = from; i < count; ++i)
        {
            qint64 pos = 0;
            practice::Frame frame;
            in >> pos >> frame;
            if (in.status()!=QDataStream::Ok || pos >= end ||
                pos < (i ? offsets.back() : oldEnd) || frame.record <= (i ? frames.back().record : 0) ||
                frame.record > inputs.size() || frame.game < 1 || frame.game > int(practice::maxFrames) ||
                (i && frame.game < frames.back().game)) return fail();
            offsets.push_back(pos);
            frames.push_back(frame);
        }
        offsets.push_back(end);
    }
    return true;
}

bool PracticeArchive::open(const QString& path, QString& error)
{
    if (!openHeader(path,error)) return false;
    const auto start = file.pos();
    QDataStream stream(&file);
    configure(stream);
    int size = 0, count = 0;
    if (!file.seek(file.size()-8)) return false;
    stream >> size >> count;
    if (size <= 0 || size > maxIndex || count < 1 || count > int(practice::maxFrames)) return false;
    const qint64 end = file.size()-8-size;
    if (end <= start || !file.seek(end)) return false;
    const auto index = decompress(file.read(size), maxIndex);
    if (index.size() < count * entryBytes) return false;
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
            (i && (offsets[i]<offsets[i-1] || (!sparse && offsets[i]==offsets[i-1]))) || f.record <= record || f.record > inputs.size() ||
            f.number < 0 || f.number > count || f.game <= 0 || f.game > int(practice::maxFrames) ||
            (i && f.game < frames[i-1].game) || (i && offsets[i]-offsets[i-1] > maxPicture))
            return false;
        record = f.record;
    }
    if (sparse)
    {
        int n = 0;
        in >> n;
        if (n<0 || n>4*count || index.size()!=count*entryBytes+4+164*n) return false;
        if (!readIcons(in,n)) return false;
    }
    offsets.back() = end;
    if (!in.atEnd() || end-offsets[count-1] > maxPicture || image(0).isNull()) return false;
    error.clear();
    return true;
}

bool PracticeArchive::readIcons(QDataStream& in, int n)
{
    for (int i=0;i<n;++i)
    {
        int key = 0;
        in >> key;
        QImage icon(8,10,QImage::Format_ARGB32);
        bool visible = false;
        for (int y=0;y<10;++y)
            for (int x=0;x<8;++x)
            {
                quint16 v = 0;
                in >> v;
                if (v&1) visible = true;
                icon.setPixel(x,y,qRgba((v>>11)*255/31,((v>>6)&31)*255/31,
                                         ((v>>1)&31)*255/31,(v&1)*255));
            }
        if (visible) icons.insert(key,icon);
    }
    return in.status()==QDataStream::Ok;
}

QImage PracticeArchive::image(int i)
{
    if (i < 0 || i >= int(frames.size())) return {};
    const auto next = std::upper_bound(offsets.begin()+i,offsets.end(),offsets[i]);
    if (next==offsets.end()) return {};
    const auto len = *next-offsets[i];
    if (len > maxPicture || !file.seek(offsets[i])) return {};
    QBuffer data;
    data.setData(file.read(len));
    data.open(QIODevice::ReadOnly);
    QImageReader reader(&data, "JPEG");
    return reader.size() == (sparse ? QSize(192,144) : QSize(320,240)) ? reader.read() : QImage{};
}

void PracticeArchive::resumePoint(practice::Drill& drill) const
{
    resumePoint(drill,inputs,romHash,workingCache);
}

void PracticeArchive::resumePoint(practice::Drill& drill, const QByteArray& inputs,
                                  const QByteArray& romHash, const QString& workingCache)
{
    drill.resume.reset();
    drill.resumeRecord = -1;
    const int target = drill.start.record - (drill.music ? 0 : practice::musicLeadRecords);
    auto bytes = !workingCache.isEmpty() ? restore(workingCache,target,drill.resumeRecord) : QByteArray{};
    if (bytes.isEmpty()) bytes = restore(cachePath(inputs,romHash),target,drill.resumeRecord);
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
