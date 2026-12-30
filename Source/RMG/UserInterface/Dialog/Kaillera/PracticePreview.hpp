#pragma once
#include "PracticeWorker.hpp"
#include "Utilities/KailleraExport/PracticeVideo.hpp"
#include <RMG-Core/Practice/Combo.hpp>
#include <QCache>
#include <QCoreApplication>
#include <QImage>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <QtEndian>
#include <algorithm>
#include <functional>

// One local emulator per open recording. Keep the images near the playhead
// in memory only. Search, scrubbing and takeover never depend on this worker.
class PracticePreview final : public QObject
{
public:
    std::function<void(int)> ready;
    std::function<void()> failed;

    PracticePreview(const QString& file,const QString& rom,bool growing)
    {
        debounce.setSingleShot(true);
        connect(&debounce,&QTimer::timeout,this,[this]{ request(); });
        server.setSocketOptions(QLocalServer::UserAccessOption);
        const auto name = "rmg-practice-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        pixels.setKey(name+"-rgb");
        if (!pixels.create(PracticeVideo::sharedBytes) || !server.listen(name))
        {
            QTimer::singleShot(0,this,[this]{ if (failed) failed(); });
            return;
        }
        connect(&server,&QLocalServer::newConnection,this,[this] {
            socket = server.nextPendingConnection();
            server.close();
            connect(socket,&QLocalSocket::readyRead,this,[this]{ receive(); });
            debounce.stop();
            if (revision) changeTrack();
            request();
        });
        connect(&worker,&QProcess::errorOccurred,this,[this](auto){ unavailable(); });
        connect(&worker,&QProcess::finished,this,[this]{ unavailable(); });
        configurePracticeWorker(worker, growing);
        worker.setStandardOutputFile(QProcess::nullDevice());
        worker.setStandardErrorFile(QProcess::nullDevice());
        available = true;
        worker.start(QCoreApplication::applicationFilePath(),{"--practice-preview",name,
                     "--export-krec",file,"--export-rom",rom});
    }

    ~PracticePreview() override
    {
        worker.disconnect(this);
        if (socket)
        {
            socket->disconnect(this);
            socket->abort();
        }
        if (worker.state()!=QProcess::NotRunning && !worker.waitForFinished(350))
        {
            worker.kill();
            worker.waitForFinished(1500);
        }
    }

    void track(int handoff = 0, int player = 0, int opponent = 1,
               const std::vector<practice::combo::Pads>& inputs = {})
    {
        debounce.stop();
        target = 0;
        from = to = -1;
        // Frame zero precedes the first replacement pad. Keep the sharp
        // still while the search promotes better routes at this cursor.
        const int previous = trackData.isEmpty() ? 0 : qFromLittleEndian<qint32>(trackData.constData());
        auto* still = handoff && (!previous || previous == handoff) ? images.take(handoff) : nullptr;
        images.clear();
        if (still) images.insert(handoff,still);
        ++revision;
        trackData.resize(16+int(inputs.size())*8);
        auto* dest = trackData.data();
        auto word = [&](quint32 value){ qToLittleEndian(value,dest); dest += 4; };
        word(handoff);
        word(inputs.size());
        word(player);
        word(opponent);
        for (const auto& input : inputs) { word(input.player); word(input.opponent); }
        if (socket) changeTrack();
    }

    void stopPrefetch()
    {
        // Re-sending the current track cancels outstanding frame requests
        // without invalidating the worker's reusable replay checkpoints.
        debounce.stop();
        target = 0;
        from = to = -1;
        if (!socket || !available) return;
        if (trackData.isEmpty()) trackData = QByteArray(16,0);
        ++revision;
        changeTrack();
    }

    QImage image(int record,int begin,int end,bool prefetch)
    {
        target = record;
        start = begin;
        limit = end;
        if (!prefetch && record == begin && from < 0)
            if (const auto* still = images.object(record)) return *still;
        if (available && (record<from || record>to || (prefetch && record+refill>to && to<end)))
        {
            if (prefetch)
            {
                debounce.stop();
                request();
            }
            else debounce.start(36);
        }
        else debounce.stop();
        auto* frame = images.object(record);
        return frame ? *frame : QImage{};
    }
    bool connected() const { return available && socket; }
    bool waiting(int record) const
    {
        return available && !images.contains(record);
    }

private:
    QLocalServer server;
    QLocalSocket* socket = nullptr;
    QProcess worker;
    QTimer debounce;
    // The whole requested window fits in the cache, including a few
    // already published frames when a seek supersedes a previous batch.
    static constexpr int history = PracticeVideo::history, ahead = PracticeVideo::ahead, refill = 8;
    QCache<int,QImage> images{28};
    QSharedMemory pixels;
    int target = 0, start = 0, limit = 0, from = -1, to = -1;
    int revision = 0, rendering = 0;
    QByteArray trackData;
    bool available = false;

    void changeTrack()
    {
        if (!PracticeVideo::send(*socket,-1,revision) || socket->write(trackData)!=trackData.size())
            unavailable();
    }

    void unavailable()
    {
        if (!available) return;
        available = false;
        if (failed) failed();
    }

    void request()
    {
        if (!socket || !target || !available) return;
        const int through = std::min(limit,target+ahead);
        // A step across the end of a paused batch is still sequential.
        const bool extend = from >= 0 && target>=from && target<=to+1;
        // Conversion can move the end of the game while the same paused
        // frame is requested again. Never send an empty extension.
        if (extend && through<=to) return;
        const int first = extend ? to+1 : std::max(start,target-history);
        from = extend ? std::max(from,target-history) : first;
        to = through;
        if (!PracticeVideo::send(*socket,first,to)) unavailable();
    }

    void receive()
    {
        while (socket->bytesAvailable()>=PracticeVideo::messageBytes)
        {
            int record, slot;
            if (!PracticeVideo::read(*socket,record,slot)) return unavailable();
            if (record == -1)
            {
                rendering = slot;
                continue;
            }
            if (record<1 || slot<0 || slot>=PracticeVideo::buffers)
            {
                socket->abort();
                return unavailable();
            }
            if (rendering==revision && record>=from && record<=to)
            {
                // OpenGL supplies bottom-up rows. Copy them into the cache
                // before allowing the renderer to overwrite this slot.
                const auto* src = static_cast<const uchar*>(pixels.constData()) + slot*PracticeVideo::frameBytes;
                const QImage rgb(src,PracticeVideo::width,PracticeVideo::height,
                                 PracticeVideo::bytesPerLine,QImage::Format_RGB888);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
                images.insert(record,new QImage(rgb.flipped(Qt::Vertical)));
#else
                images.insert(record,new QImage(rgb.mirrored(false,true)));
#endif
            }
            if (!PracticeVideo::send(*socket,0,slot)) return unavailable();
            if (rendering==revision && target==record && ready) ready(record);
        }
    }
};
