#include "ComboFinder.hpp"
#include "PracticeWorker.hpp"
#include "Utilities/KailleraExport/ComboRoutes.hpp"
#include "Utilities/KailleraExport/ComboWire.hpp"
#include "UserInterface/Dialog/Lobby/LobbyTheme.hpp"
#include "UserInterface/Dialog/Lobby/LobbyWidgets.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QToolTip>
#include <map>

namespace
{
using namespace practice::combo;
using KailleraExport::Combo::Difficulty;
using KailleraExport::Combo::Execution;
namespace Theme = UserInterface::Dialog::LobbyTheme;
using UserInterface::Dialog::LobbyButton;

QString name(Move m)
{
    static const char* names[]{"Any", "Jab", "Dash attack", "Forward tilt", "Up tilt", "Down tilt",
        "Forward smash", "Up smash", "Down smash", "Neutral air", "Forward air", "Back air", "Up air",
        "Down air", "Forward throw", "Back throw", "Up B", "Neutral B", "Down B", "Grab (either throw)",
        "Continue from here", "Current attack"};
    static_assert(std::size(names) == Other+1);
    return QString::fromLatin1(names[m]);
}

QString techName(practice::Tech tech)
{
    switch (tech)
    {
    case practice::Tech::Left: return "Roll left";
    case practice::Tech::Right: return "Roll right";
    case practice::Tech::InPlace: return "In place";
    default: return "Missed tech";
    }
}

QString shortName(Move m)
{
    static const char* labels[]{"", "Jab", "Dash", "F-tilt", "Up tilt", "D-tilt",
        "F-smash", "Up smash", "D-smash", "Nair", "Fair", "Bair", "Uair", "Dair",
        "F-throw", "B-throw"};
    return m <= BThrow ? QString::fromLatin1(labels[m]) : name(m);
}

QString controls(uint32_t pad)
{
    QStringList keys;
    if (pad & A) keys << "A";
    if (pad & B) keys << "B";
    if (pad & C) keys << "C-up";
    if (pad & Z) keys << "Z";
    if (pad & R) keys << "R";
    const int x = int8_t(pad >> 8), y = int8_t(pad);
    if (x) keys << QString(x > 0 ? "Right %1" : "Left %1").arg(std::abs(x));
    if (y) keys << QString(y > 0 ? "Up %1" : "Down %1").arg(std::abs(y));
    return keys.isEmpty() ? "Neutral" : keys.join(" + ");
}

// Leg zero is the common opener. Each subsequent leg runs from one
// tech decision up to the next landing or the end of this movie.
QString moves(const Line& line, size_t leg = 0, bool compact = false)
{
    QStringList list;
    int count = 0;
    for (const auto& h : line.hits)
    {
        if (leg && h.frame <= line.chases[leg-1].frame) continue;
        if (leg < line.chases.size() && h.frame > line.chases[leg].frame) continue;
        const auto label = leg || compact ? shortName(h.move) : name(h.move);
        if (h.newMove || list.isEmpty())
        {
            list << label;
            count = 1;
        }
        else list.back() = label + QString(" ×%1").arg(++count);
    }
    return list.join(leg || compact ? " → " : "  →  ");
}

QString pathName(const Line& line)
{
    QStringList names;
    for (const auto& chase : line.chases) names << techName(chase.choice);
    return names.join(" → ");
}

QLabel* heading(const QString& text)
{
    auto* label = new QLabel(text);
    label->setFont(Theme::pixelFont(12,.5));
    return label;
}

LobbyButton* button(const QString& text,bool primary = false)
{
    auto* b = new LobbyButton(text,primary ? LobbyButton::Kind::Primary : LobbyButton::Kind::Secondary);
    b->setAppChrome(true);
    b->setButtonSize(primary ? LobbyButton::Size::Large : LobbyButton::Size::Small);
    b->setAutoDefault(false);
    return b;
}

QComboBox* choices(const QStringList& options = {})
{
    auto* box = new QComboBox;
    box->setView(new QListView(box));
    box->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    box->setCursor(Qt::PointingHandCursor);
    box->addItems(options);
    return box;
}

QComboBox* movesBox(bool opener)
{
    auto* box = choices();
    if (opener) box->addItem(name(Continue),int(Continue));
    box->addItem(opener ? "Any opener" : "Any",int(Any));
    for (auto move : {Jab,Dash,FTilt,UTilt,DTilt,FSmash,USmash,DSmash,Nair,Fair,Bair,Uair,Dair,
                      Grab,FThrow,BThrow,NeutralB,UpB,DownB})
        box->addItem(name(move),int(move));
    return box;
}

QString level(Difficulty difficulty)
{
    static constexpr const char* names[]{"Easy","Medium","Hard","TAS"};
    static_assert(std::size(names) == int(Difficulty::TAS)+1);
    return QString::fromLatin1(names[int(difficulty)]);
}

QString explain(const Execution& execution)
{
    static constexpr const char* reasons[] = {
        "One-frame stick reversal", "Abrupt stick turn and return", "Fast stick turn",
        "One-frame release during drift", "Rapid taps on the same button", "Attack while drifting",
        "Double-jump cancel", "Double-jump cancel within two frames",
        "Link missed one frame earlier and later", "Repeated quick changes of drift",
        "Tech choice in under 10 frames", "Tech choice in under 15 frames",
        "Only one neighboring timing connected", "Quick vertical stick change into attack",
        "Stronger and weaker stick holds both missed", "Walk straight into attack",
        "Act immediately after landing", "Sensitive to stick strength"
    };
    static_assert(std::size(reasons) == Execution::Count);
    std::vector<std::pair<int,QString>> cues;
    for (int i = 0; i < Execution::Count; ++i)
    {
        const auto& fact = execution.evidence[i];
        if (!fact.count) continue;
        auto reason = QString::fromLatin1(reasons[i]);
        if (fact.count > 1) reason += QString(" ×%1").arg(fact.count);
        cues.emplace_back(fact.frame,reason);
    }
    std::sort(cues.begin(),cues.end());
    QStringList lines;
    for (const auto& [frame,reason] : cues) lines << QString("Frame %1   %2").arg(frame).arg(reason);
    if (lines.isEmpty()) lines << "No demanding stick changes or tight links detected.";
    return lines.join('\n');
}

QString outcome(const Line& line)
{
    if (line.ko) return "KO";
    if (line.recovery == Recovery::Failed) return "Likely KO";
    if (line.distance > 0) return "Offstage";
    return QString("+%1%").arg(line.hits.back().damage);
}

QString finishInfo(const Line& line)
{
    if (line.distance <= 0) return {};
    auto text = QString("\n%1 game units offstage when the opponent can act.").arg(line.distance);
    if (line.recovery == Recovery::Recovered)
        text += "\nThe opponent reached the stage or grabbed the ledge in a recovery test.";
    else if (line.recovery == Recovery::Failed)
    {
        text += line.attempts == 1 ? "\nThe opponent had no jump and lost the stock in the recovery test." :
            QString("\nThe opponent lost the stock in all %1 recovery tests.").arg(line.attempts);
        text += " Other recoveries may work.";
    }
    else if (line.attackerAtRisk) text += "\nYou lost a stock during the recovery test. Your opponent’s return is unknown.";
    else text += "\nRecovery is unconfirmed.";
    return text;
}

struct Item final : QListWidgetItem
{
    Route route;
    std::vector<Execution> execution;
    Difficulty difficulty = Difficulty::Easy;
    KailleraExport::Combo::RouteRank rank;
    bool opener, practical, deferred = false;
    size_t hardest = 0;
    int time, knockouts = 0, order = -1;
    QString key, stats, damage;
    QStringList title;
    Item(Route lines,std::vector<Execution> ratings,bool single,bool practice)
        : route(std::move(lines)), execution(std::move(ratings)), rank(route), opener(single), practical(practice)
    {
        for (size_t i = 0; i < execution.size(); ++i)
            if (execution[i].level() > execution[hardest].level() ||
                (execution[i].level() == execution[hardest].level() && execution[i].effort() > execution[hardest].effort()))
                hardest = i;
        difficulty = execution[hardest].level();
        const auto& l = route.front();
        const auto text = moves(l);
        bool conditional = false;
        if (route.size() == 1)
        {
            stats = QString("%1 hit%2").arg(l.hits.size()).arg(l.hits.size()==1 ? "" : "s");
            if (opener) stats.prepend("Opener only   ·   ");
            if (rank.unconfirmed) stats += "   ·   Return unconfirmed";
            knockouts = l.ko;
            damage = outcome(l);
            if (!l.ko && !l.attackerAtRisk && l.distance > 0) stats += QString("   ·   +%1%").arg(l.hits.back().damage);
            time = l.ko ? l.koFrame : l.hits.back().frame;
        }
        else
        {
            int low = 999, high = 0, offstage = 0, failed = 0;
            size_t depth = 0;
            for (const auto& branch : route)
            {
                depth = std::max(depth,branch.chases.size());
                for (const auto& chase : branch.chases) conditional |= chase.conditional;
                knockouts += branch.ko;
                offstage += branch.distance > 0;
                failed += branch.recovery == Recovery::Failed;
                low = std::min(low,branch.hits.back().damage);
                high = std::max(high,branch.hits.back().damage);
            }
            const int paths = int(route.size());
            stats = depth == 1 ? "Tech chase   ·   All 4 options" :
                    QString("%1 chases   ·   %2 paths").arg(depth).arg(paths);
            if (conditional) stats = depth == 1 ? "Tech chase   ·   4 options if they land" : stats+" if they land";
            if (rank.unconfirmed) stats = (depth == 1 ? QString("Tech chase") : QString("%1 chases").arg(depth))
                                          + "   ·   Return unconfirmed";
            auto count = [paths](int n,const QString& label) {
                return n == paths ? label : QString("%1/%2 %3").arg(n).arg(paths).arg(label);
            };
            if (knockouts) damage = count(knockouts,"KO");
            else if (failed == paths) damage = "Likely KO";
            else if (offstage) damage = count(offstage,"Offstage");
            else damage = low == high ? QString("+%1%").arg(low) : QString("+%1–%2%").arg(low).arg(high);
            time = l.chases.front().frame;
        }
        key = (route.size() == 1 ? "D" : route.size() == 4 ? "T" : "M")+text;
        // Keep the finisher visible even when many rows share an opener.
        // Break only between moves, leaving room for the damage column.
        const QFontMetrics font(Theme::uiFont(13,QFont::DemiBold));
        const int space = 298 - QFontMetrics(Theme::uiFont(14,QFont::Bold)).horizontalAdvance(damage);
        if (text.count("→") < 2 && font.horizontalAdvance(text) <= space) title << text;
        else
        {
            for (const auto& move : moves(l,0,true).split(" → "))
            {
                if (title.isEmpty()) title << move;
                else if (font.horizontalAdvance(title.back()+" → "+move) <= space) title.back() += " → "+move;
                else title << "→ "+move;
            }
        }
        setSizeHint(QSize(0,56+17*int(title.size()-1)));
        QString tip = text+"   "+damage+"\n"+stats+"\n"+level(difficulty);
        if (route.size() > 1) tip += "   ·   "+pathName(route[hardest]);
        else tip += finishInfo(l);
        tip += "\n"+explain(execution[hardest]);
        if (conditional)
            tip += "\nThey can act just before a landing. Coverage assumes they land.";
        setToolTip(tip);
        setData(Qt::AccessibleTextRole,text+"   "+damage+"   "+stats+"   "+level(difficulty));
        setData(Qt::AccessibleDescriptionRole,tip);
    }
    Lesson lesson(int index, Options playback, int slowdown) const
    {
        const auto& line = route[index];
        auto label = moves(line,0,true);
        for (size_t i = 0; i < line.chases.size(); ++i)
            label += "  [" + techName(line.chases[i].choice) + "]  " + moves(line,i+1);
        label += "\n" + outcome(line) + " / " + level(execution[index].level());
        if (line.returnUnconfirmed()) label += " / Return unconfirmed";
        return {line,playback,slowdown,label.replace(" → "," > ").replace("×","x").toStdString()};
    }
    bool operator<(const QListWidgetItem& b) const override
    {
        return order < static_cast<const Item&>(b).order;
    }
    auto recordingScore() const
    {
        return rank.recordingScore(execution[hardest],time,practical);
    }
};

class Delegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p,const QStyleOptionViewItem& o,const QModelIndex& idx) const override
    {
        const auto& t = Theme::tokens();
        const auto* list = static_cast<const QListWidget*>(parent());
        const auto& row = *static_cast<Item*>(list->item(idx.row()));
        const bool chosen = o.state & QStyle::State_Selected;
        p->save();
        const auto box = o.rect.adjusted(0,1,0,-1);
        if (chosen || (o.state & QStyle::State_MouseOver))
            p->fillRect(box,chosen ? t.accentTint : t.raise);
        if (chosen) p->fillRect(box.left(),box.top(),3,box.height(),t.accentInk);
        const auto content = box.adjusted(11,0,-9,0);
        p->setFont(Theme::uiFont(14,QFont::Bold));
        const int margin = p->fontMetrics().horizontalAdvance(row.damage)+10;
        p->setPen(row.knockouts ? t.warn : t.accentInk);
        p->drawText(content.adjusted(0,7,0,0),Qt::AlignRight|Qt::AlignTop,row.damage);
        p->setPen(t.ink);
        p->setFont(Theme::uiFont(13,QFont::DemiBold));
        int top = content.top()+7;
        for (const auto& line : row.title)
        {
            p->drawText(QRect(content.left(),top,content.width()-margin,19),Qt::AlignVCenter,line);
            top += 17;
        }
        p->setFont(Theme::uiFont(12));
        p->setPen(row.route.size()>1 ? t.accentInk : t.ink2);
        const auto footer = content.adjusted(0,content.height()-28,0,-5);
        const auto grade = level(row.difficulty);
        const auto label = Theme::uiFont(12,QFont::DemiBold);
        const int width = QFontMetrics(label).horizontalAdvance(grade);
        const auto stats = footer.adjusted(0,0,-width-6,0);
        p->drawText(stats,Qt::AlignVCenter,p->fontMetrics().elidedText(row.stats,Qt::ElideRight,stats.width()));
        p->setFont(label);
        p->setPen(row.difficulty == Difficulty::TAS ? t.warn : t.ink2);
        p->drawText(footer,Qt::AlignRight|Qt::AlignVCenter,grade);
        p->fillRect(o.rect.left(),o.rect.bottom(),o.rect.width(),1,t.line);
        p->restore();
    }
};

