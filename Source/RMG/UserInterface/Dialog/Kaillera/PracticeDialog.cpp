#include "PracticeDialog.hpp"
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

namespace
{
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

QPushButton* button(const QString& text)
{
    auto* b = new QPushButton(text);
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
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#070b11"));
        if (frame.isNull()) return;
        QRect target(QPoint(),frame.size().scaled(size(),Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target,frame);
    }
};

// The upper strip always spans the set. The lower strip magnifies just the
// current game, keeping frame-level navigation usable on long recordings.
class PracticeTrack final : public QWidget
{
public:
    struct Game { int start, end, character; QString label; };
    struct Mark { int frame; QColor color; };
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
        int span = width()-10;
        const auto& g = games[current];
        auto x = [&](int at) { return 5+qRound(double(span)*(at-g.start)/std::max(1,g.end-g.start)); };
        auto global = [&](int at) { return 5+qRound(double(span)*at/(games.back().end+1)); };
        for (const auto& item : games)
        {
            int l = global(item.start), r = global(item.end+1);
            auto color = QColor::fromHsv((item.character*137+201)%360,124, &item == &g ? 161 : 98);
            QRect tile(l,4,std::max(1,r-l-2),31);
            p.fillRect(tile,color);
            p.setPen(Qt::white);
            if (tile.width()>36)
                p.drawText(tile.adjusted(9,0,-5,0),Qt::AlignVCenter,
                           fontMetrics().elidedText(item.label,Qt::ElideRight,tile.width()-14));
        }
        for (const auto& mark : results)
            p.fillRect(global(mark.frame)-1,32,3,4,mark.color);
        p.fillRect(global(index)-1,1,2,38,Qt::white);
        p.fillRect(5,60,span,5,QColor("#35465a"));
        p.fillRect(5,60,x(index)-5,5,QColor("#61e5c2"));
        for (const auto& m : stocks)
            if (m.frame>=g.start && m.frame<=g.end) p.fillRect(x(m.frame)-2,45,4,12,m.color);
        for (const auto& m : results)
            if (m.frame>=g.start && m.frame<=g.end) p.fillRect(x(m.frame)-1,68,3,9,m.color);
        p.fillRect(x(index)-1,43,2,39,Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPoint(x(index),62),5,5);
    }
};

