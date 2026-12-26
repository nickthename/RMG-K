#pragma once

#include <QString>
#include <filesystem>

namespace KailleraExport
{
class EmulatorProxy;
class PracticeArchive;
struct KrecData;
bool FindCombos(EmulatorProxy&, const KrecData&, const PracticeArchive&,
                const std::filesystem::path& rom, const QString& settings, std::string* error);
}