class ComboList final : public QListWidget
{
public:
    ComboList()
    {
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    QModelIndex moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers) override
    {
        // QListView can send Home and End directly to a hidden row.
        // Never start a lesson that the user cannot see in the list.
        if (action == MoveHome || action == MoveEnd)
        {
            const int step = action == MoveHome ? 1 : -1;
            for (int i = step > 0 ? 0 : count()-1; i >= 0 && i < count(); i += step)
                if (!isRowHidden(i)) return model()->index(i,0);
            return {};
        }
        return QListWidget::moveCursor(action,modifiers);
    }
};
}

ComboFinder::ComboFinder()
{
    setObjectName("panel");
    setFixedWidth(377);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(15,14,15,12);
    layout->setSpacing(13);
    auto* header = new QHBoxLayout;
    title = heading("COMBO FINDER");
    title->setProperty("accent",true);
    auto* close = button("Moments");
    close->setIconName("arrow-left-s-line");
    header->addWidget(close);
    header->addStretch();
    header->addWidget(title);
    difficulty = choices({"All levels","Easy only","Up to Medium","Up to Hard","TAS only"});
    difficulty->setAccessibleName("Difficulty");
    difficulty->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);
    difficulty->setMinimumWidth(135);
    difficulty->setToolTip("Estimated for an analog stick. TAS means tool-assisted precision.\n"
                           "Lower the limit to see easier inputs for the same moves.\n"
                           "Tech chases use their hardest branch. Hover over a combo for the reasons.");
    filterLabel = new QLabel("Difficulty");
    filterLabel->setBuddy(difficulty);
    header->addWidget(filterLabel);
    header->addWidget(difficulty);
    filterLabel->hide();
    difficulty->hide();
    layout->addLayout(header);
    connect(close,&QPushButton::clicked,this,[this]{ back(); });

    form = new QWidget;
    auto* formLayout = new QVBoxLayout(form);
    formLayout->setContentsMargins(0,0,0,0);
    formLayout->setSpacing(12);
    auto fields = [](QWidget* parent = nullptr) {
        auto* grid = new QGridLayout(parent);
        grid->setContentsMargins(0,0,0,0);
        grid->setHorizontalSpacing(9);
        grid->setVerticalSpacing(10);
        grid->setColumnMinimumWidth(0,119);
        grid->setColumnStretch(1,1);
        return grid;
    };
    auto field = [](QGridLayout* g, int i, const QString& text, QWidget* control) {
        auto* label = new QLabel(text);
        label->setBuddy(control);
        control->setAccessibleName(text);
        g->addWidget(label,i,0);
        g->addWidget(control,i,1);
    };
    auto* base = fields();
    first = movesBox(true);
    connect(first,&QComboBox::activated,this,[this]{ autoOpener = false; });
    first->setToolTip("Continue an attack or hit already in progress. Any opener tries different starts.");
    multi = choices({"Off","Short (3)","All"});
    multi->setCurrentIndex(1);
    multi->setToolTip("Maximum hits from one use of a move. Off allows one hit. Short allows up to three.");
    direction = choices({"None","Away from attacker","Toward attacker","Left","Right","Up","Down"});
    field(base,0,"Starting move",first);
    field(base,1,"Use multihits",multi);
    field(base,2,"Target DI",direction);
    formLayout->addLayout(base);
    di = new QWidget;
    auto* defense = fields(di);
    after = choices({"First move"});
    for (int i = 1; i <= 9; ++i) after->addItem(QString("After move %1").arg(i));
    strength = new QSpinBox;
    strength->setRange(53,80);
    strength->setValue(80);
    taps = choices({"Max taps"});
    for (int i = 1; i <= 12; ++i) taps->addItem(QString::number(i));
    taps->setCurrentIndex(1);
    field(defense,0,"Start DI",after);
    field(defense,1,"Stick strength",strength);
    field(defense,2,"Taps per hit",taps);
    di->hide();
    connect(direction,&QComboBox::currentIndexChanged,this,[this](int i){ di->setVisible(i>0); });
    formLayout->addWidget(di);

    goalsToggle = button("Route goals  +");
    goalsToggle->setCheckable(true);
    formLayout->addWidget(goalsToggle);
    goals = new QWidget;
    auto* goalGrid = fields(goals);
    second = movesBox(false);
    finish = movesBox(false);
    field(goalGrid,0,"Second move",second);
    field(goalGrid,1,"Finish with",finish);
    goals->hide();
    connect(goalsToggle,&QPushButton::toggled,this,[this](bool on){
        goals->setVisible(on);
        goalsToggle->setText(on ? "Route goals  −" :
            (second->currentIndex() || finish->currentIndex()) ? "Route goals  ·  Active  +" : "Route goals  +");
    });
    formLayout->addWidget(goals);
    auto* tech = fields();
    reaction = new QSpinBox;
    reaction->setRange(0,60);
    reaction->setValue(18);
    reaction->setSuffix(" frames");
    reaction->setToolTip("All four responses must use the same attacker inputs for this long after landing. Zero assumes an immediate read.");
    field(tech,0,"Tech reaction",reaction);
    formLayout->addLayout(tech);
    auto* explanation = new QLabel("A tech chase is included only when you can cover both rolls, a tech in place and a miss.");
    explanation->setWordWrap(true);
    explanation->setFont(Theme::uiFont(12));
    formLayout->addWidget(explanation);
    formLayout->addStretch();
    auto* run = button("Find combos",true);
    run->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    connect(run,&QPushButton::clicked,this,[this]{ find(); });
    formLayout->addWidget(run);
    layout->addWidget(form,1);

    results = new QWidget;
    auto* found = new QVBoxLayout(results);
    found->setContentsMargins(0,0,0,0);
    found->setSpacing(8);
    auto* controls = new QHBoxLayout;
    auto* settings = button("Edit search");
    summary = heading("COMBOS");
    cancel = button("Stop");
    controls->addWidget(summary);
    controls->addStretch();
    controls->addWidget(cancel);
    controls->addWidget(settings);
    found->addLayout(controls);
    progress = new QLabel;
    progress->setFont(Theme::uiFont(12));
    progress->setWordWrap(true);
    found->addWidget(progress);
    empty = new QLabel;
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setMargin(15);
    found->addWidget(empty,1);
    routes = new ComboList;
    routes->setAccessibleName("Combos");
    routes->setItemDelegate(new Delegate(routes));
    found->addWidget(routes,1);
    detail = heading({});
    detail->setProperty("accent",true);
    steps = button("Inputs");
    steps->setCheckable(true);
    steps->setToolTip("Jump to the frame of each stick or button change.");
    previousChase = button("‹ Back");
    previousChase->setToolTip("Return to the previous tech choice.");
    auto* subhead = new QHBoxLayout;
    subhead->addWidget(previousChase);
    subhead->addWidget(detail);
    subhead->addStretch();
    subhead->addWidget(steps);
    found->addLayout(subhead);
    links = new ComboList;
    links->setWordWrap(true);
    links->setTextElideMode(Qt::ElideNone);
    links->setAccessibleName("Combo details");
    found->addWidget(links);
    results->hide();
    layout->addWidget(results,1);

    connect(cancel,&QPushButton::clicked,this,&ComboFinder::stop);
    connect(settings,&QPushButton::clicked,this,[this]{ reset(); edit(); });
    connect(routes,&QListWidget::currentItemChanged,this,[this](QListWidgetItem* item) {
        if (!item) return;
        used = true;
        // Leave the current movie alone while it's in use. Once the
        // user moves on, let a better or easier recording take its row.
        filter();
        select(false);
    });
    connect(previousChase,&QPushButton::clicked,this,[this] {
        if (depth) --depth;
        details();
    });
    connect(steps,&QPushButton::clicked,this,[this] {
        used = true;
        details();
    });
    connect(routes,&QListWidget::itemClicked,this,[this](QListWidgetItem*) {
        used = true;
        showBranch(branch,true);
    });
    connect(links,&QListWidget::itemClicked,this,[this](QListWidgetItem* item) {
        used = true;
        const auto* selection = static_cast<Item*>(routes->currentItem());
        if (!selection) return;
        if (selection->route.size()==1 || steps->isChecked()) jump(item->data(Qt::UserRole).toInt());
        else
        {
            branch = item->data(Qt::UserRole).toInt();
            if (depth+1 < selection->route[branch].chases.size())
            {
                ++depth;
                details();
            }
            showBranch(branch,true);
        }
    });
    connect(difficulty,&QComboBox::currentIndexChanged,this,[this] {
        if (!results->isHidden()) filter();
    });
    for (auto& search : searches)
    {
        auto& worker = search.worker;
        connect(&worker,&QProcess::readyReadStandardOutput,this,[this,&search]{ read(search); });
        connect(&worker,&QProcess::errorOccurred,this,[this,&search](auto e) {
            if (e == QProcess::FailedToStart) finished(search,search.worker.errorString());
        });
        connect(&worker,&QProcess::finished,this,[this,&search](int code,QProcess::ExitStatus exit) {
            read(search);
            const auto log = QString::fromUtf8(search.worker.readAllStandardError());
            const auto marker = QStringLiteral("Replay export failed: ");
            const int at = log.lastIndexOf(marker);
            QString error;
            if (!stopped && (code || exit != QProcess::NormalExit))
                error = at >= 0 ? log.mid(at+marker.size()).trimmed() : "The combo search stopped unexpectedly.";
            finished(search,error);
        });
    }
}