PracticeDialog::PracticeDialog(QWidget* parent, const QString& selected, Play start, std::function<void()> halt)
    : QDialog(parent), play(std::move(start)), stop(std::move(halt))
{
    setWindowTitle("Replay practice");
    setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint);
    resize(1140,790);
    setObjectName("lab");
    setStyleSheet(R"(
        QDialog#lab { background:#101722; }
        #lab QWidget { color:#eaf1f9; font:14px "Segoe UI"; }
        #lab QLabel { background:transparent; padding:0; }
        #lab QLabel[accent="true"] { color:#63e2c0; font-size:16px; font-weight:600; }
        #lab QPushButton, #lab QComboBox {
            background:#202d40; border:1px solid #35445b; border-radius:6px; padding:6px 10px; min-height:19px;
        }
        #lab QComboBox { padding-right:22px; }
        #lab QComboBox QAbstractItemView { background:#202d40; selection-background-color:#385174; color:white; }
        #lab QPushButton:hover, #lab QComboBox:hover { background:#30445f; border-color:#6786a5; }
        #lab QPushButton:pressed { background:#111e2e; }
        #lab QPushButton#primary { background:#62e5c1; border-color:#62e5c1; color:#10232b; font-weight:600; }
        #lab QPushButton#primary:hover { background:#9ef5de; }
        #lab QPushButton:disabled, #lab QComboBox:disabled { color:#798999; }
        #lab QWidget#panel { background:#172232; border-radius:10px; }
        #lab QListWidget { border:0; background:#172232; outline:0; }
        #lab QListWidget::item { padding:8px; border-bottom:1px solid #2a374a; }
        #lab QListWidget::item:hover { background:#223449; }
        #lab QListWidget::item:selected { background:#254b51; color:white; border-left:3px solid #64e8c2; }
        #lab QProgressBar { background:#243349; border:0; border-radius:4px; }
        #lab QProgressBar::chunk { background:#62e5c1; border-radius:4px; }
    )");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20,16,20,16);
    layout->setSpacing(12);
    auto* title = new QLabel("Replay practice");
    title->setProperty("accent",true);
    fileName = new QLabel;
    fileName->setTextFormat(Qt::PlainText);
    fileName->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    openButton = button("Open recording…");
    cancelButton = button("Cancel");
    cancelButton->hide();
    auto* top = row({title,fileName,cancelButton,openButton});
    top->setSpacing(18);
    top->setStretch(1,1);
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
    headline = new QLabel;
    headline->setMinimumWidth(215);
    headline->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
    auto* detail = row({game,headline});
    detail->setStretch(0,1);
    left->addLayout(detail);
    screen = new ReplayScreen;
    screen->setMinimumSize(400,220);
    left->addWidget(screen,1);

    transport = button("Play");
    transport->setFixedWidth(78);
    auto* prev = button("−1");
    auto* next = button("+1");
    prev->setToolTip("Previous frame  (Left)");
    next->setToolTip("Next frame  (Right)");
    transport->setToolTip("Play or pause  (Space)");
    stamp = new QLabel;
    speed = choices({"0.25×","0.5×","1×","2×"});
    speed->setCurrentIndex(2);
    speed->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    speed->setFixedWidth(96);
    auto* controls = row({transport,prev,next,stamp,speed});
    controls->setStretch(3,1);
    stamp->setAlignment(Qt::AlignCenter);
    left->addLayout(controls);
    timeline = new PracticeTrack;
    left->addWidget(timeline);
    auto* key = new QLabel("<font color='#82bdff'>● &nbsp;Your stock lost</font> &nbsp;&nbsp; "
                           "<font color='#ff9987'>● &nbsp;Opponent stock lost</font> &nbsp;&nbsp; "
                           "<font color='#62e5c1'>● &nbsp;Matches</font>");
    left->addWidget(key);
    left->addSpacing(4);
    early = choices({"At cursor","6 frames early","15 frames early","30 frames early","60 frames early"});
    early->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
    early->setFixedWidth(183);
    practiceButton = button("Take over");
    practiceButton->setObjectName("primary");
    practiceButton->setMinimumHeight(28);
    auto* action = row({new QLabel("Start control"),early,practiceButton});
    action->setStretch(2,1);
    left->addLayout(action);
    auto* panel = new QWidget;
    panel->setObjectName("panel");
    panel->setFixedWidth(335);
    auto* right = new QVBoxLayout(panel);
    right->setContentsMargins(15,14,15,12);
    right->setSpacing(10);
    columns->addWidget(panel);
    you = choices();
    rival = choices();
    yourCharacter = choices();
    theirCharacter = choices();
    auto* ports = row({new QLabel("You"),new QLabel("Opponent")});
    ports->setStretch(0,1);
    ports->setStretch(1,1);
    right->addLayout(ports);
    right->addLayout(row({you,rival}));
    right->addLayout(row({yourCharacter,theirCharacter}));
    right->addSpacing(6);
    count = new QLabel;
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
    moments->setUniformItemSizes(true);
    moments->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    right->addWidget(moments,1);
    body->hide();
    clock = new QTimer(this);
    clock->setTimerType(Qt::PreciseTimer);
    clock->setInterval(8);
    connect(clock,&QTimer::timeout,this,[this] {
        fraction += elapsed.restart() * 0.015 * (1 << speed->currentIndex());
        const int step = int(fraction);
        fraction -= step;
        if (step) seek(cursor+step);
        if (cursor == int(archive->frames.size())-1) pause();
    });
    connect(openButton,&QPushButton::clicked,this,&PracticeDialog::choose);
    connect(cancelButton,&QPushButton::clicked,this,[this] { if (worker) worker->kill(); });
    connect(transport,&QPushButton::clicked,this,&PracticeDialog::toggle);
    timeline->jump = [this](int i) { pause(); seek(i); };
    connect(prev,&QPushButton::clicked,this,[this]{ timeline->jump(cursor-1); });
    connect(next,&QPushButton::clicked,this,[this]{ timeline->jump(cursor+1); });
    connect(game,&QComboBox::activated,this,[this](int i){ timeline->jump(timeline->games[i].start); });
    connect(practiceButton,&QPushButton::clicked,this,&PracticeDialog::takeOver);
    for (auto pair : {std::make_pair(Qt::Key_Left,prev),{Qt::Key_Right,next},{Qt::Key_Space,transport}})
        connect(new QShortcut(QKeySequence(pair.first),body),&QShortcut::activated,pair.second,&QPushButton::click);
    connect(moments,&QListWidget::currentRowChanged,this,[this](int row) {
        if (row>=0 && !updating) timeline->jump(moments->item(row)->data(Qt::UserRole).toInt());
    });
    connect(moments,&QListWidget::itemClicked,this,[this](QListWidgetItem* item) {
        timeline->jump(item->data(Qt::UserRole).toInt());
    });
    for (auto* who : {you,rival})
        connect(who,&QComboBox::activated,this,[this,who](int) {
            auto* other = who == you ? rival : you;
            if (player()==opponent()) other->setCurrentIndex((who->currentIndex()+1)%other->count());
            indexGames();
        });
    for (auto* field : {kind,moveFilter,yourCharacter,theirCharacter})
        connect(field,&QComboBox::activated,this,[this](int){ search(); });
    auto* back = new QShortcut(QKeySequence(Qt::Key_Escape),parent->parentWidget());
    back->setEnabled(false);
    connect(back,&QShortcut::activated,this,&PracticeDialog::finish);
    connect(this,&QObject::destroyed,back,&QObject::deleteLater);
    auto* timer = new QTimer(this);
    connect(timer,&QTimer::timeout,this,[this,back] {
        poll();
        back->setEnabled(training);
    });
    timer->start(90);
    QTimer::singleShot(0,this,[this,selected] {
        if (selected.isEmpty()) choose();
        else openRecording(selected);
    });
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
    body->setVisible(!converting && archive != nullptr);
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
    const auto target = QDir(library()).filePath(info.completeBaseName()+"-"+key+".rmgr");
    if (QFile::exists(target))
    {
        if (!data->open(target,reason) || data->inputs!=raw)
            return report("Cannot reuse the existing conversion. Move it out of "+library()+" and try again.");
        return load(std::move(data),target);
    }
    const auto title = QString::fromUtf8(raw.mid(132,128).split('\0').first());
    auto* window = qobject_cast<UserInterface::MainWindow*>(parentWidget()->parentWidget());
    const auto rom = window ? window->ResolvePracticeRom(title) : QString();
    if (rom.isEmpty()) return report("Add "+title+" to the ROM browser, refresh it, then reopen the recording.");
    if (!QDir().mkpath(library())) return report("Cannot create "+library());
    convert(info.absoluteFilePath(),target,rom);
}

