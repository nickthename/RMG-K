#include "PracticeDialog.hpp"
#include "PracticePreview.hpp"
#include "PracticeWorker.hpp"
#include "ComboFinder.hpp"
#include "Utilities/KailleraExport/ComboWire.hpp"
#include "UserInterface/Dialog/Lobby/LobbyWidgets.hpp"
#include "UserInterface/Dialog/Lobby/LobbyTheme.hpp"
#include <QStyledItemDelegate>
#include "UserInterface/MainWindow.hpp"
#include <RMG-Core/Directories.hpp>
#include "n02_client.h"

#include <QSlider>
#include <QVariantAnimation>
#include <QDateTime>
#include <QInputDialog>
#include <QGridLayout>
#include <QSignalBlocker>
#include <QLineEdit>
#include <QMessageBox>
#include <QSpinBox>
#include <QUuid>
#include <RMG-Core/Emulation.hpp>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QJsonArray>
#include <QSaveFile>
#include <QStandardPaths>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QScrollBar>
#include <QRegularExpression>
#include <QTimer>
#include <QTemporaryDir>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cmath>
#include <set>

using KailleraExport::PracticeArchive;
using KailleraExport::Situation;

namespace Theme = UserInterface::Dialog::LobbyTheme;
using UserInterface::Dialog::LobbyButton;
using UserInterface::Dialog::IconButton;

namespace
{
QPixmap portrait(const QImage& tile,int scale = 2)
{
    if (tile.isNull()) return {};
    return QPixmap::fromImage(tile.scaled(tile.size()*scale,Qt::KeepAspectRatio,Qt::FastTransformation));
}

QPixmap matchup(const QImage& a,const QImage& b)
{
    if (a.isNull() || b.isNull()) return {};
    QPixmap icons(43,20);
    icons.fill(Qt::transparent);
    QPainter p(&icons);
    p.drawPixmap(0,0,portrait(a));
    p.drawPixmap(27,0,portrait(b));
    p.setPen(Theme::tokens().muted);
    p.drawText(QRect(16,0,11,20),Qt::AlignCenter,QStringLiteral("·"));
    return icons;
}

enum MomentRole { FrameIndex = Qt::UserRole, Header, Time, Percent, OtherPercent, FirstStock, SecondStock, FirstName, SecondName };

class MomentsDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex& index) const override
    {
        return QSize(260,index.data(Header).toBool() ? 46 : 34);
    }
    void paint(QPainter* p,const QStyleOptionViewItem& opt,const QModelIndex& index) const override
    {
        const auto& t = Theme::tokens();
        const bool selected = opt.state & QStyle::State_Selected;
        const bool hovered = opt.state & QStyle::State_MouseOver;
        const auto r = opt.rect;
        p->save();
        p->setClipRect(r);
        if (index.data(Header).toBool())
        {
            p->fillRect(r,t.panel2);
            p->setPen(t.line);
            p->drawLine(r.topLeft(),r.topRight());
            p->drawLine(r.bottomLeft(),r.bottomRight());
            p->setFont(Theme::pixelFont(12,0.6));
            p->setPen(t.accentInk);
            p->drawText(r.adjusted(10,2,0,0),Qt::AlignVCenter,index.data().toString());
            int x = r.x()+77;
            const int middle = x+(r.width()-77)/2;
            for (int n=0;n<2;++n)
            {
                auto image = index.data(n ? SecondStock : FirstStock).value<QPixmap>();
                if (!image.isNull())
                {
                    p->drawPixmap(x,r.center().y()-image.height()/2,image);
                    x+=image.width()+5;
                }
                p->setFont(Theme::uiFont(12,QFont::Bold));
                p->setPen(t.ink);
                const int width = (n ? r.right()-5 : middle-11)-x;
                const auto name = index.data(n ? SecondName : FirstName).toString();
                p->drawText(QRect(x,r.y(),width,r.height()),Qt::AlignVCenter,
                            p->fontMetrics().elidedText(name,Qt::ElideRight,width));
                if (!n)
                {
                    p->setFont(Theme::uiFont(11,QFont::DemiBold));
                    p->setPen(t.ink2);
                    p->drawText(QRect(middle-12,r.y(),24,r.height()),Qt::AlignCenter,"vs");
                    x = middle+15;
                }
            }
        }
        else
        {
            p->fillRect(r,selected ? t.accentTint : hovered ? t.raise : t.panel);
            if (selected) p->fillRect(r.x(),r.y(),3,r.height(),t.accent);
            p->setPen(t.line);
            p->drawLine(r.bottomLeft(),r.bottomRight());
            p->setPen(selected ? t.accentInk : t.ink2);
            p->setFont(Theme::uiFont(12,QFont::DemiBold));
            p->drawText(r.adjusted(10,0,0,0),Qt::AlignVCenter,index.data(Time).toString());
            p->drawText(r.adjusted(0,0,-54,0),Qt::AlignVCenter|Qt::AlignRight,index.data(Percent).toString());
            p->drawText(r.adjusted(0,0,-10,0),Qt::AlignVCenter|Qt::AlignRight,index.data(OtherPercent).toString());
            p->setPen(t.ink);
            p->setFont(Theme::uiFont(12,selected ? QFont::Bold : QFont::Medium));
            const auto space = r.adjusted(56,0,-94,0);
            p->drawText(space,Qt::AlignVCenter,p->fontMetrics().elidedText(index.data().toString(),Qt::ElideRight,space.width()));
        }
        p->restore();
    }
};

enum SituationRole { Path = Qt::UserRole, Matchup, Location };

class SituationDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        return {460,94};
    }
    void paint(QPainter* p,const QStyleOptionViewItem& opt,const QModelIndex& idx) const override
    {
        const auto& t = Theme::tokens();
        const auto r = opt.rect;
        const bool selected = opt.state & QStyle::State_Selected;
        p->save();
        p->setClipRect(r);
        p->fillRect(r,selected ? t.accentTint : opt.state & QStyle::State_MouseOver ? t.raise : t.panel);
        if (selected) p->fillRect(r.x(),r.y(),4,r.height(),t.accent);
        p->fillRect(r.x(),r.bottom(),r.width(),1,t.line);
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->drawPixmap(r.x()+16,r.y()+11,96,72,idx.data(Qt::DecorationRole).value<QPixmap>());
        auto line = [&](const QRect& rect, const QString& text,int size,QFont::Weight weight,QColor color,int align) {
            p->setPen(color);
            p->setFont(Theme::uiFont(size,weight));
            p->drawText(rect,Qt::AlignVCenter|align,p->fontMetrics().elidedText(text,Qt::ElideRight,rect.width()));
        };
        line(r.adjusted(132,14,-215,-46),idx.data().toString(),16,QFont::Bold,selected ? t.accentInk : t.ink,Qt::AlignLeft);
        line(r.adjusted(132,46,-215,-14),idx.data(Matchup).toString(),14,QFont::DemiBold,t.ink2,Qt::AlignLeft);
        line(r.adjusted(r.width()-210,0,-18,0),idx.data(Location).toString(),13,QFont::Medium,t.ink2,Qt::AlignRight);
        p->restore();
    }
};

QString legendText()
{
    const auto& t = Theme::tokens();
    return QString("<font color='%1'>●</font> &nbsp;Your stock lost &nbsp;&nbsp; "
                   "<font color='%2'>●</font> &nbsp;Opponent stock lost &nbsp;&nbsp; "
                   "<font color='%3'>●</font> &nbsp;Matches").arg(t.port2.name(),t.port1.name(),t.ok.name());
}

QString practiceStyle()
{
    const auto& t = Theme::tokens();
    auto css = QStringLiteral(R"(
        QDialog#lab { background:@bg; }
        #lab QLabel { background:transparent; color:@ink; padding:0; }
        #lab QLabel[accent="true"] { color:@accent; }
        #lab QWidget#panel { background:@panel; border:1px solid @line; border-radius:10px; }
        #lab QListWidget { border:0; background:@panel; outline:0; }
        #lab QComboBox { color:@ink; }
        #lab QComboBox:hover { color:@ink; background-color:@raise; }
        #lab QComboBox QAbstractItemView { background:@panel; color:@ink; selection-background-color:@tint; selection-color:@ink; }
        #lab QComboBox QAbstractItemView::item:hover, #lab QComboBox QAbstractItemView::item:selected {
            background:@tint; color:@ink; }
        QToolTip { background-color:@raise; border:1px solid @line; padding:5px; color:@ink; }
        #lab QProgressBar { background:@well; border:0; border-radius:4px; }
        #lab QProgressBar::chunk { background:@fill; border-radius:4px; }
    )");
    for (const auto& token : std::initializer_list<std::pair<QString,QColor>>{
        {"@bg",t.bg},{"@ink",t.ink},{"@accent",t.accentInk},{"@panel",t.panel},{"@line",t.line},
        {"@raise",t.raise},{"@tint",t.accentTint},{"@fill",t.accent},{"@well",t.well}})
        css.replace(token.first,Theme::css(token.second));
    return css;
}

struct Move { const char* name; int first, last; };
constexpr Move moves[] = {
    {"Any move", -1, -1}, {"Jab", 0xbe, 0xbf}, {"Dash attack", 0xc0, 0xc0},
    {"Forward tilt", 0xc1, 0xc5}, {"Up tilt", 0xc7, 0xc7}, {"Down tilt", 0xc9, 0xc9},
    {"Forward smash", 0xca, 0xce}, {"Up smash", 0xcf, 0xcf}, {"Down smash", 0xd0, 0xd0},
    {"Neutral air", 0xd1, 0xd1}, {"Forward air", 0xd2, 0xd2}, {"Back air", 0xd3, 0xd3},
    {"Up air", 0xd4, 0xd4}, {"Down air", 0xd5, 0xd5}, {"Forward throw", 0xa9, 0xa9},
    {"Back throw", 0xaa, 0xaa}, {"Ledge attack", 0x5c, 0x5f}, {"Get-up attack", 0x4f, 0x50},
};

QString actionName(int id)
{
    for (auto& m : moves) if (id >= m.first && id <= m.last) return QString::fromLatin1(m.name);
    return QStringLiteral("0x%1").arg(id, 3, 16, QLatin1Char('0'));
}

LobbyButton* button(const QString& text,const QString& icon = {},bool primary = false)
{
    auto* b = new LobbyButton(text,primary ? LobbyButton::Kind::Primary : LobbyButton::Kind::Secondary);
    b->setAppChrome(true);
    b->setButtonSize(LobbyButton::Size::Medium);
    if (!icon.isEmpty()) b->setIconName(icon);
    b->setAutoDefault(false);
    return b;
}

