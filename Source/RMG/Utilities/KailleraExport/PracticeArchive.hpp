#pragma once
#include <RMG-Core/Practice/Session.hpp>
#include <QFile>
#include <QImage>
#include <QHash>
#include <filesystem>

namespace KailleraExport
{
class EmulatorProxy;
class PracticeArchive;
struct KrecData;
bool ExportPractice(EmulatorProxy&, const KrecData&, const std::filesystem::path& source,
                    const std::filesystem::path& rom, const std::filesystem::path& destination,
                    std::string* error, const QString& pipe, const PracticeArchive* preview);

// A saved situation can outlive both its source recording and the local seek
// cache. Listing the library only reads the small header and preview.
struct Situation
{
    QString name;
    QImage picture;
    QByteArray romHash;
    practice::Drill drill;
    bool save(const QString& path, const QByteArray& inputs) const;
    bool read(const QString& path, QByteArray* inputs = nullptr);
};

class PracticeArchive
{
public:
    bool open(const QString& path, QString& error);
    // Only for the private staging directory shared by a conversion and its viewer.
    bool openGrowing(const QString& directory, QString& error, bool headerOnly = false);
    bool appendThrough(int published);
    bool growing() const { return !workingCache.isEmpty(); }
    QString workingDirectory() const;
    QImage image(int index);
    QImage stock(int game, int port) const { return icons.value(game*4+port); }
    QString path() const { return file.fileName(); }
    bool compact() const { return sparse; }
    void resumePoint(practice::Drill& drill) const;
    static void resumePoint(practice::Drill& drill, const QByteArray& inputs,
                            const QByteArray& rom, const QString& workingCache = {});
    practice::Timeline frames;
    QByteArray inputs;
    QString digest() const { return QString::fromLatin1(romHash.toHex()); }
    int localPort() const;
    QString name(int port) const;
private:
    bool openHeader(const QString& path, QString& error);
    bool readIcons(QDataStream& stream, int count);
    QFile batches;
    QString workingCache;
    bool sparse = false;
    QHash<int,QImage> icons;
    QFile file;
    QByteArray romHash;
    std::vector<qint64> offsets;
};
}