void PracticeDialog::convert(const QString& source, const QString& target, const QString& rom)
{
    auto staging = std::make_shared<QTemporaryDir>(library()+"/.convert-XXXXXX");
    if (!staging->isValid()) return report("Cannot write to "+library());
    busy(true);
    report("Preparing "+QFileInfo(source).fileName()+"…");
    worker = new QProcess(this);
    worker->setWorkingDirectory(QCoreApplication::applicationDirPath());
    worker->setReadChannel(QProcess::StandardError);
    connect(worker,&QProcess::readyReadStandardError,this,[this] {
        while (worker->canReadLine())
        {
            const auto line = worker->readLine().trimmed();
            const auto parts = line.split(' ');
            if (parts.size()==4 && parts[0]=="LAB")
            {
                const int at = parts[1].toInt(), total = std::max(1,parts[2].toInt());
                progress->setRange(0,total);
                progress->setValue(at);
                report(QString("Converting   %1%     ·     %2 games found").arg(100LL*at/total).arg(parts[3].toInt()));
            }
            else if (!line.isEmpty()) worker->setProperty("detail",QString::fromUtf8(line));
        }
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
        openRecording(target);
    });
    worker->start(QCoreApplication::applicationFilePath(),{"--export-practice","--export-krec",source,
        "--export-rom",rom,"--export-output",staging->filePath("session.rmgr")});
}

void PracticeDialog::load(std::unique_ptr<PracticeArchive> data, const QString& path)
{
    archive = std::move(data);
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
    busy(false);
    indexGames();
}

int PracticeDialog::player() const { return you->currentData().toInt(); }
int PracticeDialog::opponent() const { return rival->currentData().toInt(); }

void PracticeDialog::indexGames()
{
    const auto& frames = archive->frames;
    auto& games = timeline->games;
    games.clear();
    game->clear();
    std::set<int> mine, theirs;
    for (int i=0; i<int(frames.size()); ++i)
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
        games.push_back({i,int(frames.size())-1,o.character,label});
        game->addItem(label);
    }
    auto fill = [](QComboBox* c,const std::set<int>& ids) {
        c->clear();
        c->addItem("All fighters",-1);
        for (int id : ids) c->addItem(fighter(id),id);
    };
    fill(yourCharacter,mine);
    fill(theirCharacter,theirs);
    seek(cursor);
    search();
}

