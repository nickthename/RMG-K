#pragma once

#include <QLocalSocket>
#include <QSharedMemory>
#include <QtEndian>

// Live video is local to the two processes. Stored RMGR thumbnails have
// their own resolution and never use this transport.
namespace PracticeVideo
{
constexpr int width = 1280;
constexpr int height = 960;
constexpr int bytesPerLine = width * 3; // GL_RGB, 4-byte aligned
constexpr int frameBytes = bytesPerLine * height;
constexpr int buffers = 3;
constexpr int sharedBytes = frameBytes * buffers;

// An extension keeps this many records on either side of the playhead.
// The renderer may fast-forward past older, superseded requests.
constexpr int history = 6;
constexpr int ahead = 14;

// Viewer -> renderer: [first, last] or [0, released buffer]. A change of
// input track is [-1, revision], [handoff, count], [player, opponent], then
// count pairs of controller words. Count zero restores the recording.
// Renderer -> viewer: [record, completed buffer]. The renderer owns a
// buffer until publication, then the viewer owns it until release.
// [-1, revision] separates frames rendered on different tracks.
constexpr int messageBytes = 8;
inline bool send(QLocalSocket& socket, int a, int b)
{
    char bytes[messageBytes];
    qToLittleEndian<qint32>(a,bytes);
    qToLittleEndian<qint32>(b,bytes+4);
    return socket.write(bytes,messageBytes)==messageBytes;
}

inline bool read(QLocalSocket& socket, int& a, int& b)
{
    char bytes[messageBytes];
    if (socket.read(bytes,messageBytes)!=messageBytes) return false;
    a = qFromLittleEndian<qint32>(bytes);
    b = qFromLittleEndian<qint32>(bytes+4);
    return true;
}
}
