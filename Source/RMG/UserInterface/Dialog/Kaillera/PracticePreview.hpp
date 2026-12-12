#pragma once
#include "Utilities/KailleraExport/PracticeVideo.hpp"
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
            request();
        });
        connect(&worker,&QProcess::errorOccurred,this,[this](auto){ unavailable(); });
        connect(&worker,&QProcess::finished,this,[this]{ unavailable(); });
        auto env = QProcessEnvironment::systemEnvironment();
        if (growing) env.insert("RMG_PRACTICE_GROWING","1");
        else env.remove("RMG_PRACTICE_GROWING");
        worker.setProcessEnvironment(env);
        worker.setWorkingDirectory(QCoreApplication::applicationDirPath());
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

    QImage image(int record,int begin,int end,bool playing)
    {
        target = record;
        start = begin;
        limit = end;
        if (available && (record<from || record>to || (playing && record+refill>to && to<end)))
        {
            if (playing)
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
    static constexpr int history = 6, ahead = 14, refill = 8;
    QCache<int,QImage> images{28};
    QSharedMemory pixels;
    int target = 0, start = 0, limit = 0, from = -1, to = -1;
    bool available = false;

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
        const bool extend = target>=from && target<=to;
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
            if (!PracticeVideo::read(*socket,record,slot) || record<1 || slot<0 || slot>=PracticeVideo::buffers)
            {
                socket->abort();
                return unavailable();
            }
            if (record>=from && record<=to)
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
            if (target==record && ready) ready(record);
        }
    }
};