ComboFinder::~ComboFinder()
{
    for (auto& search : searches) search.worker.disconnect(this);
    stop();
}

void ComboFinder::suggest(const practice::Frame& frame, int player, int opponent)
{
    if (!autoOpener) return;
    const auto a = frame.ports[player].action;
    const auto& d = frame.ports[opponent];
    const bool ongoing = action(a) != Other || a >= 0xdc || (stunned(d.action) && d.stun) || captured(d.action);
    first->setCurrentIndex(ongoing ? 0 : 1);
}

void ComboFinder::stop()
{
    if (searches[0].active || searches[1].active) stopped = true;
    for (auto& search : searches)
        if (search.worker.state() != QProcess::NotRunning) search.worker.kill();
    for (auto& search : searches)
        if (search.worker.state() != QProcess::NotRunning) search.worker.waitForFinished(1500);
}

void ComboFinder::reset(bool opening)
{
    stop();
    results->hide();
    filterLabel->hide();
    difficulty->hide();
    title->show();
    form->show();
    routes->clear();
    links->clear();
    if (opening) autoOpener = true;
}

void ComboFinder::start(const QString& path, const QString& rom, int published, int record, int player, int opponent)
{
    reset();
    form->hide();
    title->hide();
    filterLabel->show();
    difficulty->show();
    results->show();
    detail->hide();
    previousChase->hide();
    steps->hide();
    steps->setChecked(false);
    links->hide();
    routes->hide();
    cancel->show();
    empty->setText("Checking controller inputs from this frame…");
    empty->show();
    options.first = Move(first->currentData().toInt());
    options.second = Move(second->currentData().toInt());
    options.finish = Move(finish->currentData().toInt());
    options.limit = multi->currentIndex()==0 ? 1 : multi->currentIndex()==1 ? 3 : 0;
    options.direction = direction->currentIndex()-1;
    options.after = after->currentIndex();
    options.strength = strength->value();
    options.taps = taps->currentIndex();
    options.reaction = reaction->value();
    used = stopped = false;
    visible = 0;
    failure.clear();
    for (auto& search : searches)
    {
        search.tried = search.projected = search.checks = search.frames = 0;
        search.active = true;
        search.chasing = false;
    }
    status();

    // Each core gets its own prefix cache, beam and verification budget.
    // Results can be filtered immediately without restarting either pass.
    auto request = KailleraExport::Combo::request(record,player,opponent,options);
    if (published) request.insert("published",published);
    for (auto& search : searches)
    {
        auto& worker = search.worker;
        configurePracticeWorker(worker, published > 0);
        request.insert("practical",&search == &searches.back());
        const auto json = QJsonDocument(request).toJson(QJsonDocument::Compact);
        worker.start(QCoreApplication::applicationFilePath(),{"--combo-search",QString::fromUtf8(json),
                     "--export-krec",path,"--export-rom",rom});
    }
}

