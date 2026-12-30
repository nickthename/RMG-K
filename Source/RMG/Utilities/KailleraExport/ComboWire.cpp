#include "ComboWire.hpp"
#include "KrecParser.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>

namespace KailleraExport::Combo
{
QJsonObject request(int record, int player, int opponent, const Options& opt)
{
    return {{"record",record}, {"player",player}, {"opponent",opponent},
            {"first",int(opt.first)}, {"second",int(opt.second)}, {"finish",int(opt.finish)},
            {"limit",opt.limit}, {"reaction",opt.reaction}, {"direction",opt.direction},
            {"strength",opt.strength}, {"after",opt.after}, {"taps",opt.taps}};
}

bool settings(const QJsonObject& j, Options& opt)
{
    auto read = [&](const char* name, int value) { return j[name].toInt(value); };
    int first = read("first",Continue), second = read("second",Any), finish = read("finish",Any);
    if (first < Any || first > Continue || second < Any || second > Grab || finish < Any || finish > Grab)
        return false;
    opt.first = Move(first);
    opt.second = Move(second);
    opt.finish = Move(finish);
    opt.limit = read("limit",3);
    opt.reaction = read("reaction",18);
    opt.direction = read("direction",-1);
    opt.strength = read("strength",80);
    opt.after = read("after",0);
    opt.taps = read("taps",1);
    return (opt.limit == 0 || opt.limit == 1 || opt.limit == 3) &&
           opt.reaction >= 0 && opt.reaction <= 60 &&
           opt.direction >= -1 && opt.direction <= int(practice::Direction::Down) &&
           opt.strength >= 53 && opt.strength <= 80 && opt.after >= 0 && opt.after <= 9 &&
           opt.taps >= 0 && opt.taps <= 12;
}

// A result always carries ordinary two-port controller words. The viewer
// does not need to predict collisions or reconstruct the defender's inputs.
QJsonObject encode(const Line& line, const Execution& execution)
{
    QByteArray pads(int(line.inputs.size())*8,Qt::Uninitialized);
    int offset = 0;
    for (const auto& input : line.inputs)
    {
        qToLittleEndian<quint32>(input.player,pads.data()+offset);
        qToLittleEndian<quint32>(input.opponent,pads.data()+offset+4);
        offset += 8;
    }
    QJsonArray hits;
    for (const auto& h : line.hits)
        hits.append(QJsonArray{int(h.move),h.frame,h.damage,h.newMove});
    QJsonArray cues;
    for (int i = 0; i < Execution::Count; ++i)
    {
        const auto& fact = execution.evidence[i];
        if (fact.count) cues.append(QJsonArray{i,fact.frame,fact.count});
    }
    QJsonArray chases;
    for (const auto& event : line.chases)
        chases.append(QJsonArray{int(event.choice),event.frame,event.conditional});
    // Preserve the original first-landing fields for single-chase clients.
    const auto first = line.chases.empty() ? Chase{practice::Tech::Recorded,-1} : line.chases.front();
    return {{"inputs",QString::fromLatin1(pads.toBase64())}, {"hits",hits},
            {"difficulty",int(execution.level())},{"cues",cues},
            {"chases",chases},{"tech",int(first.choice)},{"techFrame",first.frame},
            {"conditional",first.conditional}, {"ko",line.ko},
            {"distance",line.distance},{"recovery",int(line.recovery)},{"attempts",line.attempts},
            {"attackerAtRisk",line.attackerAtRisk},
            {"koFrame",line.koFrame}, {"returned",line.returned}, {"won",line.won}};
}

bool decode(const QJsonObject& json, Line& line, Execution& execution)
{
    const auto pads = QByteArray::fromBase64(json["inputs"].toString().toLatin1(),
                                             QByteArray::AbortOnBase64DecodingErrors);
    const auto hits = json["hits"].toArray();
    if (pads.isEmpty() || pads.size()%8 || pads.size() > maxLength*8 ||
        hits.isEmpty() || hits.size() > maxLength) return false;
    const auto tech = json["tech"].toInt(-1);
    if (tech < 0 || tech > int(practice::Tech::Miss) || tech == int(practice::Tech::Random)) return false;
    line = {};
    line.ko = json["ko"].toBool();
    line.koFrame = json["koFrame"].toInt();
    line.returned = json["returned"].toBool();
    line.won = json["won"].toBool();
    line.distance = json["distance"].toInt();
    const int recovery = json["recovery"].toInt();
    line.attempts = json["attempts"].toInt();
    line.attackerAtRisk = json["attackerAtRisk"].toBool();
    if (line.attackerAtRisk && (line.distance <= 0 || recovery)) return false;
    if (line.distance < -65535 || line.distance > 65535 || recovery < 0 || recovery > int(Recovery::Failed) ||
        line.attempts < 0 || line.attempts > 16 || (line.ko && line.distance) ||
        (line.distance <= 0 && line.attempts) || (recovery && !line.attempts)) return false;
    line.recovery = Recovery(recovery);
    for (int i = 0; i < pads.size(); i += 8)
        line.inputs.push_back({qFromLittleEndian<quint32>(pads.constData()+i),
                               qFromLittleEndian<quint32>(pads.constData()+i+4)});
    for (auto value : hits)
    {
        const auto h = value.toArray();
        if (h.size() != 4 || h[0].toInt() < Jab || h[0].toInt() > Other ||
            h[1].toInt(-1) < 0 || h[1].toInt() > pads.size()/8 ||
            (!line.hits.empty() && h[1].toInt() <= line.hits.back().frame) ||
            h[2].toInt(-1) < 0 || h[2].toInt() > 999) return false;
        line.hits.push_back({Move(h[0].toInt()),h[1].toInt(),h[2].toInt(),h[3].toBool()});
    }
    auto chases = json["chases"].toArray();
    const int frame = json["techFrame"].toInt(-1);
    if (!json.contains("chases") && tech) chases.append(QJsonArray{tech,frame,json["conditional"]});
    if (chases.size() >= hits.size()) return false;
    auto hit = line.hits.cbegin();
    for (const auto& value : chases)
    {
        const auto c = value.toArray();
        if (c.size() != 3) return false;
        const int choice = c[0].toInt(-1), at = c[1].toInt(-1);
        if (choice < int(practice::Tech::Left) || choice > int(practice::Tech::Miss) ||
            !c[2].isBool() || hit == line.hits.cend() || hit->frame >= at) return false;
        while (hit != line.hits.cend() && hit->frame < at) ++hit;
        if (hit == line.hits.cend() || hit->frame == at) return false;
        line.chases.push_back({practice::Tech(choice),at,c[2].toBool()});
    }
    if (int(line.response(0)) != tech || frame != (line.chases.empty() ? -1 : line.chases.front().frame))
        return false;
    if (!json["cues"].isArray()) return false;
    execution = {};
    for (const auto& item : json["cues"].toArray())
    {
        const auto cue = item.toArray();
        if (cue.size() != 3) return false;
        const int issue = cue[0].toInt(-1), frame = cue[1].toInt(), count = cue[2].toInt();
        if (issue < 0 || issue >= Execution::Count || frame < 1 || frame > pads.size()/8 ||
            count < 1 || count > maxLength || execution.evidence[issue].count) return false;
        execution.evidence[issue] = {frame,count};
    }
    return json["difficulty"].toInt(-1) == int(execution.level()) && line.hits.front().newMove && (line.ko ?
        line.koFrame >= line.hits.back().frame && line.koFrame <= int(line.inputs.size()) :
        !line.returned && !line.won && line.koFrame == 0);
}

QByteArray debugRecording(const QByteArray& source, const QJsonObject& report, const Line* selection)
{
    KrecData data;
    if (!ParseKrecBytes(source.toStdString(),data,nullptr)) return {};
    const auto request = report["request"].toObject();
    const int player = request["player"].toInt(-1), opponent = request["opponent"].toInt(-1);
    const int record = request["record"].toInt(-1), ports = data.header.numPlayers;
    if (ports < 2 || ports > 4 || player < 0 || opponent < 0 || player >= ports || opponent >= ports ||
        player == opponent || record < 1 || record >= data.totalInputFrames ||
        data.inputData.size() != size_t(data.totalInputFrames)*ports*4 ||
        (selection && selection->inputs.size() > maxLength)) return {};

    // An ordinary replay player will play the selected combo, including
    // its tech choices. The finder can still restore the original position
    // because the first replacement input occurs after that frame.
    const int length = selection ? int(selection->inputs.size()) : 0;
    // A rerun still needs the other ports through the last possible
    // recovery test. The two selected controllers can go neutral when
    // their movie ends. Never extend a two-player file just for search.
    int through = record+length+10;
    if (ports > 2)
        through = std::max(through,std::min(data.totalInputFrames,record+maxLength+recoveryLength));
    data.totalInputFrames = through;
    data.inputData.resize(size_t(through)*ports*4);
    if (selection)
    {
        for (int i = 0; i < through-record; ++i)
        {
            auto* dest = data.inputData.data() + size_t(record+i)*ports*4;
            const auto pads = i < length ? selection->inputs[i] : Pads{};
            qToLittleEndian<quint32>(pads.player,dest+4*player);
            qToLittleEndian<quint32>(pads.opponent,dest+4*opponent);
        }
    }
    const auto json = QJsonDocument(QJsonObject{{"comboDebug",report}}).toJson(QJsonDocument::Compact);
    return QByteArray::fromStdString(KrecExcerpt(data,data.totalInputFrames,player,json.toStdString()));
}
}
