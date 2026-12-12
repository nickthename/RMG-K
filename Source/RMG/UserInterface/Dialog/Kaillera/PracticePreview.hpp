#pragma once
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

    PracticePreview(const QString& file,const QString& rom)
    {
        debounce.setSingleShot(true);
        connect(&debounce,&QTimer::timeout,this,[this]{ request(); });
        server.setSocketOptions(QLocalServer::UserAccessOption);
        const auto name = "rmg-practice-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!server.listen(name))
        {
            QTimer::singleShot(0,this,[this]{ if (failed) failed(); });
            return;
        }
        connect(&server,&QLocalServer::newConnection,this,[this] {
            socket = server.nextPendingConnection();
            server.close();
            connect(socket,&QLocalSocket::readyRead,this,[this]{ receive(); });
            request();
        });
        connect(&worker,&QProcess::errorOccurred,this,[this](auto){ unavailable(); });
        connect(&worker,&QProcess::finished,this,[this]{ unavailable(); });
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
        if (available && (record<from || record>to || (playing && record+48>to && to<end)))
        {
            if (playing)
            {
                debounce.stop();
                request();
            }
            else debounce.start(36);
        }
        else debounce.stop();
        auto* jpg = images.object(record);
        return jpg ? QImage::fromData(*jpg,"JPEG") : QImage{};
    }
    bool waiting(int record) const
    {
        return available && !images.contains(record);
    }

private:
    QLocalServer server;
    QLocalSocket* socket = nullptr;
    QProcess worker;
    QTimer debounce;
    QCache<int,QByteArray> images{24<<20};
    QByteArray pending;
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
        const bool extend = target>=from && target<=to && to<limit;
        const int first = extend ? to+1 : std::max(start,target-18);
        from = extend ? std::max(from,target-120) : first;
        to = std::min(limit,target+120);
        char bytes[8];
        qToLittleEndian<qint32>(first,bytes);
        qToLittleEndian<qint32>(to,bytes+4);
        socket->write(bytes,8);
    }

    void receive()
    {
        pending.append(socket->readAll());
        while (pending.size()>=8)
        {
            const int record = qFromLittleEndian<qint32>(pending.constData());
            const int len = qFromLittleEndian<qint32>(pending.constData()+4);
            if (len<1 || len>512*1024)
            {
                socket->abort();
                return unavailable();
            }
            if (pending.size()<8+len) break;
            images.insert(record,new QByteArray(pending.mid(8,len)),len);
            pending.remove(0,8+len);
            if (target==record && ready) ready(record);
        }
    }
};