void ComboFinder::read(Search& search)
{
    auto& worker = search.worker;
    while (worker.canReadLine())
    {
        const auto row = worker.readLine();
        const auto json = QJsonDocument::fromJson(row.mid(row.indexOf(' ')+1)).object();
        if (row.startsWith("SEARCH "))
        {
            search.tried = json["trials"].toInt();
            search.frames = json["frames"].toInt();
            search.projected = json["projected"].toInt();
            search.checks = json["checks"].toInt();
            search.chasing = json["chasing"].toBool();
            status();
        }
        else if (row.startsWith("COMBO ") || row.startsWith("OPENER "))
        {
            const auto lines = json["branches"].toArray();
            if (lines.isEmpty() || lines.size() > maxLength) continue;
            Route route(lines.size());
            std::vector<Execution> ratings(lines.size());
            bool valid = true;
            for (int i = 0; i < lines.size(); ++i)
                valid &= KailleraExport::Combo::decode(lines[i].toObject(),route[i],ratings[i]);
            if (valid && KailleraExport::Combo::coverage(route,options.reaction))
                add(std::move(route),std::move(ratings),row.startsWith("OPENER "),&search == &searches.back());
        }
    }
}

QString ComboFinder::counts() const
{
    return QString("%L1 screened   ·   %L2 in-game")
        .arg(searches[0].projected+searches[1].projected).arg(searches[0].tried+searches[1].tried);
}