QHBoxLayout* row(std::initializer_list<QWidget*> items)
{
    auto* layout = new QHBoxLayout;
    for (auto* w : items) layout->addWidget(w);
    return layout;
}
QString fighter(int id)
{
    static const char* names[] = {
        "Mario", "Fox", "Donkey Kong", "Samus", "Luigi",
        "Link", "Yoshi", "Captain Falcon", "Kirby", "Pikachu",
        "Jigglypuff", "Ness", "Master Hand", "Metal Mario", "Polygon Mario",
        "Polygon Fox", "Polygon Donkey Kong", "Polygon Samus", "Polygon Luigi", "Polygon Link",
        "Polygon Yoshi", "Polygon Captain Falcon", "Polygon Kirby", "Polygon Pikachu", "Polygon Jigglypuff",
        "Polygon Ness", "Giant DK", "Random", "(unused)", "Falco",
        "Ganondorf", "Young Link", "Dr. Mario", "Wario", "Dark Samus",
        "Link (EU)", "Samus (JP)", "Ness (JP)", "Lucas", "Link (JP)",
        "Falcon (JP)", "Fox (JP)", "Mario (JP)", "Luigi (JP)", "DK (JP)",
        "Pikachu (EU)", "Jigglypuff (JP)", "Jigglypuff (EU)", "Kirby (JP)", "Yoshi (JP)",
        "Pikachu (JP)", "Samus (EU)", "Bowser", "Giga Bowser", "Piano",
        "Wolf", "Conker", "Mewtwo", "Marth", "Sonic",
        "Sandbag", "Super Sonic", "Sheik", "Marina", "King Dedede",
        "Goemon", "Peppy", "Slippy", "Banjo", "Metal Luigi",
        "Ebisumaru", "Dragon King", "Crash", "Peach", "Roy",
        "Dr. Luigi", "Lanky Kong", "Polygon Wario", "Polygon Lucas", "Polygon Bowser",
        "Polygon Wolf", "Polygon Dr. Mario", "Polygon Sonic", "Polygon Sheik", "Polygon Marina",
        "Polygon Falco", "Polygon Ganondorf", "Polygon Dark Samus", "Polygon Marth", "Polygon Mewtwo",
        "Polygon Dedede", "Polygon Young Link", "Polygon Goemon", "Polygon Conker", "Polygon Banjo",
        "Polygon Peach", "Polygon Crash",
    };
    if (id < 0) return "Empty";
    return id < int(std::size(names)) ? QString::fromUtf8(names[id]) : QString("Fighter %1").arg(id);
}

QString timecode(int at)
{
    return QString("%1:%2").arg(at/3600).arg(at/60%60,2,10,QChar('0'));
}

QString library()
{
    return QString::fromStdU32String((CoreGetUserDataDirectory() / "Practice").u32string());
}

QComboBox* choices(QStringList items = {})
{
    auto* c = new QComboBox;
    c->addItems(items);
    c->setIconSize(QSize(18,22));
    c->setView(new QListView(c));
    c->setCursor(Qt::PointingHandCursor);
    c->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    c->setMinimumWidth(74);
    return c;
}

enum Filter { Highlights, Combos, Against, Taken, Lost, Hits, HitBy, Moves, Shield, Grabs, Chases, MissedChases, Ledge };

QString techName(const practice::Opportunity& chase)
{
    using practice::Response;
    if (chase.response == Response::Miss) return "Missed tech";
    if (chase.response == Response::InPlace) return "Tech in place";
    QString name = chase.response == Response::Left ? "Tech left" : "Tech right";
    if (chase.relative == Response::Away) name += " · Away";
    if (chase.relative == Response::Toward) name += " · Toward";
    return name;
}
}

// One stop per controller port. Only commit a drag on release, since changing
// perspective rebuilds the list of moments for the entire recording.
class PracticePlayerSlider final : public QSlider
{
    struct Seat { QString name, description; QPixmap stock; };
    std::array<Seat,4> seats;
    int match = -1, hover = -1;
    qreal thumb = 0;
    QVariantAnimation slide;

    qreal span() const { return std::max(1.,(width()-8.)/maximum()); }
    qreal position(qreal x) const
    {
        return std::clamp((x-4)/span()-0.5,0.,maximum()-1.);
    }
    void snap()
    {
        slide.stop();
        slide.setStartValue(thumb);
        slide.setEndValue(qreal(value()-1));
        slide.start();
    }

public:
    PracticePlayerSlider() : QSlider(Qt::Horizontal)
    {
        setRange(1,2);
        setStyleSheet("QSlider:horizontal { min-height:42px; max-height:42px; }");
        setFocusPolicy(Qt::TabFocus);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setAccessibleName("Play as");
        setTracking(false);
        slide.setDuration(145);
        slide.setEasingCurve(QEasingCurve::OutCubic);
        connect(&slide,&QVariantAnimation::valueChanged,this,[this](const QVariant& v) {
            thumb = v.toReal();
            update();
        });
        connect(this,&QSlider::valueChanged,this,[this]{ snap(); });
    }

    void setRecording(const PracticeArchive& recording, int ports)
    {
        QSignalBlocker loading(this);
        slide.stop();
        setRange(1,ports);
        setValue(recording.localPort()+1);
        thumb = value()-1;
        match = -1;
        for (int i=0; i<ports; ++i) seats[i].name = recording.name(i);
    }

    void setMatch(const PracticeArchive& recording, const practice::Frame& frame)
    {
        if (match == frame.game) return;
        match = frame.game;
        QStringList descriptions;
        for (int i=0; i<maximum(); ++i)
        {
            auto& seat = seats[i];
            seat.stock = portrait(recording.stock(match,i));
            seat.description = QString("P%1  %2").arg(i+1).arg(seat.name).trimmed();
            if (frame.ports[i].present) seat.description += "  ·  " + fighter(frame.ports[i].character);
            descriptions << seat.description;
        }
        setAccessibleDescription(descriptions.join(", "));
        update();
    }

protected:
    bool event(QEvent* e) override
    {
        if (e->type() == QEvent::ToolTip)
        {
            auto* help = static_cast<QHelpEvent*>(e);
            QToolTip::showText(help->globalPos(),seats[qRound(position(help->pos().x()))].description,this);
            return true;
        }
        // A mouse click leaves the viewer's arrow shortcuts alone. Tab to
        // the slider to use the arrow keys for the player instead.
        if (e->type() == QEvent::ShortcutOverride && hasFocus())
        {
            auto* key = static_cast<QKeyEvent*>(e);
            if (!key->modifiers() && (key->key()==Qt::Key_Left || key->key()==Qt::Key_Right))
            {
                e->accept();
                return true;
            }
        }
        return QSlider::event(e);
    }

    void wheelEvent(QWheelEvent* e) override { e->ignore(); }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button()!=Qt::LeftButton) return;
        slide.stop();
        setSliderDown(true);
        setSliderPosition(1+qRound(position(e->position().x())));
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const qreal at = position(e->position().x());
        hover = qRound(at);
        if (isSliderDown())
        {
            thumb = at;
            setSliderPosition(1+hover);
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button()!=Qt::LeftButton || !isSliderDown()) return;
        setSliderPosition(1+qRound(position(e->position().x())));
        if (sliderPosition()==value()) snap();
        setSliderDown(false);
    }
    void leaveEvent(QEvent* e) override
    {
        hover = -1;
        update();
        QSlider::leaveEvent(e);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto& t = Theme::tokens();
        p.setPen(QPen(hasFocus() ? t.accent : t.line2,hasFocus() ? 2 : 1));
        p.setBrush(t.well);
        p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1),20,20);
        QPainterPath selected;
        selected.addRoundedRect(QRectF(4+thumb*span(),4,span(),height()-8),17,17);
        p.fillPath(selected,t.primaryFill);
        p.setFont(Theme::uiFont(13,QFont::DemiBold));
        const QFontMetrics fm(p.font());
        for (int i=0; i<maximum(); ++i)
        {
            const auto& seat = seats[i];
            const int icon = seat.stock.isNull() ? 0 : 32;
            QString name = seat.name;
            if (name.isEmpty() || maximum()>2 || seats[0].name==seats[1].name)
                name = QString("P%1").arg(i+1);
            name = fm.elidedText(name,Qt::ElideRight,int(span())-icon-20);
            const int x = qRound(4+(i+0.5)*span()-(icon+fm.horizontalAdvance(name))/2.);
            if (icon)
            {
                p.setPen(Qt::NoPen);
                p.setBrush(t.dark ? t.ink : t.panel);
                p.drawEllipse(QRect(x,8,26,26));
                p.drawPixmap(x+5,11,seat.stock);
            }
            const QRect label(x+icon,0,fm.horizontalAdvance(name)+2,height());
            p.setPen(i==hover ? t.ink : t.ink2);
            p.drawText(label,Qt::AlignVCenter,name);
            p.save();
            p.setClipPath(selected);
            p.setPen(t.onAccent);
            p.drawText(label,Qt::AlignVCenter,name);
            p.restore();
        }
    }
};

class ReplayScreen final : public QWidget
{
public:
    QImage frame;
    bool approximate = false;
    bool seeking = false;
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#070b11"));
        if (frame.isNull()) return;
        QRect target(QPoint(),frame.size().scaled(size(),Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target,frame);
        if (seeking || approximate)
        {
            const QRect badge(target.left()+8,target.top()+8,seeking ? 112 : 72,22);
            p.fillRect(badge,QColor(0,0,0,190));
            p.setPen(Qt::white);
            p.setFont(Theme::uiFont(11,QFont::DemiBold));
            p.drawText(badge,Qt::AlignCenter,seeking ? "Loading frame…" : "Preview");
        }
    }
};

// The upper strip always spans the set. The lower strip magnifies just the
// current game, keeping frame-level navigation usable on long recordings.
class PracticeTrack final : public QWidget
{
public:
    struct Game { int start, end, character; QString number, label; QPixmap icons; };
    struct Mark { int frame; bool opponent = false; int row = -1; };
    std::vector<Game> games;
    std::vector<Mark> stocks, results;
    int index = 0, current = 0;
    bool local = false;
    std::function<void(int)> jump;

    PracticeTrack()
    {
        setFixedHeight(91);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
    }

