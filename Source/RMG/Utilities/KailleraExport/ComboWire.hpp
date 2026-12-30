#pragma once

#include "ComboDifficulty.hpp"
#include <QJsonObject>

namespace KailleraExport::Combo
{
using namespace practice::combo;

QJsonObject request(int record, int player, int opponent, const Options& settings);
bool settings(const QJsonObject&, Options&);
QJsonObject encode(const Line&, const Execution&);
bool decode(const QJsonObject&, Line&, Execution&);
QByteArray debugRecording(const QByteArray& source, const QJsonObject& report, const Line* selection);
}