void ComboFinder::status()
{
    const bool running = searches[0].active || searches[1].active;
    const bool chasing = std::all_of(searches.begin(),searches.end(),[](const auto& s) { return !s.active || s.chasing; });
    cancel->setVisible(running);
    summary->setText(QString("COMBOS   %1").arg(visible));
    progress->setToolTip(QString("Screened counts attack timings across both searches. In-game counts controller sequences "
                         "tested by the emulator.\n%L1 timing and stick checks. Each result passes a replay check.")
                         .arg(searches[0].checks+searches[1].checks));
    const auto state = running ? (chasing ? "Tech chases" : "Searching") : stopped ? "Stopped" : "Complete";
    progress->setText(running && !(searches[0].tried+searches[1].tried) ? "Restoring the replay…" :
                      QString("%1   ·   %2").arg(state,counts()));
    if (!running && !failure.isEmpty()) progress->setText(failure);
    else if (!running && visible && routes->currentItem() && static_cast<Item*>(routes->currentItem())->opener)
    {
        summary->setText("OPENER");
        progress->setText("No linked follow-up found. You can still practice this opener.");
    }
    if (!visible)
    {
        if (routes->count()) empty->setText(running ?
            "Looking for combos at this difficulty…\nChoose All levels to see the other results." :
            "No combos at this difficulty.\nChoose All levels to see the other results.");
        else if (running) empty->setText("Checking controller inputs from this frame…");
        else empty->setText(stopped ? "Edit the search to try again." :
            "No matching combo found. Try a different opener, a nearby frame or fewer route goals.");
    }
}

void ComboFinder::finished(Search& search,const QString& error)
{
    search.active = false;
    if (!error.isEmpty()) failure = error;
    status();
}

void ComboFinder::add(Route route,std::vector<Execution> execution,bool opener,bool practical)
{
    const QSignalBlocker block(routes);
    auto* item = new Item(std::move(route),std::move(execution),opener,practical);
    for (int i = 0; i < routes->count(); ++i)
    {
        auto* old = static_cast<Item*>(routes->item(i));
        if (old->key != item->key || old->difficulty != item->difficulty || old->opener != opener) continue;
        // A risky KO and a safe launch with the same moves can trade
        // places when a different KO enters or leaves the filter.
        if (old->rank.unconfirmed != item->rank.unconfirmed || old->rank.allKO() != item->rank.allKO()) continue;
        if (old->recordingScore() >= item->recordingScore())
        {
            delete item;
            return;
        }
        if (used && old == routes->currentItem()) continue;
        if (old == routes->currentItem()) routes->setCurrentItem(nullptr);
        delete routes->takeItem(i);
        break;
    }
    routes->addItem(item);
    filter();
}