    int gameAt(int at) const
    {
        auto it = std::lower_bound(games.begin(),games.end(),at,
            [](const Game& g, int i){ return g.end < i; });
        return std::min(int(it-games.begin()),int(games.size())-1);
    }

    int position(int x, bool zoom) const
    {
        const auto& g = games[current];
        const int first = zoom ? g.start : 0;
        const int last = zoom ? g.end : games.back().end;
        return first + qRound(std::clamp(double(x-5)/std::max(1,width()-10),0.,1.)*(last-first));
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (games.empty()) return;
        local = e->pos().y() > 42;
        jump(position(e->pos().x(),local));
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (games.empty()) return;
        if (e->buttons() & Qt::LeftButton) return jump(position(e->pos().x(),local));
        const int i = position(e->pos().x(),e->pos().y()>42);
        const auto& g = games[gameAt(i)];
        QToolTip::showText(e->globalPosition().toPoint(),g.label+"    "+timecode(i-g.start),this);
    }
    void paintEvent(QPaintEvent*) override
    {
        if (games.empty()) return;
        QPainter p(this);
        const auto& t = Theme::tokens();
        const int span = width()-10;
        const bool dense = span < int(games.size())*36;
        const int diameter = dense ? 16 : 22;
        p.setFont(Theme::uiFont(dense ? 10 : 12,QFont::Bold));
        const auto& g = games[current];
        auto x = [&](int at) { return 5+qRound(double(span)*(at-g.start)/std::max(1,g.end-g.start)); };
        auto global = [&](int at) { return 5+qRound(double(span)*at/(games.back().end+1)); };
        const bool compact = span < int(games.size())*56;
        for (const auto& item : games)
        {
            int l = global(item.start), r = global(item.end+1);
            const auto hue = QColor::fromHsv((item.character*137+201)%360,140,t.dark ? 193 : 128);
            const auto color = Theme::mix(hue,t.panel,&item==&g ? 0.34 : 0.14);
            QRect tile(l,4,std::max(1,r-l-2),31);
            p.fillRect(tile,color);
            const int textWidth = p.fontMetrics().horizontalAdvance(item.number);
            const bool badge = tile.width()>=diameter && textWidth<=diameter-4;
            const int numberWidth = badge ? diameter : textWidth;
            const int room = tile.width() - numberWidth - 9;
            const int icons = compact || item.icons.isNull() || room<22 ? 0 : std::min(43,room);
            const int gap = icons ? (room<32 ? 3 : 5) : 0;
            const int start = tile.x() + (tile.width()-numberWidth-gap-icons)/2;
            const QRect numberRect(start,18-diameter/2,numberWidth,diameter);
            if (badge)
            {
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(Qt::NoPen);
                p.setBrush(&item==&g ? t.primaryFill : Theme::mix(hue,t.ink,0.78));
                p.drawEllipse(numberRect);
                p.setRenderHint(QPainter::Antialiasing,false);
                p.setPen(&item==&g ? t.onAccent : t.panel);
            }
            else p.setPen(t.ink);
            if (tile.width()>=textWidth)
                p.drawText(numberRect,Qt::AlignCenter,item.number);
            if (icons)
            {
                const int h = qRound(icons*20./43);
                p.drawPixmap(QRect(start+numberWidth+gap,18-h/2,icons,h),item.icons);
            }
            if (r-l>4 && item.start) p.fillRect(l-2,7,1,24,t.line2);
            if (&item==&g) p.fillRect(l,3,tile.width(),2,t.accent);
        }
        for (const auto& mark : results)
            p.fillRect(global(mark.frame)-1,32,3,4,t.ok);
        // Keep the set playhead clear of the game numbers and faces.
        const int playhead = global(index);
        p.setBrush(t.ink);
        p.setPen(Qt::NoPen);
        p.drawPolygon(QPolygon({{playhead-5,0},{playhead+5,0},{playhead,7}}));
        p.fillRect(playhead-1,29,2,10,t.ink);
        p.fillRect(5,60,span,5,t.line2);
        p.fillRect(5,60,x(index)-5,5,t.accent);
        for (const auto& m : stocks)
            if (m.frame>=g.start && m.frame<=g.end) p.fillRect(x(m.frame)-2,45,4,12,m.opponent ? t.port1 : t.port2);
        for (const auto& m : results)
            if (m.frame>=g.start && m.frame<=g.end) p.fillRect(x(m.frame)-1,68,3,9,t.ok);
        p.fillRect(x(index)-1,43,2,39,t.ink);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(t.ink);
        p.drawEllipse(QPoint(x(index),62),5,5);
    }
};

PracticeDialog::~PracticeDialog() = default;

