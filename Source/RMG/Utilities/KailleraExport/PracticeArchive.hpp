#pragma once
#include <RMG-Core/Practice/Session.hpp>
#include <QFile>
#include <QImage>
#include <filesystem>

namespace KailleraExport
{
class EmulatorProxy;
struct KrecData;
bool ExportPractice(EmulatorProxy&, const KrecData&, const std::filesystem::path& source,
                    const std::filesystem::path& rom, const std::filesystem::path& destination,
                    std::string* error);

class PracticeArchive
{
public:
    bool open(const QString& path, QString& error);
    QImage image(int index);
    void resumePoint(practice::Drill& drill) const;
    practice::Timeline frames;
    QByteArray inputs;
    QString digest() const { return QString::fromLatin1(romHash.toHex()); }
    int localPort() const;
    QString name(int port) const;
private:
    QFile file;
    QByteArray romHash;
    std::vector<qint64> offsets;
};
}