void ComboFinder::filter()
{
    const QSignalBlocker block(routes);
    const int mode = difficulty->currentIndex();
    bool onlyOpeners = true;
    for (int i = 0; i < routes->count(); ++i)
        if (!static_cast<Item*>(routes->item(i))->opener) onlyOpeners = false;
    const auto eligible = [&](const Item& item) {
        if (item.opener && !onlyOpeners) return false;
        return !mode || (mode == 4 ? item.difficulty == Difficulty::TAS : int(item.difficulty) < mode);
    };
    // Retain alternatives across levels. In each view show one best
    // version per move string, keeping a lesson in use under the cursor.
    auto* current = static_cast<Item*>(routes->currentItem());
    auto* pinned = used && current && eligible(*current) ? current : nullptr;
    const auto visibleCandidate = [&](const Item* row) {
        return eligible(*row) && (!pinned || pinned == row || pinned->key != row->key);
    };
    // Keep an unconfirmed KO at the top only if the current view
    // offers no KO with a demonstrated return on every response.
    bool safeKO = false;
    for (int i = 0; i < routes->count() && !safeKO; ++i)
    {
        const auto* row = static_cast<Item*>(routes->item(i));
        safeKO = row->rank.allKO() && !row->rank.unconfirmed && visibleCandidate(row);
    }
    // Choose one recording before comparing different move sequences.
    // This also resolves a tie left over after the user unpins a demo.
    std::map<QString,Item*> byMoves;
    for (int i = 0; i < routes->count(); ++i)
    {
        auto* row = static_cast<Item*>(routes->item(i));
        row->order = routes->count();
        row->deferred = row->rank.defer(safeKO);
        if (!visibleCandidate(row)) continue;
        auto& best = byMoves[row->key];
        if (!best || (row->deferred != best->deferred ? !row->deferred :
                      row->recordingScore() > best->recordingScore()))
            best = row;
    }
    std::vector<Item*> resultsByQuality;
    for (const auto& entry : byMoves) resultsByQuality.push_back(entry.second);
    std::sort(resultsByQuality.begin(),resultsByQuality.end(),[](const Item* a,const Item* b){
        if (a->deferred != b->deferred) return !a->deferred;
        const auto left = a->rank.priority(a->difficulty), right = b->rank.priority(b->difficulty);
        if (left != right) return left > right;
        if (a->time != b->time) return a->time < b->time;
        return a->key < b->key;
    });
    // Apply variety after merging the two workers and filtering difficulty.
    // Keep the other finishes around in case the filter or selection changes.
    std::vector<KailleraExport::Combo::RouteChoice> choices;
    size_t keep = resultsByQuality.size();
    for (auto* row : resultsByQuality)
    {
        if (row == pinned) keep = choices.size();
        choices.emplace_back(row->route,row->rank,row->difficulty,row->deferred);
    }
    const auto order = KailleraExport::Combo::variedOrder(choices,options.fixedPrefix(),keep);
    for (size_t i = 0; i < order.size(); ++i) resultsByQuality[order[i]]->order = int(i);
    routes->sortItems(Qt::AscendingOrder);
    Item* best = nullptr;
    Item* alternative = nullptr;
    visible = 0;
    for (int i = 0; i < routes->count(); ++i)
    {
        auto* row = static_cast<Item*>(routes->item(i));
        const bool show = row->order < int(order.size());
        if (row->isHidden() == show)
        {
            row->setFlags(show ? Qt::ItemIsSelectable|Qt::ItemIsEnabled : Qt::NoItemFlags);
            row->setHidden(!show);
        }
        if (!show) continue;
        if (!best) best = row;
        if (used && current && row->key == current->key) alternative = row;
        ++visible;
    }
    routes->setVisible(best != nullptr);
    empty->setVisible(!best);
    if (!pinned && current != best)
    {
        // Lowering the limit while studying a move sequence should
        // switch to its easier inputs if such a version exists.
        used = alternative != nullptr;
        if (alternative) best = alternative;
        routes->setCurrentItem(best);
        if (best)
        {
            if (alternative) routes->scrollToItem(alternative);
            else routes->scrollToTop();
            select(false);
        }
        else
        {
            steps->hide();
            previousChase->hide();
            detail->hide();
            links->hide();
            links->clear();
            clearSelection();
        }
    }
    status();
}

void ComboFinder::select(bool play)
{
    branch = 0;
    depth = 0;
    steps->setChecked(false);
    details();
    showBranch(0,play);
}