PracticeDialog::PracticeDialog(UserInterface::MainWindow* parent, const QString& selected, Play start, std::function<void()> halt, bool saved)
    : QDialog(parent), host(parent), play(std::move(start)), stop(std::move(halt))
{
    setWindowTitle("Replay practice");
    setWindowFlags(Qt::Widget); // A page of the main window's central stack.
    setWindowIcon(host->windowIcon());
    setObjectName("lab");
    styled = Theme::styleKey(Theme::appIsDark());
    setStyleSheet(practiceStyle());
    setFont(Theme::uiFont(13));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20,16,20,16);
    layout->setSpacing(12);
    auto* title = new QLabel("REPLAY PRACTICE");
    title->setFont(Theme::pixelFont(16,0.5));
    title->setProperty("accent",true);
    fileName = new QLabel;
    fileName->setTextFormat(Qt::PlainText);
    fileName->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    openButton = button("Open recording…",":/icons/white/svg/folder-open-line.svg");
    cancelButton = button("Cancel");
    cancelButton->hide();
    auto* replays = button("Replays","arrow-left-s-line");
    libraryButton = button("Saved situations","panels-cards");
    connect(libraryButton,&QPushButton::clicked,this,[this] { showLibrary(!browsing); });
    connect(replays,&QPushButton::clicked,this,&QDialog::reject);
    auto* top = row({replays,title,fileName,cancelButton,openButton,libraryButton});
    top->setSpacing(12);
    top->setStretch(2,1);
    layout->addLayout(top);
    notice = new QLabel;
    notice->setWordWrap(true);
    notice->setTextFormat(Qt::PlainText);
    notice->hide();
    layout->addWidget(notice);
    progress = new QProgressBar;
    progress->setTextVisible(false);
    progress->setFixedHeight(8);
    progress->hide();
    layout->addWidget(progress);

    buildLibrary();
    layout->addWidget(collection,1);
    body = new QWidget;
    auto* columns = new QHBoxLayout(body);
    columns->setContentsMargins(0,0,0,0);
    columns->setSpacing(18);
    layout->addWidget(body,1);
    auto* left = new QVBoxLayout;
    left->setSpacing(9);
    columns->addLayout(left,1);
    game = choices();
    game->setIconSize(QSize(43,20));
    headline = new QLabel;
    headline->setMinimumWidth(190);
    headline->setFont(Theme::uiFont(14,QFont::Bold));
    headline->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    auto* detail = row({game,headline});
    detail->setStretch(0,1);
    left->addLayout(detail);
    screen = new ReplayScreen;
    screen->setMinimumSize(400,220);
    left->addWidget(screen,1);

    transport = button({},"play-fill",true);
    transport->setAccessibleName("Play");
    transport->setFixedWidth(54);
    auto* prev = button("1f","arrow-left-s-line");
    auto* next = button("1f","arrow-right-s-line");
    auto* rewind = button("«  2s");
    auto* forward = button("2s  »");
    rewind->setToolTip("Back 2 seconds  (Left)");
    forward->setToolTip("Forward 2 seconds  (Right)");
    prev->setToolTip("Previous frame  (Shift + Left)");
    next->setToolTip("Next frame  (Shift + Right)");
    transport->setToolTip("Play or pause  (Space)");
    stamp = new QLabel;
    stamp->setFont(Theme::uiFont(12,QFont::DemiBold));
    speed = choices({"0.25×","0.5×","1×","2×"});
    speed->setCurrentIndex(2);
    speed->setMinimumWidth(82);
    speed->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    auto* controls = row({stamp,rewind,prev,transport,next,forward});
    auto* speedSide = new QHBoxLayout;
    speedSide->addStretch();
    speedSide->addWidget(speed);
    controls->addLayout(speedSide,1);
    controls->setSpacing(6);
    controls->setStretch(0,1);
    left->addLayout(controls);
    timeline = new PracticeTrack;
    left->addWidget(timeline);
    comboTrack = new ComboTrack;
    comboTrack->hide();
    left->addWidget(comboTrack);
    legend = new QLabel(legendText());
    legend->setFont(Theme::uiFont(12,QFont::Medium));
    left->addWidget(legend);
    left->addSpacing(4);
    early = choices({"At cursor","6 frames early","15 frames early","30 frames early","60 frames early"});
    early->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    early->setFixedWidth(148);
    practiceButton = button("Take over","gamepad-line",true);
    practiceButton->setObjectName("primary");
    practiceButton->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    static_cast<LobbyButton*>(practiceButton)->setButtonSize(LobbyButton::Size::Large);
    timing = new QLabel("START CONTROL");
    timing->setFont(Theme::pixelFont(12,0.5));
    saveButton = button("Save situation",":/icons/white/svg/save-3-line.svg");
    connect(saveButton,&QPushButton::clicked,this,&PracticeDialog::saveSituation);
    comboInfo = new QLabel;
    comboInfo->setFont(Theme::uiFont(14,QFont::DemiBold));
    comboInfo->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    comboInfo->hide();
    debugButton = button("Debug export…",":/icons/white/svg/download-line.svg");
    debugButton->setToolTip("Save a playable KREC with this search and the selected combo. Includes the input "
                            "history and any starting save data. Omits chat, player names and the ROM.");
    debugButton->hide();
    connect(debugButton,&QPushButton::clicked,this,&PracticeDialog::exportCombo);
    auto* action = row({timing,early,saveButton,comboInfo,debugButton,practiceButton});
    action->setAlignment(debugButton,Qt::AlignLeft);
    action->setStretch(3,1);
    action->setStretch(4,1);
    action->setStretch(5,1);
    left->addLayout(action);
    panel = new QWidget;
    panel->setObjectName("panel");
    panel->setFixedWidth(377);
    auto* right = new QVBoxLayout(panel);
    right->setContentsMargins(15,14,15,12);
    right->setSpacing(10);
    columns->addWidget(panel);
    finder = new ComboFinder;
    finder->hide();
    columns->addWidget(finder);
    finder->back = [this]{ showFinder(false); };
    finder->edit = [this]{ clearRoute(); };
    finder->find = [this]{ runSearch(); };
    finder->clearSelection = [this]{ waitForRoute(); };
    finder->showRoute = [this](const auto& lesson,bool play){ showRoute(lesson,play); };
    comboTrack->jump = finder->jump = [this](int frame){ pause(); finder->markUsed(); seekRoute(frame); };
    auto heading = [](const QString& text) {
        auto* label = new QLabel(text);
        label->setFont(Theme::pixelFont(12,0.6));
        return label;
    };
    you = new PracticePlayerSlider;
    findButton = button("Find combo","search-line");
    static_cast<LobbyButton*>(findButton)->setButtonSize(LobbyButton::Size::Small);
    auto* picker = row({heading("PLAY AS"),findButton});
    picker->setStretch(0,1);
    right->addLayout(picker);
    connect(findButton,&QPushButton::clicked,this,[this]{ showFinder(true); });
    right->addWidget(you);
    count = heading("MOMENTS");
    count->setProperty("accent",true);
    filters = new IconButton("filter-3-line",26,panel);
    filters->setAccessibleName("Filter moments");
    filters->setToolTip("Filter fighters and damage");
    filters->setCheckable(true);
    clearFilters = new IconButton("arrow-go-back-line",26,panel);
    clearFilters->setAccessibleName("Reset filters");
    clearFilters->setToolTip("Reset filters");
    clearFilters->hide();
    filterCount = new QLabel;
    filterCount->setProperty("accent",true);
    filterCount->setFont(Theme::uiFont(12,QFont::Bold));
    auto* results = row({count,clearFilters,filterCount,filters});
    results->setSpacing(2);
    results->setStretch(0,1);
    right->addLayout(results);
    auto* extra = new QWidget;
    auto* grid = new QGridLayout(extra);
    grid->setContentsMargins(0,0,0,4);
    grid->setSpacing(6);
    yourCharacter = choices();
    theirCharacter = choices();
    for (int i=0;i<2;++i)
    {
        grid->addWidget(heading(i ? "OPPONENT" : "YOU"),0,i);
        grid->addWidget(i ? theirCharacter : yourCharacter,1,i);
        auto percent = [](const QString& title, int value) {
            auto* field = new QSpinBox;
            field->setRange(0,999);
            field->setValue(value);
            field->setSuffix("%");
            field->setAccessibleName(title);
            field->setToolTip(title);
            field->setKeyboardTracking(false);
            field->setButtonSymbols(QAbstractSpinBox::NoButtons);
            field->setAlignment(Qt::AlignCenter);
            return field;
        };
        auto who = i ? QString("Opponent") : QString("Your");
        minimum[i] = percent(who+" minimum damage",0);
        maximum[i] = percent(who+" maximum damage",999);
        auto* range = row({minimum[i],new QLabel("–"),maximum[i]});
        range->setStretch(0,1);
        range->setStretch(2,1);
        grid->addLayout(range,2,i);
        connect(minimum[i],&QSpinBox::valueChanged,this,[this,i](int n){
            if (n>maximum[i]->value()) maximum[i]->setValue(n);
            else if (archive) search();
        });
        connect(maximum[i],&QSpinBox::valueChanged,this,[this,i](int n){
            if (n<minimum[i]->value()) minimum[i]->setValue(n);
            else if (archive) search();
        });
    }
    connect(clearFilters,&IconButton::clicked,this,[this] { resetFilters(); search(); });
    extra->hide();
    connect(filters,&IconButton::toggled,extra,&QWidget::setVisible);
    right->addWidget(extra);
    kind = choices({"All highlights","My combos","Opponent combos","Stocks taken","Stocks lost",
                    "Hits landed","Hits received","My moves","Shield pressure","My grabs",
                    "My tech chases","Missed tech chases","My ledge grabs"});
    moveFilter = choices();
    for (const auto& m : moves) moveFilter->addItem(m.name);
    using practice::Response;
    techFilter = choices();
    techFilter->addItem("Any tech option",int(Response::Any));
    techFilter->addItem("Tech in place",int(Response::InPlace));
    techFilter->addItem("Roll away",int(Response::Away));
    techFilter->addItem("Roll toward me",int(Response::Toward));
    techFilter->addItem("Roll left",int(Response::Left));
    techFilter->addItem("Roll right",int(Response::Right));
    techFilter->addItem("Missed tech",int(Response::Miss));
    right->addWidget(kind);
    right->addWidget(moveFilter);
    right->addWidget(techFilter);
    moments = new QListWidget;
    moments->setItemDelegate(new MomentsDelegate(moments));
    moments->setMouseTracking(true);
    moments->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    moments->setCursor(Qt::PointingHandCursor);
    moments->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    right->addWidget(moments,1);
    body->hide();
    clock = new QTimer(this);
    clock->setTimerType(Qt::PreciseTimer);
    clock->setInterval(8);
    connect(clock,&QTimer::timeout,this,[this] {
        const bool clip = bool(comboTrack->lesson);
        const int record = archive->frames[cursor].record + (clip ? comboTrack->index : 0);
        if ((!clip && worker && archive->growing() && cursor == int(archive->frames.size())-1) ||
            (preview && preview->waiting(record)))
        {
            elapsed.restart();
            return;
        }
        fraction += elapsed.restart() * 0.015 * (1 << speed->currentIndex());
        const int step = int(fraction);
        fraction -= step;
        if (clip)
        {
            if (step) seekRoute(comboTrack->index+step);
            if (comboTrack->index == int(comboTrack->lesson->line.inputs.size())) pause();
        }
        else
        {
            if (step) seek(cursor+step);
            if (!worker && cursor == int(archive->frames.size())-1) pause();
        }
    });
    connect(openButton,&QPushButton::clicked,this,&PracticeDialog::choose);
    connect(cancelButton,&QPushButton::clicked,this,[this] { if (worker) worker->kill(); });
    connect(transport,&QPushButton::clicked,this,&PracticeDialog::toggle);
    timeline->jump = [this](int i) {
        if (solving) return;
        pause();
        seek(i);
        if (auto* selected = moments->currentItem(); selected && selected->data(FrameIndex).toInt()!=cursor)
            moments->clearSelection();
    };
    connect(prev,&QPushButton::clicked,this,[this]{ moveBy(-1); });
    connect(next,&QPushButton::clicked,this,[this]{ moveBy(1); });
    connect(rewind,&QPushButton::clicked,this,[this]{ moveBy(-120); });
    connect(forward,&QPushButton::clicked,this,[this]{ moveBy(120); });
    connect(game,&QComboBox::activated,this,[this](int i){ timeline->jump(timeline->games[i].start); });
    connect(practiceButton,&QPushButton::clicked,this,&PracticeDialog::takeOver);
    auto shortcut = [body=this->body](QKeySequence key,QPushButton* button) {
        auto* shortcut = new QShortcut(key,body);
        connect(shortcut,&QShortcut::activated,button,[button] {
            if (button->isVisible()) button->click();
        });
    };
    shortcut(QKeySequence(Qt::Key_Left),rewind);
    shortcut(QKeySequence(Qt::Key_Right),forward);
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_Left),prev);
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_Right),next);
    shortcut(QKeySequence(Qt::Key_Comma),prev);
    shortcut(QKeySequence(Qt::Key_Period),next);
    shortcut(QKeySequence(Qt::Key_Space),transport);
    connect(moments,&QListWidget::currentRowChanged,this,[this](int row) {
        if (row>=0 && !updating) timeline->jump(moments->item(row)->data(FrameIndex).toInt());
    });
    connect(moments,&QListWidget::itemClicked,this,[this](QListWidgetItem* item) {
        timeline->jump(item->data(FrameIndex).toInt());
    });
    connect(you,&QSlider::valueChanged,this,[this] {
        if (updating || !archive) return;
        resetFilters();
        indexGames();
    });
    for (auto* field : {kind,moveFilter,techFilter,yourCharacter,theirCharacter})
        connect(field,&QComboBox::activated,this,[this](int){ search(); });
    auto* back = new QShortcut(QKeySequence(Qt::Key_Escape),host);
    back->setAutoRepeat(false);
    connect(back,&QShortcut::activated,this,[this] {
        if (advancing)
        {
            advancing = false;
            setEnabled(true);
        }
        else if (training) finish();
        else if (!finder->isHidden()) showFinder(false);
        else if (browsing && archive) showLibrary(false);
        else reject();
    });
    connect(this,&QObject::destroyed,back,&QObject::deleteLater);
    connect(this,&QDialog::finished,back,[back] { back->setEnabled(false); });
    auto* timer = new QTimer(this);
    connect(timer,&QTimer::timeout,this,&PracticeDialog::poll);
    timer->start(90);
    QTimer::singleShot(0,this,[this,selected,saved] {
        if (saved) showLibrary(true);
        else if (selected.isEmpty()) choose();
        else openRecording(selected);
    });
}

void PracticeDialog::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event->type()!=QEvent::PaletteChange && event->type()!=QEvent::ApplicationPaletteChange) return;
    const int key = Theme::styleKey(Theme::appIsDark());
    if (styled==key) return;
    styled = key;
    setStyleSheet(practiceStyle());
    if (legend) legend->setText(legendText());
    if (filters && filterCount && !filterCount->text().isEmpty()) filters->setIconColorOverride(Theme::tokens().accentInk);
    if (archive && !timeline->games.empty()) seek(cursor);
}

void PracticeDialog::report(const QString& error)
{
    notice->setText(error);
    notice->setVisible(!error.isEmpty());
}

void PracticeDialog::busy(bool converting)
{
    openButton->setEnabled(!converting);
    cancelButton->setVisible(converting);
    progress->setVisible(converting);
    body->setVisible(!browsing && (converting || archive != nullptr));
    body->setEnabled(archive != nullptr);
    libraryButton->setVisible(!browsing || archive || converting);
    if (converting && !archive) count->setText("MOMENTS");
    if (converting)
    {
        progress->setRange(0,0);
        report("Preparing recording…");
    }
}

void PracticeDialog::choose()
{
    pause();
    QDir().mkpath(library());
    const auto path = QFileDialog::getOpenFileName(this,"Open recording",library(),
        "Practice recordings (*.rmgr *.krec)");
    if (!path.isEmpty())
    {
        if (browsing) showLibrary(false);
        openRecording(path);
    }
}