void PracticeDialog::search()
{
    using practice::Event;
    const int filter = kind->currentIndex(), me = player(), them = opponent();
    const auto& frames = archive->frames;
    const bool byMove = filter>=Hits && filter<=Shield;
    moveFilter->setVisible(byMove);
    updating = true;
    moments->clear();
    timeline->stocks.clear();
    timeline->results.clear();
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
                add(start,QString("%1   ·   %2 hits").arg(ours ? "My combo" : "Opponent combo").arg(peak));
            peak = 0;
            start = -1;
        };
        for (int i=1; i<int(frames.size()); ++i)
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
                timeline->stocks.push_back({i,QColor(ours ? "#ff9987" : "#82bdff")});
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
            for (const auto& hit : practice::search(frames,q))
                add(int(hit.index),event==Event::Tech ? "Opponent tech" : "Missed tech");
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
        for (const auto& hit : practice::search(frames,q))
        {
            const auto name = actionName(hit.action);
            add(int(hit.index),byMove && !name.startsWith("0x") ? name : kind->currentText());
        }
    }
    std::stable_sort(found.begin(),found.end(),[](auto& a,auto& b){return a.index<b.index;});
    for (const auto& entry : found)
    {
        const auto& f = frames[entry.index];
        const auto& g = timeline->games[timeline->gameAt(entry.index)];
        auto* item = new QListWidgetItem(QString("%1    %2\nG%3    %4  vs  %5")
            .arg(timecode(entry.index-g.start),entry.title).arg(f.game)
            .arg(fighter(f.ports[me].character),fighter(f.ports[them].character)),moments);
        item->setData(Qt::UserRole,entry.index);
        timeline->results.push_back({entry.index,QColor("#62e5c1")});
    }
    updating = false;
    count->setText(found.empty() ? "No matching moments" : QString("Moments    %1").arg(found.size()));
    timeline->update();
}

void PracticeDialog::seek(int i)
{
    const auto& frames = archive->frames;
    cursor = std::clamp(i,0,int(frames.size())-1);
    timeline->current = timeline->gameAt(cursor);
    timeline->index = cursor;
    timeline->update();
    game->setCurrentIndex(timeline->current);
    auto& g = timeline->games[timeline->current];
    const auto& f = frames[cursor];
    screen->frame = archive->image(cursor);
    screen->update();
    const auto& p = f.ports[player()];
    const auto& o = f.ports[opponent()];
    headline->setText(QString("%1   %2%      ·      %3   %4%").arg(fighter(p.character)).arg(p.damage)
                      .arg(fighter(o.character)).arg(o.damage));
    stamp->setText(QString("%1  /  %2     ·     Frame %3").arg(timecode(cursor-g.start),
                    timecode(g.end-g.start+1)).arg(f.number+1));
    practiceButton->setEnabled(training || (p.present && p.human && o.present && o.human));
}

void PracticeDialog::pause()
{
    clock->stop();
    transport->setText("Play");
}

void PracticeDialog::toggle()
{
    if (clock->isActive()) return pause();
    if (!archive) return;
    if (cursor==int(archive->frames.size())-1) seek(0);
    fraction = 0;
    elapsed.start();
    clock->start();
    transport->setText("Pause");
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
    d.duration = duration;
    if (!skipCache) archive->resumePoint(d);
    usedCache = bool(d.resume);
    auto* window = qobject_cast<UserInterface::MainWindow*>(parentWidget()->parentWidget());
    const auto rom = window ? window->ResolvePracticeRom({},archive->digest()) : QString();
    if (rom.isEmpty()) return report("The exact ROM used for this recording is missing. Refresh your ROM library.");
    if (!play(archive->inputs,&d)) return report("Wait for the emulator to stop, then try again.");
    window->SetPracticeRom(rom);
    training = true;
    hide();
    parentWidget()->hide();
    window->raise();
    window->activateWindow();
    launch.start();
}

void PracticeDialog::finish()
{
    if (!training) return;
    training = false;
    if (auto* window = qobject_cast<UserInterface::MainWindow*>(parentWidget()->parentWidget()))
        window->SetPracticeRom({});
    practice::cancel();
    stop();
    report({});
    seek(cursor);
    parentWidget()->show();
    show();
    raise();
    activateWindow();
}

void PracticeDialog::poll()
{
    if (!training) return;
    const auto state = practice::status();
    if (state.phase == practice::Phase::Playing && !state.leave)
    {
        if (state.menu<0)
        {
            defense = state.defense;
            duration = state.duration;
        }
        return;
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