void ComboFinder::details()
{
    const auto* selection = static_cast<Item*>(routes->currentItem());
    if (!selection) return;
    const auto& route = selection->route;
    const auto& line = route.at(branch);
    const bool chase = route.size() > 1;
    previousChase->setVisible(depth && !steps->isChecked());
    links->clear();
    steps->setText(!steps->isChecked() ? "Inputs" : chase ? "Coverage" : "Hits");
    int height = 4;
    auto link = [&](const QString& text,int at) {
        auto* item = new QListWidgetItem("  "+text,links);
        const int h = std::max(31,links->fontMetrics().boundingRect(QRect(0,0,300,500),
            Qt::TextWordWrap,item->text()).height()+10);
        item->setSizeHint(QSize(0,h));
        height += h;
        item->setData(Qt::UserRole,at);
        item->setToolTip(text);
    };
    if (steps->isChecked())
    {
        detail->setText(chase ? "INPUTS   ·   "+techName(line.chases.back().choice).toUpper() : "YOUR INPUTS");
        detail->setToolTip(pathName(line));
        // The word at index i drives the transition from frame i to i+1.
        // Consecutive identical inputs form a hold, including releases.
        for (int i = 0, end; i < int(line.inputs.size()); i = end)
        {
            const auto word = line.inputs[i].player;
            end = i+1;
            while (end < int(line.inputs.size()) && line.inputs[end].player == word) ++end;
            const auto range = end==i+1 ? QString("Frame %1").arg(end)
                                        : QString("Frames %1–%2").arg(i+1).arg(end);
            link(range+"     "+controls(word),i+1);
        }
    }
    else if (!chase)
    {
        detail->setText("JUMP TO HIT");
        detail->setToolTip({});
        int damage = 0;
        for (const auto& h : line.hits)
        {
            const auto label = h.frame == 0 ? "Already connected" : QString("+%1%").arg(h.damage-damage);
            link(name(h.move)+"     "+label,h.frame);
            damage = h.damage;
        }
        if (line.ko) link("KO",line.koFrame);
    }
    else
    {
        // Show just the four responses at the current fork. Selecting a
        // response with another landing opens its next set of choices.
        const auto& event = line.chases[depth];
        if (depth) previousChase->setText("‹ "+techName(line.chases[depth-1].choice));
        const auto title = depth ? QString("CHASE %1").arg(depth+1) : QString("COVERAGE");
        detail->setText(event.decision ? title+QString("   ·   FRAME %1").arg(event.decision) :
                        title+(depth ? "   ·   SHARED" : "   ·   SHARED INPUTS"));
        detail->setToolTip(pathName(line));
        auto sameFork = [&](const Line& other) {
            for (size_t i = 0; i < depth; ++i)
                if (line.response(i) != other.response(i)) return false;
            return true;
        };
        int first = branch;
        while (first > 0 && sameFork(route[first-1])) --first;
        for (int i = first; i < int(route.size()) && sameFork(route[i]);)
        {
            const auto& response = route[i];
            const auto& rating = selection->execution[i];
            const auto choice = response.response(depth);
            const bool more = depth+1 < response.chases.size();
            const auto punish = moves(response,depth+1);
            const auto result = outcome(response) + (response.returnUnconfirmed() ? ", return unconfirmed" : "");
            const auto text = more ? QString("%1   ·   %2 → %3   ›").arg(techName(choice),punish,
                response.chases[depth+1].conditional ? "Chase if they land" : "Tech chase") :
                QString("%1  %2   ·   %3   ·   %4").arg(techName(choice),result,level(rating.level()),punish);
            link(text,i);
            auto* item = links->item(links->count()-1);
            if (!more) item->setToolTip(text+finishInfo(response)+"\n"+explain(rating));
            else item->setToolTip(text+"\nSelect to see all four responses to the next landing.");
            int end = i+1;
            while (end < int(route.size()) && sameFork(route[end]) && route[end].response(depth) == choice) ++end;
            if (i <= branch && branch < end) links->setCurrentItem(item);
            i = end;
        }
    }
    detail->show();
    steps->show();
    links->setFixedHeight(std::min(190,height));
    links->show();
    if (steps->isChecked()) setFrame(playhead);
}

void ComboFinder::setFrame(int frame)
{
    playhead = frame;
    if (!steps->isChecked() || !links->count()) return;
    // Each row starts on the first frame affected by the input. Track
    // holds and releases as well as single-frame presses. Coverage has
    // its own selection, independent of the playback position.
    int row = links->currentRow();
    auto start = [this](int i){ return links->item(i)->data(Qt::UserRole).toInt(); };
    while (row >= 0 && start(row) > frame) --row;
    while (row+1 < links->count() && start(row+1) <= frame) ++row;
    if (row == links->currentRow()) return;
    links->setCurrentRow(row);
    if (row >= 0) links->scrollToItem(links->item(row));
}

QJsonObject ComboFinder::debugInfo(int record,int player,int opponent) const
{
    // Capture the request that ran, not defaults or settings from a
    // different search. Keep the visible order even for a stopped search.
    auto request = KailleraExport::Combo::request(record,player,opponent,options);
    QJsonArray workers, rows, branches;
    for (const auto& search : searches)
        workers.append(QJsonObject{{"practical",&search == &searches.back()},{"running",search.active},
            {"trials",search.tried},{"projected",search.projected},{"checks",search.checks},
            {"frames",search.frames},{"chasing",search.chasing}});
    int selected = -1;
    for (int i = 0; i < routes->count(); ++i)
    {
        const auto* item = static_cast<Item*>(routes->item(i));
        if (item->isHidden()) continue;
        if (item == routes->currentItem())
        {
            selected = int(rows.size());
            request["practical"] = item->practical;
            for (int k = 0; k < int(item->route.size()); ++k)
            {
                auto json = KailleraExport::Combo::encode(item->route[k],item->execution[k]);
                json["description"] = QString::fromStdString(item->lesson(k,options,1).description);
                json["difficultyReasons"] = explain(item->execution[k]);
                QJsonArray decisions;
                for (const auto& chase : item->route[k].chases) decisions.append(chase.decision);
                json["decisions"] = decisions;
                branches.append(json);
            }
        }
        rows.append(item->data(Qt::AccessibleTextRole).toString());
    }
    return {{"request",request},{"workers",workers},{"stopped",stopped},{"failed",!failure.isEmpty()},
            {"filter",difficulty->currentText()},{"results",rows},{"selectedRow",selected},
            {"selectedBranch",selected < 0 ? -1 : branch},{"branches",branches}};
}

// Snapshot only the visible, sorted results when practice starts. Each
// tech response has its own inputs and can be rehearsed independently.
void ComboFinder::setLessons(practice::Drill& drill, int slowdown) const
{
    for (int row = 0; row < routes->count(); ++row)
    {
        const auto* item = static_cast<Item*>(routes->item(row));
        if (item->isHidden()) continue;
        for (int i = 0; i < int(item->route.size()); ++i)
        {
            if (item == routes->currentItem() && branch == i)
                drill.selected = int(drill.lessons.size());
            drill.lessons.push_back(std::make_shared<Lesson>(item->lesson(i,options,slowdown)));
        }
    }
}

void ComboFinder::restoreLesson(const Lesson& clip)
{
    const QSignalBlocker block(routes);
    for (int row = 0; row < routes->count(); ++row)
    {
        const auto* item = static_cast<Item*>(routes->item(row));
        if (item->isHidden()) continue;
        for (int i = 0; i < int(item->route.size()); ++i)
        {
            if (item->route[i].inputs != clip.line.inputs) continue;
            if (item == routes->currentItem() && branch == i) return;
            routes->setCurrentRow(row);
            used = true;
            filter();
            routes->scrollToItem(item);
            branch = i;
            depth = clip.line.chases.empty() ? 0 : clip.line.chases.size()-1;
            steps->setChecked(false);
            details();
            showBranch(i,false);
            return;
        }
    }
}

