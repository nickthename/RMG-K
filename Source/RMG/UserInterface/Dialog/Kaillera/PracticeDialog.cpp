#include "PracticeDialog.hpp"
#include "PracticePreview.hpp"
#include "UserInterface/Dialog/Lobby/LobbyWidgets.hpp"
#include "UserInterface/Dialog/Lobby/LobbyTheme.hpp"
#include <QStyledItemDelegate>
#include "UserInterface/MainWindow.hpp"
#include <RMG-Core/Directories.hpp>
#include "n02_client.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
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
#include <cmath>
#include <set>

using KailleraExport::PracticeArchive;

namespace Theme = UserInterface::Dialog::LobbyTheme;
using UserInterface::Dialog::LobbyButton;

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

enum Filter { Highlights, Combos, Against, Taken, Lost, Hits, HitBy, Moves, Shield, Grabs, Techs, Missed, Ledge };
}

class ReplayScreen final : public QWidget
{
public:
    QImage frame;
    bool approximate = false;
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#070b11"));
        if (frame.isNull()) return;
        QRect target(QPoint(),frame.size().scaled(size(),Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target,frame);
        if (approximate)
        {
            const QRect badge(target.left()+8,target.top()+8,72,22);
            p.fillRect(badge,QColor(0,0,0,190));
            p.setPen(Qt::white);
            p.setFont(Theme::uiFont(11,QFont::DemiBold));
            p.drawText(badge,Qt::AlignCenter,"Preview");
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

PracticeDialog::PracticeDialog(UserInterface::MainWindow* parent, const QString& selected, Play start, std::function<void()> halt)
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
    auto* browser = button("ROM browser");
    connect(replays,&QPushButton::clicked,this,&QDialog::reject);
    connect(browser,&QPushButton::clicked,this,&QDialog::accept);
    auto* top = row({replays,title,fileName,cancelButton,openButton,browser});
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

    transport = button("Play","header-play");
    transport->setFixedWidth(91);
    auto* prev = button("1f","arrow-left-s-line");
    auto* next = button("1f","arrow-right-s-line");
    auto* backFive = button("«  5s");
    auto* aheadFive = button("5s  »");
    backFive->setToolTip("Back 5 seconds  (Left)");
    aheadFive->setToolTip("Forward 5 seconds  (Right)");
    prev->setToolTip("Previous frame  (Shift + Left)");
    next->setToolTip("Next frame  (Shift + Right)");
    transport->setToolTip("Play or pause  (Space)");
    stamp = new QLabel;
    speed = choices({"0.25×","0.5×","1×","2×"});
    speed->setCurrentIndex(2);
    speed->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    speed->setFixedWidth(96);
    auto* controls = row({transport,backFive,prev,next,aheadFive,stamp,speed});
    controls->setStretch(5,1);
    stamp->setAlignment(Qt::AlignCenter);
    left->addLayout(controls);
    timeline = new PracticeTrack;
    left->addWidget(timeline);
    legend = new QLabel(legendText());
    legend->setFont(Theme::uiFont(12,QFont::Medium));
    left->addWidget(legend);
    left->addSpacing(4);
    early = choices({"At cursor","6 frames early","15 frames early","30 frames early","60 frames early"});
    early->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    early->setFixedWidth(183);
    practiceButton = button("Take over","gamepad-line",true);
    practiceButton->setObjectName("primary");
    practiceButton->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    static_cast<LobbyButton*>(practiceButton)->setButtonSize(LobbyButton::Size::Large);
    auto* timing = new QLabel("START CONTROL");
    timing->setFont(Theme::pixelFont(12,0.5));
    auto* action = row({timing,early,practiceButton});
    action->setStretch(2,1);
    left->addLayout(action);
    auto* panel = new QWidget;
    panel->setObjectName("panel");
    panel->setFixedWidth(377);
    auto* right = new QVBoxLayout(panel);
    right->setContentsMargins(15,14,15,12);
    right->setSpacing(10);
    columns->addWidget(panel);
    you = choices();
    rival = choices();
    yourCharacter = choices();
    theirCharacter = choices();
    auto* ports = row({new QLabel("YOU"),new QLabel("OPPONENT")});
    for (int i=0;i<2;++i) ports->itemAt(i)->widget()->setFont(Theme::pixelFont(12,0.6));
    ports->setStretch(0,1);
    ports->setStretch(1,1);
    right->addLayout(ports);
    right->addLayout(row({you,rival}));
    right->addLayout(row({yourCharacter,theirCharacter}));
    right->addSpacing(6);
    count = new QLabel;
    count->setFont(Theme::pixelFont(14,0.6));
    count->setProperty("accent",true);
    right->addWidget(count);
    kind = choices({"All highlights","My combos","Opponent combos","Stocks taken","Stocks lost",
                    "Hits landed","Hits received","My moves","Shield pressure","My grabs",
                    "Opponent techs","Opponent missed techs","My ledge grabs"});
    moveFilter = choices();
    for (const auto& m : moves) moveFilter->addItem(m.name);
    right->addWidget(kind);
    right->addWidget(moveFilter);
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
        if ((worker && archive->growing() && cursor == int(archive->frames.size())-1) ||
            (preview && preview->waiting(archive->frames[cursor].record)))
        {
            elapsed.restart();
            return;
        }
        fraction += elapsed.restart() * 0.015 * (1 << speed->currentIndex());
        const int step = int(fraction);
        fraction -= step;
        if (step) seek(cursor+step);
        if (!worker && cursor == int(archive->frames.size())-1) pause();
    });
    connect(openButton,&QPushButton::clicked,this,&PracticeDialog::choose);
    connect(cancelButton,&QPushButton::clicked,this,[this] { if (worker) worker->kill(); });
    connect(transport,&QPushButton::clicked,this,&PracticeDialog::toggle);
    timeline->jump = [this](int i) {
        pause();
        seek(i);
        if (auto* selected = moments->currentItem(); selected && selected->data(FrameIndex).toInt()!=cursor)
            moments->clearSelection();
    };
    connect(prev,&QPushButton::clicked,this,[this]{ timeline->jump(cursor-1); });
    connect(next,&QPushButton::clicked,this,[this]{ timeline->jump(cursor+1); });
    connect(backFive,&QPushButton::clicked,this,[this]{ timeline->jump(cursor-300); });
    connect(aheadFive,&QPushButton::clicked,this,[this]{ timeline->jump(cursor+300); });
    connect(game,&QComboBox::activated,this,[this](int i){ timeline->jump(timeline->games[i].start); });
    connect(practiceButton,&QPushButton::clicked,this,&PracticeDialog::takeOver);
    auto shortcut = [body=this->body](QKeySequence key,QPushButton* button) {
        connect(new QShortcut(key,body),&QShortcut::activated,button,&QPushButton::click);
    };
    shortcut(QKeySequence(Qt::Key_Left),backFive);
    shortcut(QKeySequence(Qt::Key_Right),aheadFive);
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
    for (auto* who : {you,rival})
        connect(who,&QComboBox::activated,this,[this,who](int) {
            auto* other = who == you ? rival : you;
            if (player()==opponent()) other->setCurrentIndex((who->currentIndex()+1)%other->count());
            indexGames();
        });
    for (auto* field : {kind,moveFilter,yourCharacter,theirCharacter})
        connect(field,&QComboBox::activated,this,[this](int){ search(); });
    auto* back = new QShortcut(QKeySequence(Qt::Key_Escape),host);
    back->setAutoRepeat(false);
    connect(back,&QShortcut::activated,this,[this] {
        if (training) finish();
        else reject();
    });
    connect(this,&QObject::destroyed,back,&QObject::deleteLater);
    connect(this,&QDialog::finished,back,[back] { back->setEnabled(false); });
    auto* timer = new QTimer(this);
    connect(timer,&QTimer::timeout,this,&PracticeDialog::poll);
    timer->start(90);
    QTimer::singleShot(0,this,[this,selected] {
        if (selected.isEmpty()) choose();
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
    body->setVisible(converting || archive != nullptr);
    body->setEnabled(archive != nullptr);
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
    if (!path.isEmpty()) openRecording(path);
}

void PracticeDialog::openRecording(const QString& path)
{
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
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("RMG_PRACTICE_GROWING","1");
    worker->setProcessEnvironment(env);
    worker->setWorkingDirectory(QCoreApplication::applicationDirPath());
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

void PracticeDialog::startPreview()
{
    preview.reset();
    if (archive->compact())
    {
        const auto rom = host->ResolvePracticeRom({},archive->digest());
        if (!rom.isEmpty())
        {
            const bool live = archive->growing();
            preview = std::make_unique<PracticePreview>(live ? archive->workingDirectory() : archive->path(),rom,live);
            preview->ready = [this](int record) {
                if (archive->frames[cursor].record==record) updatePicture();
            };
            preview->failed = [this] {
                report("Full playback unavailable. Showing one-second previews.");
                if (!timeline->games.empty()) updatePicture();
            };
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
    for (auto* field : {you,rival})
    {
        field->clear();
        for (int i=0; i<ports; ++i)
            field->addItem(QString("P%1   %2").arg(i+1).arg(archive->name(i)),i);
    }
    you->setCurrentIndex(std::min(ports-1,archive->localPort()));
    rival->setCurrentIndex(player()==0 ? 1 : 0);
    kind->setCurrentIndex(Highlights);
    moveFilter->setCurrentIndex(0);
    if (worker) body->setEnabled(true);
    else busy(false);
    indexGames();
}

int PracticeDialog::player() const { return you->currentData().toInt(); }
int PracticeDialog::opponent() const { return rival->currentData().toInt(); }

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
        updateStamp(g.start,g.end);
    }
    search(from);
}

void PracticeDialog::search(int from)
{
    using practice::Event;
    const int filter = kind->currentIndex(), me = player(), them = opponent();
    const auto& frames = archive->frames;
    const bool byMove = filter>=Hits && filter<=Shield;
    moveFilter->setVisible(byMove);
    updating = true;
    const int scroll = moments->verticalScrollBar()->value();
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
    auto add = [&](int i,const QString& title) {
        const auto& ports = frames[i].ports;
        if ((mine>=0 && (!ports[me].present || ports[me].character!=mine)) ||
            (theirs>=0 && (!ports[them].present || ports[them].character!=theirs))) return;
        if (!ports[me].present || !ports[them].present) return;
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
            if (b.hits<a.hits || a.stocks!=b.stocks || !b.hits) endCombo();
            if (b.hits)
            {
                if (start<0) start=i;
                peak = std::max(peak,b.hits);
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
    if (filter==Highlights)
    {
        practice::Query q;
        q.player = me;
        q.opponent = them;
        q.window = 1;
        for (auto event : {Event::Tech,Event::Miss})
        {
            q.event = event;
            for (const auto& hit : practice::search(range,q))
                add(base+int(hit.index),event==Event::Tech ? "Opponent tech" : "Missed tech");
        }
    }
    if (filter>=Hits)
    {
        static const Event types[] = {Event::Hit,Event::HitTaken,Event::Move,Event::Shielded,
                                      Event::Grab,Event::Tech,Event::Miss,Event::Ledge};
        practice::Query q;
        q.player = me;
        q.opponent = them;
        q.event = types[filter-Hits];
        q.window = 1;
        if (byMove)
        {
            const auto& move = moves[moveFilter->currentIndex()];
            q.firstAction = move.first;
            q.lastAction = move.last;
        }
        for (const auto& hit : practice::search(range,q))
        {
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

void PracticeDialog::updatePicture()
{
    const auto& g = timeline->games[timeline->current];
    const auto& frames = archive->frames;
    QImage image;
    if (preview) image = preview->image(frames[cursor].record,frames[g.start].record,
                                       frames[g.end].record,clock->isActive());
    // During continuous playback the clock already waits for a late frame.
    // Hold the sharp picture until it arrives instead of flashing a thumbnail.
    // Explicit timeline jumps pause first and still get immediate feedback.
    if (image.isNull() && clock->isActive() && preview && preview->waiting(frames[cursor].record)
        && !screen->approximate && !screen->frame.isNull() && cursor>g.start) return;
    screen->approximate = archive->compact() && image.isNull();
    screen->frame = image.isNull() ? archive->image(cursor) : image;
    screen->update();
}

void PracticeDialog::seek(int i)
{
    const auto& frames = archive->frames;
    const int oldGame = timeline->current;
    cursor = std::clamp(i,0,int(frames.size())-1);
    timeline->current = timeline->gameAt(cursor);
    timeline->index = cursor;
    timeline->update();
    game->setCurrentIndex(timeline->current);
    auto& g = timeline->games[timeline->current];
    const auto& f = frames[cursor];
    if (oldGame!=timeline->current && headers.contains(f.game))
    {
        auto* item = moments->currentItem();
        if (!item || item->data(FrameIndex).toInt()!=cursor)
            moments->scrollToItem(moments->item(headers.value(f.game)),QAbstractItemView::PositionAtTop);
    }
    updatePicture();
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
    practiceButton->setEnabled(training || (p.present && p.human && o.present && o.human));
}

void PracticeDialog::updateStamp(int start,int end)
{
    stamp->setText(QString("%1  /  %2     ·     Frame %3").arg(timecode(cursor-start),
                    timecode(end-start+1)).arg(archive->frames[cursor].number+1));
}

void PracticeDialog::pause()
{
    clock->stop();
    transport->setText("Play");
    static_cast<LobbyButton*>(transport)->setIconName("header-play");
}

void PracticeDialog::toggle()
{
    if (clock->isActive()) return pause();
    if (!archive) return;
    if (!worker && cursor==int(archive->frames.size())-1) seek(0);
    fraction = 0;
    elapsed.start();
    clock->start();
    updatePicture();
    transport->setText("Pause");
    static_cast<LobbyButton*>(transport)->setIconName("header-pause");
}

void PracticeDialog::takeOver()
{
    if (training || !archive) return;
    pause();
    const auto& frames = archive->frames;
    const int first = timeline->games[timeline->current].start;
    const int advance[] = {0,6,15,30,60};
    const int at = std::max(first,cursor-advance[early->currentIndex()]);
    practice::Drill d;
    d.player = player();
    d.opponent = opponent();
    d.handoff = frames[at];
    d.start = frames[std::max(first,at-45)];
    d.defense = defense;
    d.music = music;
    d.duration = duration;
    if (!skipCache) archive->resumePoint(d);
    usedCache = bool(d.resume);
    const auto rom = host->ResolvePracticeRom({},archive->digest());
    if (rom.isEmpty()) return report("The exact ROM used for this recording is missing. Refresh your ROM library.");
    if (!play(archive->inputs,&d)) return report("Wait for the emulator to stop, then try again.");
    host->SetPracticeRom(rom);
    training = true;
    setEnabled(false);
    launch.start();
}

void PracticeDialog::finish()
{
    if (!training) return;
    training = false;
    host->SetPracticeRom({});
    practice::cancel();
    stop();
    report({});
    seek(cursor);
    setEnabled(true);
}

void PracticeDialog::poll()
{
    if (!training) return;
    const auto state = practice::status();
    if (state.phase == practice::Phase::Playing)
    {
        defense = state.defense;
        duration = state.duration;
        music = state.music;
        if (!state.leave) return;
    }
    if (state.leave || state.phase==practice::Phase::Error || state.phase==practice::Phase::Done ||
        (!n02::isPlaybackActive() && launch.elapsed()>1500))
    {
        finish();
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
    pause();
    if (worker)
    {
        worker->disconnect(this);
        worker->kill();
        worker->waitForFinished(3000);
    }
    finish();
    QDialog::done(result);
}