void PracticeDialog::openRecording(const QString& path)
{
    if (!finder->isHidden()) showFinder(false);
    report({});
    QFileInfo info(path);
    auto data = std::make_unique<PracticeArchive>();
    QString reason;
    if (info.suffix().compare("krec",Qt::CaseInsensitive))
    {
        if (!data->open(path,reason)) return report(reason);
        return load(std::move(data),path);
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size()<272 || file.size()>(64 << 20))
        return report("Cannot read this recording. Select a KREC up to 64 MiB.");
    const auto raw = file.readAll();
    const auto key = QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex().left(12);
    auto target = QDir(library()).filePath(info.completeBaseName()+"-"+key+".rmgr");
    // Keep an old full-video export intact. KREC entry points now prefer
    // the compact conversion, including when upgrading an existing install.
    QFile prior(target);
    if (prior.open(QIODevice::ReadOnly) && prior.read(8)==QByteArray("RMGR\x80" "LAB",8))
        target = QDir(library()).filePath(info.completeBaseName()+"-compact-"+key+".rmgr");
    if (QFile::exists(target))
    {
        if (!data->open(target,reason) || data->inputs!=raw)
            return report("Cannot reuse the existing conversion. Move it out of "+library()+" and try again.");
        return load(std::move(data),target);
    }
    const auto title = QString::fromUtf8(raw.mid(132,128).split('\0').first());
    const auto rom = host->ResolvePracticeRom(title);
    if (rom.isEmpty()) return report("Add "+title+" to the ROM browser, refresh it, then reopen the recording.");
    if (!QDir().mkpath(library())) return report("Cannot create "+library());
    convert(info.absoluteFilePath(),target,rom);
}

void PracticeDialog::convert(const QString& source, const QString& target, const QString& rom)
{
    auto staging = std::make_shared<QTemporaryDir>(library()+"/.convert-XXXXXX");
    if (!staging->isValid()) return report("Cannot write to "+library());
    pause();
    busy(true);
    if (archive) body->setEnabled(false);
    report("Preparing "+QFileInfo(source).fileName()+"…");
    worker = new QProcess(this);
    configurePracticeWorker(*worker, true);
    worker->setReadChannel(QProcess::StandardError);
    connect(worker,&QProcess::readyReadStandardError,this,[this,source,staging] {
        int latest = 0;
        while (worker->canReadLine())
        {
            const auto line = worker->readLine().trimmed();
            const auto parts = line.split(' ');
            if (parts.size()==2 && parts[0]=="LABREADY")
                latest = parts[1].toInt();
            else if (parts.size()==4 && parts[0]=="LAB")
            {
                const int at = parts[1].toInt(), total = std::max(1,parts[2].toInt());
                progress->setRange(0,total);
                progress->setValue(at);
                const int games = parts[3].toInt();
                const auto found = games == 0 ? QString("Finding first game") :
                                   games == 1 ? QString("1 game") : QString("%1 games").arg(games);
                report(QString("Converting   %1%     ·     %2").arg(100LL*at/total).arg(found));
            }
            else if (!line.isEmpty()) worker->setProperty("detail",QString::fromUtf8(line));
        }
        if (latest && !worker->property("previewFailed").toBool()) publishFrames(latest,source,staging);
    });
    connect(worker,&QProcess::errorOccurred,this,[this](QProcess::ProcessError e){
        if (e!=QProcess::FailedToStart) return;
        report(worker->errorString());
        worker->deleteLater();
        worker = nullptr;
        busy(false);
    });
    connect(worker,&QProcess::finished,this,[this,target,staging](int code,QProcess::ExitStatus status){
        const auto detail = worker->property("detail").toString();
        worker->deleteLater();
        worker = nullptr;
        busy(false);
        if (status!=QProcess::NormalExit) return report("Conversion stopped.");
        if (code) return report("Conversion failed. "+detail);
        if (!QFile::rename(staging->filePath("session.rmgr"),target) && !QFile::exists(target))
            return report("Could not finish saving the recording in "+library());
        if (partial != staging) return openRecording(target);
        auto complete = std::make_unique<PracticeArchive>();
        QString reason;
        if (!complete->open(target,reason)) return report(reason);
        const int from = int(archive->frames.size());
        if (complete->inputs != archive->inputs || complete->digest()!=archive->digest() ||
            int(complete->frames.size()) < from) return report("Recording changed during conversion.");
        // Keep the playhead, filters, selected moment and hot HD frame cache.
        archive = std::move(complete);
        report({});
        fileName->setToolTip(QDir::toNativeSeparators(target));
        if (!preview || !preview->connected()) startPreview();
        partial.reset();
        indexGames(from);
    });
    worker->start(QCoreApplication::applicationFilePath(),{"--export-practice","--export-krec",source,
        "--export-rom",rom,"--export-output",staging->filePath("session.rmgr")});
}

void PracticeDialog::publishFrames(int count, const QString& source, const std::shared_ptr<QTemporaryDir>& staging)
{
    if (partial != staging)
    {
        auto data = std::make_unique<PracticeArchive>();
        QString reason;
        if (!data->openGrowing(staging->path(),reason) || !data->appendThrough(count))
        {
            worker->setProperty("previewFailed",true);
            return;
        }
        load(std::move(data),source);
        partial = staging;
        return;
    }
    const int from = int(archive->frames.size());
    if (!archive->appendThrough(count))
    {
        worker->setProperty("previewFailed",true);
        return;
    }
    indexGames(from);
}

void PracticeDialog::startPreview(bool force)
{
    preview.reset();
    if (archive->compact() || force)
    {
        const auto rom = host->ResolvePracticeRom({},archive->digest());
        if (!rom.isEmpty())
        {
            const bool live = archive->growing();
            preview = std::make_unique<PracticePreview>(live ? archive->workingDirectory() : archive->path(),rom,live);
            preview->ready = [this](int record) {
                if (archive->frames[cursor].record+(comboTrack->lesson ? comboTrack->index : 0)==record)
                    updatePicture();
            };
            preview->failed = [this] {
                pause();
                report(comboTrack->lesson ? "Combo video unavailable. You can still watch in practice with D-right."
                                          : "Full playback unavailable. Showing one-second previews.");
                if (!timeline->games.empty()) updatePicture();
            };
            if (comboTrack->lesson)
                preview->track(archive->frames[cursor].record,player(),opponent(),comboTrack->lesson->line.inputs);
        }
        else report("Showing one-second previews. Add the matching ROM for full playback and takeover.");
    }
}

void PracticeDialog::load(std::unique_ptr<PracticeArchive> data, const QString& path)
{
    preview.reset();
    archive = std::move(data);
    partial.reset();
    startPreview();
    auto label = QFileInfo(path).completeBaseName();
    label.remove(QRegularExpression("-[0-9a-f]{12}$"));
    fileName->setText(label);
    fileName->setToolTip(QDir::toNativeSeparators(path));
    cursor = 0;
    skipCache = false;
    const int ports = qFromLittleEndian<qint32>(archive->inputs.constData()+268);
    you->setRecording(*archive,ports);
    resetFilters();
    kind->setCurrentIndex(Highlights);
    moveFilter->setCurrentIndex(0);
    techFilter->setCurrentIndex(0);
    if (worker) body->setEnabled(true);
    else busy(false);
    indexGames();
}

int PracticeDialog::player() const { return you->value()-1; }
int PracticeDialog::opponent() const { return player()==0 ? 1 : 0; }

void PracticeDialog::resetFilters()
{
    for (auto* field : {yourCharacter,theirCharacter}) field->setCurrentIndex(0);
    for (int i=0;i<2;++i)
    {
        QSignalBlocker low(minimum[i]), high(maximum[i]);
        minimum[i]->setValue(0);
        maximum[i]->setValue(999);
    }
}

void PracticeDialog::indexGames(int from)
{
    const auto& frames = archive->frames;
    auto& games = timeline->games;
    if (!from)
    {
        games.clear();
        game->clear();
    }
    std::set<int> mine, theirs;
    for (int i=from; i<int(frames.size()); ++i)
    {
        const auto& f = frames[i];
        const auto& p = f.ports[player()];
        const auto& o = f.ports[opponent()];
        if (p.present) mine.insert(p.character);
        if (o.present) theirs.insert(o.character);
        if (i && f.game==frames[i-1].game) continue;
        if (i) games.back().end = i-1;
        const QString label = QString("G%1    %2  vs  %3").arg(f.game)
            .arg(fighter(p.present ? p.character : -1),fighter(o.present ? o.character : -1));
        auto icons = matchup(archive->stock(f.game,player()),archive->stock(f.game,opponent()));
        games.push_back({i,int(frames.size())-1,o.character,QString::number(f.game),label,icons});
        game->addItem(QIcon(icons),label);
    }
    games.back().end = int(frames.size())-1;
    auto fill = [&](QComboBox* c,const std::set<int>& ids,int port) {
        if (!from)
        {
            c->clear();
            c->addItem("All fighters",-1);
        }
        for (int id : ids)
        {
            if (c->findData(id)>=0) continue;
            QPixmap icon;
            for (const auto& g : games)
            {
                const auto& f = frames[g.start];
                if (f.ports[port].present && f.ports[port].character==id)
                {
                    icon = portrait(archive->stock(f.game,port));
                    break;
                }
            }
            c->addItem(QIcon(icon),fighter(id),id);
        }
    };
    fill(yourCharacter,mine,player());
    fill(theirCharacter,theirs,opponent());
    if (!from || !worker)
        seek(cursor);
    else
    {
        // Appending shouldn't restart the paused seek debounce or repaint
        // the same video frame. Only the displayed duration has changed.
        const auto& g = games[timeline->current];
        if (!comboTrack->lesson) updateStamp(g.start,g.end);
    }
    search(from);
}