void ComboFinder::showBranch(int i, bool play)
{
    const auto* selection = static_cast<Item*>(routes->currentItem());
    if (!selection || i<0 || i>=int(selection->route.size())) return;
    branch = i;
    showRoute(selection->lesson(i,options,1),play);
}

ComboTrack::ComboTrack()
{
    setFixedHeight(91);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setAccessibleName("Combo timeline and inputs");
}

int ComboTrack::frameAt(int x) const
{
    if (!lesson) return 0;
    const auto& line = lesson->line;
    const int length = int(line.inputs.size());
    const auto at = std::clamp(double(x-7)/(width()-14),0.,1.) * length;
    for (const auto& h : line.hits)
        if (std::abs(h.frame-at)*(width()-14) < 5*length) return h.frame;
    return qRound(at);
}

void ComboTrack::mousePressEvent(QMouseEvent* e)
{
    if (lesson && e->pos().y() < 39) jump(frameAt(e->pos().x()));
}

void ComboTrack::mouseMoveEvent(QMouseEvent* e)
{
    if (!lesson) return;
    setCursor(e->pos().y() < 39 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (e->buttons() & Qt::LeftButton) return jump(frameAt(e->pos().x()));
    if (e->pos().y() >= 39) return;
    const auto at = frameAt(e->pos().x());
    QString text = QString("Frame %1").arg(at);
    for (const auto& h : lesson->line.hits) if (h.frame == at) text += "   "+name(h.move);
    QToolTip::showText(e->globalPosition().toPoint(),text,this);
}

QString ComboTrack::description() const
{
    if (!lesson) return {};
    const auto& line = lesson->line;
    for (const auto& chase : line.chases)
    {
        if (index < chase.frame || (chase.decision && index >= chase.decision)) continue;
        if (!chase.decision && index > chase.frame) continue;
        return techName(chase.choice) + (chase.decision ? QString("   ·   React on frame %1").arg(chase.decision)
                                                       : QString("   ·   Shared inputs"));
    }
    for (const auto& hit : line.hits)
        if (hit.frame >= index)
            return hit.frame == index ? name(hit.move) : "Next   ·   "+name(hit.move);
    if (line.ko) return index >= line.koFrame ? "KO" : "Next   ·   KO";
    return QString("%1   ·   +%2%").arg(name(line.hits.back().move)).arg(line.hits.back().damage);
}

void ComboTrack::paintEvent(QPaintEvent*)
{
    if (!lesson) return;
    QPainter paint(this);
    paint.setRenderHint(QPainter::Antialiasing);
    const auto& t = Theme::tokens();
    const auto& line = lesson->line;
    const int length = int(line.inputs.size());
    auto x = [&](int at){ return 7+qRound(double(at)*(width()-14)/length); };
    paint.setPen(Qt::NoPen);
    paint.setBrush(t.line2);
    paint.drawRoundedRect(QRect(7,15,width()-14,5),2,2);
    paint.setBrush(t.accentInk);
    paint.drawRoundedRect(QRect(7,15,x(index)-7,5),2,2);
    for (const auto& chase : line.chases)
    {
        const int a = x(chase.frame), b = x(chase.decision ? std::min(length,chase.decision-1) : chase.frame);
        paint.fillRect(QRect(a,10,std::max(3,b-a),15),t.warnTint);
        paint.fillRect(QRect(a,16,std::max(3,b-a),3),t.warn);
    }
    for (const auto& h : line.hits)
    {
        paint.setBrush(t.accentInk);
        paint.drawEllipse(QPoint(x(h.frame),17),5,5);
    }
    paint.setBrush(t.ink);
    paint.drawRoundedRect(QRect(x(index)-1,4,3,27),1,1);
    paint.drawEllipse(QPoint(x(index),17),6,6);
    const auto pads = index > 0 ? line.inputs[index-1] : Pads{};
    auto drawPad = [&](int left, int w, const QString& who, uint32_t pad, QColor color) {
        paint.setPen(Qt::NoPen);
        paint.setBrush(t.panel);
        paint.drawRoundedRect(QRect(left,36,w,54),8,8);
        paint.setFont(Theme::uiFont(11,QFont::Bold));
        paint.setPen(color);
        paint.drawText(QRect(left+10,42,85,18),Qt::AlignVCenter,who);
        const int dx = int8_t(pad>>8), dy = int8_t(pad);
        paint.setPen(t.ink2);
        paint.drawText(QRect(left+10,63,85,16),Qt::AlignVCenter,QString("X %1  Y %2").arg(dx).arg(dy));
        const int ax = left+std::min(106,w/3);
        paint.setPen(QPen(t.line2,1.5));
        paint.setBrush(t.well);
        paint.drawEllipse(QPoint(ax,63),18,18);
        const QPoint tip(ax+std::clamp(dx,-80,80)*14/80,63-std::clamp(dy,-80,80)*14/80);
        paint.setPen(QPen(color,2));
        paint.drawLine(QPoint(ax,63),tip);
        paint.setBrush(color);
        paint.drawEllipse(tip,4,4);
        const char* keys[]{"A","B","C","Z","R"};
        const uint32_t masks[]{A,B,0x000f0000,Z,R};
        const int gap = std::min(37,(left+w-ax-31)/5);
        for (int i = 0; i < 5; ++i)
        {
            const auto center = QPoint(left+w-10-(4-i)*gap-gap/2,63);
            const bool on = pad & masks[i];
            paint.setPen(Qt::NoPen);
            paint.setBrush(on ? color : t.panel2);
            paint.drawEllipse(center,gap/2-2,gap/2-2);
            paint.setPen(on ? t.panel : t.ink2);
            paint.drawText(QRect(center.x()-9,53,18,20),Qt::AlignCenter,keys[i]);
        }
    };
    const int half = (width()-10)/2;
    drawPad(0,half,"YOU",pads.player,t.accentInk);
    drawPad(half+10,half,"TARGET",pads.opponent,t.port2);
}
