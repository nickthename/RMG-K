#pragma once

#include <RMG-Core/Practice/Combo.hpp>
#include <QJsonObject>

namespace KailleraExport::Combo
{
using namespace practice::combo;

QJsonObject request(int record, int player, int opponent, const Options& settings);
bool settings(const QJsonObject&, Options&);
QJsonObject encode(const Line&);
bool decode(const QJsonObject&, Line&);
}