void PracticeDialog::search(int from)
{
    using practice::Event;
    if (!archive || archive->frames.empty()) return;
    const int filter = kind->currentIndex(), me = player(), them = opponent();
    const auto& frames = archive->frames;
    const bool byMove = filter>=Hits && filter<=Shield;
    const bool byTech = filter==Chases || filter==MissedChases;
    moveFilter->setVisible(byMove);
    techFilter->setVisible(byTech);
    updating = true;
    const int scroll = moments->verticalScrollBar()->value();
    // A chase at the previous batch boundary may now have a known outcome.
    if (filter==MissedChases && from) from = std::max(1,from-practice::maxTechChaseFrames);
    // Re-evaluate the unfinished combo at a batch boundary. Everything
    // before it, including the selected QListWidgetItem, stays in place.
    if (from)
    {
        while (from>1 && frames[from-1].game==frames[from-2].game &&
               (frames[from-1].ports[me].hits || frames[from-1].ports[them].hits))
            --from;
        auto& stocks = timeline->stocks;
        stocks.erase(std::remove_if(stocks.begin(),stocks.end(),
            [from](const auto& mark){ return mark.frame>=from; }),stocks.end());
        while (!timeline->results.empty() && timeline->results.back().frame>=from)
            timeline->results.pop_back();
    }
    else
    {
        moments->clear();
        headers.clear();
        timeline->stocks.clear();
        timeline->results.clear();
    }
    struct Entry { int index; QString title; };
    std::vector<Entry> found;
    const int mine = yourCharacter->currentData().toInt(), theirs = theirCharacter->currentData().toInt();
    const auto minMe = uint32_t(minimum[0]->value()), maxMe = uint32_t(maximum[0]->value());
    const auto minThem = uint32_t(minimum[1]->value()), maxThem = uint32_t(maximum[1]->value());
    const int applied = (mine>=0) + (theirs>=0) + (minMe || maxMe<999) + (minThem || maxThem<999);
    clearFilters->setVisible(applied>0);
    filterCount->setText(applied ? QString::number(applied) : QString{});
    filters->setIconColorOverride(applied ? Theme::tokens().accentInk : QColor());
    auto add = [&](int i,const QString& title) {
        const auto& ports = frames[i].ports;
        if ((mine>=0 && (!ports[me].present || ports[me].character!=mine)) ||
            (theirs>=0 && (!ports[them].present || ports[them].character!=theirs))) return;
        if (!ports[me].present || !ports[them].present) return;
        if (ports[me].damage<minMe || ports[me].damage>maxMe ||
            ports[them].damage<minThem || ports[them].damage>maxThem) return;
        found.push_back({i,title});
    };
    for (int port : {me,them})
    {
        bool ours = port==them;
        int start = -1;
        uint32_t peak = 0;
        auto endCombo = [&] {
            if (start>=0 && peak>=2 && (filter==Highlights || filter==(ours ? Combos : Against)))
                add(start,QString("%1 · %2 hits").arg(ours ? "My combo" : "Their combo").arg(peak));
            peak = 0;
            start = -1;
        };
        for (int i=std::max(1,from); i<int(frames.size()); ++i)
        {
            const auto& a = frames[i-1].ports[port];
            const auto& b = frames[i].ports[port];
            if (frames[i].game!=frames[i-1].game || !a.present || !b.present)
            {
                endCombo();
                continue;
            }
            if (b.stocks<a.stocks)
            {
                timeline->stocks.push_back({i,ours});
                if (filter==Highlights || filter==(ours ? Taken : Lost))
                    add(i,ours ? "Stock taken" : "Stock lost");
            }
            if (a.stocks!=b.stocks || b.hits<a.hits) endCombo();
            // The old hit count can linger after a KO. Wait for a new
            // counter change on the same stock before starting another combo.
            if (a.stocks==b.stocks && b.hits && b.hits!=a.hits)
            {
                if (start<0) start=i;
                peak = b.hits;
            }
        }
        endCombo();
    }
    // These event queries only need one prior frame to detect a transition.
    const int base = std::max(0,from-1);
    practice::Timeline tail;
    if (base && (filter==Highlights || filter>=Hits)) tail.assign(frames.begin()+base,frames.end());
    const auto& range = tail.empty() ? frames : tail;
    // Include tech chases even in short clips with no multi-hit strings.
    if (filter==Highlights || filter>=Hits)
    {
        static const Event types[] = {Event::Hit,Event::HitTaken,Event::Move,Event::Shielded,
                                      Event::Grab,Event::TechChase,Event::MissedChase,Event::Ledge};
        practice::Query q;
        q.player = me;
        q.opponent = them;
        q.event = filter==Highlights ? Event::TechChase : types[filter-Hits];
        q.window = 1;
        if (byTech) q.response = practice::Response(techFilter->currentData().toInt());
        if (byMove)
        {
            const auto& move = moves[moveFilter->currentIndex()];
            q.firstAction = move.first;
            q.lastAction = move.last;
        }
        for (const auto& hit : practice::search(range,q))
        {
            if (byTech || filter==Highlights)
            {
                add(base+int(hit.index),techName(hit));
                continue;
            }
            const auto name = actionName(hit.action);
            add(base+int(hit.index),byMove && !name.startsWith("0x") ? name : kind->currentText());
        }
    }
    std::stable_sort(found.begin(),found.end(),[](auto& a,auto& b){return a.index<b.index;});
    int section = timeline->results.empty() ? -1 : frames[timeline->results.back().frame].game;
    int row = timeline->results.empty() ? 0 : timeline->results.back().row+1;
    auto nextRow = [&](int at, bool header) {
        auto* item = moments->item(row);
        if (!item || item->data(Header).toBool()!=header || item->data(FrameIndex).toInt()!=at)
        {
            item = new QListWidgetItem;
            moments->insertItem(row,item);
            item->setData(FrameIndex,at);
        }
        ++row;
        return item;
    };
    for (const auto& entry : found)
    {
        const auto& f = frames[entry.index];
        const auto& g = timeline->games[timeline->gameAt(entry.index)];
        if (section!=f.game)
        {
            section = f.game;
            headers.insert(section,row);
            auto* header = nextRow(g.start,true);
            header->setText(QString("GAME %1").arg(section));
            header->setFlags(Qt::ItemIsEnabled);
            header->setData(Header,true);
            header->setData(FrameIndex,g.start);
            header->setData(FirstName,fighter(f.ports[me].character));
            header->setData(SecondName,fighter(f.ports[them].character));
            header->setData(FirstStock,portrait(archive->stock(section,me),3));
            header->setData(SecondStock,portrait(archive->stock(section,them),3));
            header->setToolTip(g.label);
        }
        auto* item = nextRow(entry.index,false);
        item->setText(entry.title);
        item->setData(FrameIndex,entry.index);
        item->setData(Time,timecode(entry.index-g.start));
        const auto pct = QString("%1%   %2%").arg(f.ports[me].damage).arg(f.ports[them].damage);
        item->setData(Percent,QString::number(f.ports[me].damage)+"%");
        item->setData(OtherPercent,QString::number(f.ports[them].damage)+"%");
        item->setData(Qt::AccessibleTextRole,entry.title+"  "+timecode(entry.index-g.start)+"  "+pct);
        timeline->results.push_back({entry.index,false,row-1});
    }
    while (moments->count()>row) delete moments->takeItem(row);
    if (from) moments->verticalScrollBar()->setValue(scroll);
    else if (headers.contains(frames[cursor].game))
        moments->scrollToItem(moments->item(headers.value(frames[cursor].game)),QAbstractItemView::PositionAtTop);
    updating = false;
    count->setText(timeline->results.empty() ? (worker ? "MOMENTS    0" : "No matching moments")
                                              : QString("MOMENTS    %1").arg(timeline->results.size()));
    timeline->update();
}

void PracticeDialog::showFinder(bool open)
{
    if (!archive || training) return;
    pause();
    finder->reset(open);
    // Only one fixed-width panel may contribute to the minimum width.
    (open ? panel : static_cast<QWidget*>(finder))->hide();
    (open ? static_cast<QWidget*>(finder) : panel)->show();
    timing->setVisible(!open);
    early->setVisible(!open);
    saveButton->setVisible(!open);
    practiceButton->setText(open ? "Practice combo" : "Take over");
    clearRoute();
}

void PracticeDialog::runSearch()
{
    pause();
    const auto& f = archive->frames[cursor];
    const auto& p = f.ports[player()];
    const auto& d = f.ports[opponent()];
    if (!p.human || !d.human || p.action <= 9 || d.action <= 9)
        return report("Pick a frame with both players in play.");
    const auto rom = host->ResolvePracticeRom({},archive->digest());
    if (rom.isEmpty()) return report("Add the matching ROM to your library to find combos.");
    if (!worker) report({});
    waitForRoute();
    const bool live = archive->growing();
    finder->start(live ? archive->workingDirectory() : archive->path(),rom,
                  live ? int(archive->frames.size()) : 0,f.record,player(),opponent());
}

void PracticeDialog::exportCombo()
{
    if (!archive || !solving) return;
    pause();
    finder->markUsed();
    // Snapshot before the file dialog starts another event loop. Results
    // arriving while the user picks a destination belong to a later view.
    const auto& f = archive->frames[cursor];
    auto info = finder->debugInfo(f.record,player(),opponent());
    info["schema"] = 1;
    info["build"] = QCoreApplication::applicationVersion();
    info["romMD5"] = archive->digest();
    info["game"] = f.game;
    info["frame"] = f.number+1;
    info["stage"] = f.stage;
    info["comboFrame"] = comboTrack->lesson ? comboTrack->index : -1;
    QJsonArray fighters;
    for (int port = 0; port < int(f.ports.size()); ++port)
    {
        const auto& p = f.ports[port];
        if (!p.present) continue;
        fighters.append(QJsonObject{{"port",port},{"fighter",fighter(p.character)},{"character",p.character},
            {"action",p.action},{"damage",int(p.damage)},{"stocks",p.stocks},{"facing",p.facing},
            {"x",p.x},{"y",p.y},{"vy",p.vy},{"air",p.air},{"hitlag",int(p.hitlag)},{"stun",int(p.stun)}});
    }
    info["fighters"] = fighters;
    const auto krec = KailleraExport::Combo::debugRecording(archive->inputs,info,
        comboTrack->lesson ? &comboTrack->lesson->line : nullptr);
    if (krec.isEmpty()) return report("Could not prepare this recording for debug export.");

    QFileDialog dialog(this,"Save Combo Finder debug recording",
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),"Replay recording (*.krec)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("krec");
    dialog.selectFile(QString("combo-g%1-f%2.krec").arg(f.game).arg(f.number+1));
    if (!dialog.exec() || dialog.selectedFiles().isEmpty()) return;
    QSaveFile out(dialog.selectedFiles().first());
    if (!out.open(QIODevice::WriteOnly) || out.write(krec) != krec.size() || !out.commit())
        return report("Could not save the debug recording. "+out.errorString());
    QToolTip::showText(debugButton->mapToGlobal(debugButton->rect().topLeft()),
                       "Debug recording saved",debugButton,{},2500);
}

void PracticeDialog::waitForRoute()
{
    // Filtering out the last visible lesson must also clear its playback
    // and practice button without moving the original search cursor.
    if (comboTrack->lesson) clearRoute();
    solving = true;
    game->setEnabled(false);
    timeline->setEnabled(false);
    transport->setEnabled(false);
    practiceButton->setEnabled(false);
    comboInfo->hide();
    debugButton->show();
}

void PracticeDialog::clearRoute()
{
    pause();
    solving = false;
    debugButton->hide();
    comboInfo->setVisible(!finder->isHidden());
    if (comboTrack->lesson && preview) preview->track();
    comboTrack->lesson.reset();
    screen->seeking = false;
    comboTrack->hide();
    timeline->show();
    timeline->setEnabled(true);
    legend->setText(legendText());
    legend->show();
    game->setEnabled(true);
    transport->setEnabled(true);
    seek(cursor);
}

void PracticeDialog::showRoute(const practice::combo::Lesson& result,bool play)
{
    pause();
    const bool same = comboTrack->lesson && comboTrack->lesson->line.inputs == result.line.inputs;
    comboTrack->lesson = std::make_shared<practice::combo::Lesson>(result);
    timeline->hide();
    comboTrack->show();
    transport->setEnabled(true);
    practiceButton->setEnabled(true);
    legend->hide();
    if (!same)
    {
        if (!preview) startPreview(true);
        else preview->track(archive->frames[cursor].record,player(),opponent(),result.line.inputs);
        screen->frame = archive->image(cursor);
        screen->approximate = true;
        screen->update();
    }
    seekRoute(0);
    if (play) toggle();
}

void PracticeDialog::seekRoute(int frame)
{
    if (!comboTrack->lesson) return;
    const auto& line = comboTrack->lesson->line;
    const int length = int(line.inputs.size());
    const int at = std::clamp(frame,0,length);
    const bool stepping = std::abs(at-comboTrack->index) == 1;
    comboTrack->index = at;
    comboTrack->update();
    finder->setFrame(at);
    comboTrack->setToolTip(comboTrack->description());
    stamp->setText(QString("Frame %1  /  %2\n%3").arg(at).arg(length).arg(timecode(at)));
    const auto& f = archive->frames[cursor];
    const auto& d = f.ports[opponent()];
    int damage = 0;
    for (const auto& hit : line.hits) if (hit.frame <= at) damage = hit.damage;
    const auto target = QString("%1   %2%").arg(fighter(d.character)).arg(d.damage+damage);
    headline->setText(line.ko ? target : target+QString("     ·     +%1%").arg(damage));
    updatePicture(stepping);
}

void PracticeDialog::moveBy(int frames)
{
    if (comboTrack->lesson) comboTrack->jump(comboTrack->index+frames);
    else timeline->jump(cursor+frames);
}

void PracticeDialog::updatePicture(bool stepping)
{
    if (training) return;
    const auto& g = timeline->games[timeline->current];
    const auto& frames = archive->frames;
    const auto& lesson = comboTrack->lesson;
    const int start = frames[cursor].record;
    const int record = start+(lesson ? comboTrack->index : 0);
    QImage image;
    if (preview)
    {
        // Keep the next frames warm for the step buttons as well as Play.
        image = preview->image(record,lesson ? start : frames[g.start].record,
            lesson ? start+int(lesson->line.inputs.size()) : frames[g.end].record,
            clock->isActive() || stepping);
    }
    if (image.isNull())
    {
        const bool waiting = preview && preview->waiting(record);
        // A cache miss can happen in either direction. Don't flash the
        // archive's one-second thumbnail or a loading badge for one step.
        if (stepping && waiting && !screen->frame.isNull()) return;
        if (lesson)
        {
            if (!clock->isActive() || !comboTrack->index)
            {
                screen->seeking = waiting;
                screen->update();
            }
            return;
        }
        // Keep immediate thumbnail feedback for larger paused seeks.
        if (clock->isActive() && waiting && !screen->approximate &&
            !screen->frame.isNull() && cursor>g.start) return;
    }
    screen->seeking = false;
    screen->approximate = archive->compact() && image.isNull();
    screen->frame = image.isNull() ? archive->image(cursor) : image;
    screen->update();
}

void PracticeDialog::seek(int i)
{
    if (comboTrack->lesson) return seekRoute(comboTrack->index);
    const auto& frames = archive->frames;
    const int oldGame = timeline->current;
    const int previous = cursor;
    cursor = std::clamp(i,0,int(frames.size())-1);
    timeline->current = timeline->gameAt(cursor);
    timeline->index = cursor;
    timeline->update();
    game->setCurrentIndex(timeline->current);
    auto& g = timeline->games[timeline->current];
    const auto& f = frames[cursor];
    you->setMatch(*archive,f);
    if (oldGame!=timeline->current && headers.contains(f.game))
    {
        auto* item = moments->currentItem();
        if (!item || item->data(FrameIndex).toInt()!=cursor)
            moments->scrollToItem(moments->item(headers.value(f.game)),QAbstractItemView::PositionAtTop);
    }
    updatePicture(std::abs(cursor-previous) == 1 && oldGame == timeline->current);
    const auto& p = f.ports[player()];
    const auto& o = f.ports[opponent()];
    const auto myStock = portrait(archive->stock(f.game,player()),3);
    const auto theirStock = portrait(archive->stock(f.game,opponent()),3);
    if (myStock.isNull() || theirStock.isNull())
        headline->setText(QString("%1   %2%      ·      %3   %4%").arg(fighter(p.character)).arg(p.damage)
                          .arg(fighter(o.character)).arg(o.damage));
    else
    {
        QPixmap hud(QSize(190,32)*devicePixelRatioF());
        hud.setDevicePixelRatio(devicePixelRatioF());
        hud.fill(Qt::transparent);
        QPainter paint(&hud);
        paint.setFont(Theme::uiFont(16,QFont::Bold));
        paint.setPen(Theme::tokens().ink);
        paint.drawPixmap(3,1,myStock);
        paint.drawPixmap(104,1,theirStock);
        paint.drawText(QRect(34,0,60,32),Qt::AlignVCenter,QString::number(p.damage)+"%");
        paint.drawText(QRect(135,0,55,32),Qt::AlignVCenter,QString::number(o.damage)+"%");
        paint.end();
        headline->setPixmap(hud);
    }
    updateStamp(g.start,g.end);
    const bool playable = p.present && p.human && o.present && o.human;
    if (!finder->isHidden() && !solving)
    {
        finder->suggest(f,player(),opponent());
        comboInfo->setText(QString("P%1  %2    ·    Frame %3").arg(player()+1).arg(fighter(p.character)).arg(f.number+1));
    }
    practiceButton->setEnabled(playable && finder->isHidden());
    saveButton->setEnabled(playable);
    findButton->setEnabled(playable && p.action > 9 && o.action > 9);
}

void PracticeDialog::updateStamp(int start,int end)
{
    stamp->setText(QString("%1  /  %2\nFrame %3").arg(timecode(cursor-start),
                    timecode(end-start+1)).arg(archive->frames[cursor].number+1));
}

void PracticeDialog::pause()
{
    clock->stop();
    transport->setAccessibleName("Play");
    static_cast<LobbyButton*>(transport)->setIconName("play-fill");
}

void PracticeDialog::toggle()
{
    if (clock->isActive()) return pause();
    if (!archive) return;
    if (comboTrack->lesson)
    {
        finder->markUsed();
        if (comboTrack->index == int(comboTrack->lesson->line.inputs.size())) seekRoute(0);
    }
    else if (solving) return;
    else if (!worker && cursor==int(archive->frames.size())-1) seek(0);
    fraction = 0;
    elapsed.start();
    clock->start();
    updatePicture();
    transport->setAccessibleName("Pause");
    static_cast<LobbyButton*>(transport)->setIconName("header-pause");
}

namespace
{
QString situationDir() { return library()+"/Situations"; }

QString situationName(QWidget* parent,const QString& title,const QString& suggested)
{
    QInputDialog input(parent);
    input.setWindowTitle(title);
    input.setLabelText("Name");
    input.setTextValue(suggested);
    input.setOkButtonText("Save");
    if (auto* field = input.findChild<QLineEdit*>()) field->setMaxLength(100);
    input.resize(380,input.sizeHint().height());
    return input.exec() ? input.textValue().trimmed() : QString{};
}
}

void PracticeDialog::saveSituation()
{
    if (training || !archive) return;
    pause();
    Situation item;
    item.drill = selectedDrill();
    item.romHash = QByteArray::fromHex(archive->digest().toLatin1());
    const auto& f = item.drill.handoff;
    const int at = handoffIndex();
    // The screen can still be holding the previous frame during a seek.
    const bool current = at == cursor && !comboTrack->lesson && !(preview && preview->waiting(f.record));
    item.picture = current && !screen->frame.isNull() ? screen->frame : archive->image(at);
    QString name = QString("%1 vs %2").arg(fighter(f.ports[player()].character),fighter(f.ports[opponent()].character));
    if (auto* row = moments->currentItem(); row && row->isSelected() &&
        !row->data(Header).toBool() && row->data(FrameIndex).toInt()==cursor) name = row->text();
    item.name = situationName(this,"Save situation",name);
    if (item.name.isEmpty()) return;
    auto path = situationDir()+"/"+QDateTime::currentDateTimeUtc().toString("yyyyMMddhhmmsszzz")+
                "-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".drill";
    if (!QDir().mkpath(situationDir()) || !item.save(path,archive->inputs))
        return report("Could not save the situation in "+situationDir());
    savedPath = path;
    findSaved->clear();
    saveButton->setMinimumWidth(saveButton->sizeHint().width());
    saveButton->setText("Saved");
    static_cast<LobbyButton*>(saveButton)->setIconName("check-line");
    QTimer::singleShot(1600,this,[this] {
        saveButton->setText("Save situation");
        static_cast<LobbyButton*>(saveButton)->setIconName(":/icons/white/svg/save-3-line.svg");
    });
}

void PracticeDialog::buildLibrary()
{
    collection = new QWidget;
    collection->setObjectName("panel");
    collection->hide();
    auto* layout = new QVBoxLayout(collection);
    layout->setContentsMargins(16,16,16,16);
    layout->setSpacing(12);
    auto* heading = new QLabel("SAVED SITUATIONS");
    heading->setFont(Theme::pixelFont(14,0.5));
    findSaved = new QLineEdit;
    findSaved->setPlaceholderText("Search by name or fighter");
    findSaved->setClearButtonEnabled(true);
    findSaved->setMaximumWidth(360);
    auto* top = row({heading,findSaved});
    top->setStretch(1,1);
    layout->addLayout(top);
    situations = new QListWidget;
    situations->setItemDelegate(new SituationDelegate(situations));
    situations->setMouseTracking(true);
    situations->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    situations->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    situations->setUniformItemSizes(true);
    layout->addWidget(situations,1);
    emptyLibrary = new QLabel;
    emptyLibrary->setAlignment(Qt::AlignCenter);
    layout->addWidget(emptyLibrary,1);
    auto* rename = button("Rename","edit-line");
    auto* remove = button("Remove",":/icons/white/svg/delete-bin-line.svg");
    auto* playButton = button("Practice","gamepad-line",true);
    playButton->setButtonSize(LobbyButton::Size::Large);
    auto* actions = row({rename,remove});
    actions->addStretch();
    actions->addWidget(playButton);
    layout->addLayout(actions);
    connect(situations,&QListWidget::currentRowChanged,this,[=](int i) {
        for (auto* b : {rename,remove,playButton}) b->setEnabled(i>=0);
    });
    connect(findSaved,&QLineEdit::textChanged,this,&PracticeDialog::filterLibrary);
    connect(playButton,&QPushButton::clicked,this,&PracticeDialog::playSaved);
    connect(situations,&QListWidget::itemActivated,this,&PracticeDialog::playSaved);
    connect(rename,&QPushButton::clicked,this,[this] {
        if (!situations->currentItem()) return;
        const auto path = situations->currentItem()->data(Path).toString();
        Situation item;
        QByteArray inputs;
        if (!item.read(path,&inputs)) return report("Could not read the saved situation.");
        item.name = situationName(this,"Rename situation",item.name);
        if (item.name.isEmpty()) return;
        if (!item.save(path,inputs)) return report("Could not rename the situation.");
        refreshLibrary(path);
    });
    connect(remove,&QPushButton::clicked,this,[this] {
        auto* item = situations->currentItem();
        if (!item) return;
        if (QMessageBox::question(this,"Remove situation","Remove “"+item->text()+"” from your library?",
                                  QMessageBox::Yes | QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        if (!QFile::moveToTrash(item->data(Path).toString())) return report("Could not move the situation to the trash.");
        refreshLibrary();
    });
    for (auto* b : {rename,remove,playButton}) b->setEnabled(false);
}

void PracticeDialog::showLibrary(bool show)
{
    if (!finder->isHidden()) showFinder(false);
    pause();
    browsing = show;
    if (!worker) report({});
    collection->setVisible(show);
    body->setVisible(!show && (archive || worker));
    fileName->setVisible(!show);
    libraryButton->setVisible(!show || archive || worker);
    libraryButton->setText(show ? "Back to replay" : "Saved situations");
    static_cast<LobbyButton*>(libraryButton)->setIconName(show ? "arrow-left-s-line" : "panels-cards");
    if (show) refreshLibrary(savedPath);
    else if (archive) seek(cursor);
}

void PracticeDialog::refreshLibrary(const QString& select)
{
    situations->clear();
    QDir dir(situationDir());
    const auto files = dir.entryList({"*.drill"},QDir::Files | QDir::NoSymLinks,QDir::Name | QDir::Reversed);
    int invalid = 0;
    for (const auto& file : files)
    {
        const auto path = dir.filePath(file);
        Situation item;
        if (!item.read(path)) { ++invalid; continue; }
        auto* row = new QListWidgetItem(item.name,situations);
        row->setData(Path,path);
        row->setData(Qt::DecorationRole,QPixmap::fromImage(item.picture));
        const auto& frame = item.drill.handoff;
        const auto& mine = frame.ports[item.drill.player];
        const auto& other = frame.ports[item.drill.opponent];
        auto matchup = QString("P%1   %2  %3%     vs     %4  %5%").arg(item.drill.player+1)
                       .arg(fighter(mine.character)).arg(mine.damage).arg(fighter(other.character)).arg(other.damage);
        auto where = QString("Game %1     %2    ·    F%3").arg(frame.game).arg(timecode(frame.number)).arg(frame.number+1);
        row->setData(Matchup,matchup);
        row->setData(Location,where);
        row->setData(Qt::AccessibleTextRole,item.name+"   "+matchup+"   "+where);
        if (path==select) situations->setCurrentItem(row);
    }
    filterLibrary();
    if (invalid) report(QString("Could not read %1 saved situation(s).").arg(invalid));
}

void PracticeDialog::filterLibrary()
{
    const auto query = findSaved->text().trimmed();
    QListWidgetItem* first = nullptr;
    for (int i=0;i<situations->count();++i)
    {
        auto* row = situations->item(i);
        row->setHidden(!row->data(Qt::AccessibleTextRole).toString().contains(query,Qt::CaseInsensitive));
        if (!row->isHidden() && !first) first = row;
    }
    auto* current = situations->currentItem();
    if (!current || current->isHidden()) situations->setCurrentItem(first);
    situations->setVisible(first!=nullptr);
    emptyLibrary->setVisible(!first);
    emptyLibrary->setText(situations->count() ? "No matching situations" : "Use Save situation in a replay to start your library.");
}

void PracticeDialog::playSaved()
{
    if (!browsing || training || !situations->currentItem() || situations->currentItem()->isHidden()) return;
    if (!worker) report({});
    savedPath = situations->currentItem()->data(Path).toString();
    Situation item;
    QByteArray inputs;
    if (!item.read(savedPath,&inputs)) return report("Could not read the saved situation.");
    item.drill.playlist = true;
    startDrill(item.drill,inputs,QString::fromLatin1(item.romHash.toHex()));
}

void PracticeDialog::nextSituation()
{
    const int n = situations->count();
    for (int i=1;i<=n;++i)
    {
        const int next = (situations->currentRow()+i)%n;
        if (situations->item(next)->isHidden()) continue;
        situations->setCurrentRow(next);
        advancing = true;
        setEnabled(false);
        launch.start();
        return;
    }
}

int PracticeDialog::handoffIndex() const
{
    constexpr int advance[] = {0,6,15,30,60};
    return std::max(timeline->games[timeline->current].start,cursor-advance[early->currentIndex()]);
}

practice::Drill PracticeDialog::selectedDrill() const
{
    const auto& frames = archive->frames;
    const int first = timeline->games[timeline->current].start;
    const int at = comboTrack->lesson ? cursor : handoffIndex();
    practice::Drill d;
    d.player = player();
    d.opponent = opponent();
    d.handoff = frames[at];
    d.start = frames[std::max(first,at-45)];
    return d;
}

void PracticeDialog::takeOver()
{
    if (training || !archive) return;
    pause();
    auto d = selectedDrill();
    if (comboTrack->lesson)
    {
        finder->markUsed();
        finder->stop();
        finder->setLessons(d,speed->currentIndex() == 0 ? 4 : speed->currentIndex() == 1 ? 2 : 1);
        if (d.lessons.empty()) return report("Choose a combo to practice.");
    }
    startDrill(d,archive->inputs,archive->digest());
}

void PracticeDialog::startDrill(practice::Drill d,const QByteArray& inputs,const QString& digest)
{
    d.defense = defense;
    if (const auto* lesson = d.lesson())
    {
        d.defense.techs.fill(practice::Tech::AsFound);
        d.defense.di = practice::DI::AsFound;
        d.defense.direction = practice::Direction(std::max(0,lesson->options.direction));
        d.defense.firstHit = lesson->options.after+1;
        d.defense.playback = false;
        d.defense.escape = practice::Escape::Neutral;
    }
    d.music = music;
    d.duration = duration;
    if (!skipCache)
    {
        if (d.playlist) PracticeArchive::resumePoint(d,inputs,QByteArray::fromHex(digest.toLatin1()));
        else archive->resumePoint(d);
    }
    usedCache = bool(d.resume);
    const auto rom = host->ResolvePracticeRom({},digest);
    if (rom.isEmpty()) return report("The exact ROM used for this recording is missing. Refresh your ROM library.");
    if (!play(inputs,&d)) return report("Wait for the emulator to stop, then try again.");
    if (preview) preview->stopPrefetch();
    host->SetPracticeRom(rom);
    training = true;
    setEnabled(false);
    launch.start();
}

void PracticeDialog::finish()
{
    if (!training) return;
    training = false;
    const auto lesson = practice::status().lesson;
    host->SetPracticeRom({});
    practice::cancel();
    stop();
    report({});
    if (lesson && comboTrack->lesson) finder->restoreLesson(*lesson);
    if (archive && !browsing) seek(cursor);
    setEnabled(true);
}

void PracticeDialog::poll()
{
    if (advancing)
    {
        // The emulator tears down asynchronously, including its audio/video
        // plugins. Do not load a second replay until the previous one stops.
        if (isVisible() && !CoreIsEmulationRunning() && !CoreIsEmulationPaused() && !n02::isPlaybackActive())
        {
            advancing = false;
            setEnabled(true);
            report({});
            playSaved();
        }
        else if (launch.elapsed()>10000)
        {
            advancing = false;
            setEnabled(true);
            report("The emulator is still closing. Try the selected situation again.");
        }
        return;
    }
    if (!training) return;
    const auto state = practice::status();
    if (state.phase == practice::Phase::Playing)
    {
        if (!state.lesson) defense = state.defense;
        duration = state.duration;
        music = state.music;
        if (!state.leave) return;
    }
    if (state.leave || state.phase==practice::Phase::Error || state.phase==practice::Phase::Done ||
        (!n02::isPlaybackActive() && launch.elapsed()>1500))
    {
        finish();
        if (state.next && browsing) return nextSituation();
        if (state.phase==practice::Phase::Error && usedCache && !state.attempt)
        {
            skipCache = true;
            report("The local checkpoint could not be verified. Take over again to replay from the beginning.");
        }
        else if (!state.message.empty()) report(QString::fromStdString(state.message));
    }
}

void PracticeDialog::done(int result)
{
    advancing = false;
    pause();
    finder->stop();
    if (worker)
    {
        worker->disconnect(this);
        worker->kill();
        worker->waitForFinished(3000);
    }
    finish();
    QDialog::done(result);
}
