#include "ComboFinder.hpp"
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

namespace
{
using namespace practice::combo;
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

QString moves(const Line& line, bool suffix = false, bool compact = false)
{
    QStringList list;
    int count = 0;
    for (const auto& h : line.hits)
    {
        if (line.techFrame >= 0 && ((h.frame > line.techFrame) != suffix)) continue;
        const auto label = suffix || compact ? shortName(h.move) : name(h.move);
        if (h.newMove || list.isEmpty())
        {
            list << label;
            count = 1;
        }
        else list.back() = label + QString(" ×%1").arg(++count);
    }
    return list.join(suffix || compact ? " → " : "  →  ");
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

struct Item final : QListWidgetItem
{
    Route route;
    bool opener;
    int score;
    QString key, stats, damage;
    QStringList title;
    Item(Route lines,bool single) : route(std::move(lines)), opener(single)
    {
        const auto& l = route.front();
        const auto text = moves(l);
        const int percent = l.hits.back().damage;
        if (route.size() == 1)
        {
            stats = QString("%1 hit%2   ·   F%3").arg(l.hits.size()).arg(l.hits.size()==1 ? "" : "s").arg(l.hits.front().frame);
            if (l.hits.size() > 1) stats += QString("–%1").arg(l.hits.back().frame);
            if (opener) stats.prepend("Opener only   ·   ");
            if (l.ko)
            {
                if (l.returned) stats.prepend(QString("KO F%1   ·   ").arg(l.koFrame));
                else stats = QString("KO F%1   ·   Return unconfirmed").arg(l.koFrame);
            }
            damage = QString("+%1%").arg(percent);
            score = l.score();
        }
        else
        {
            int low = 999, high = 0;
            for (const auto& branch : route)
            {
                low = std::min(low,branch.hits.back().damage);
                high = std::max(high,branch.hits.back().damage);
            }
            stats = l.conditional ? "Tech chase   ·   4 options if they land" : "Tech chase   ·   All 4 options";
            damage = low == high ? QString("+%1%").arg(low) : QString("+%1–%2%").arg(low).arg(high);
            score = low*1000+high-l.techFrame;
        }
        key = QString::number(route.size())+text;
        // Keep the finisher visible even when many rows share an opener.
        // Break only between moves, leaving room for the damage column.
        const QFontMetrics font(Theme::uiFont(13,QFont::DemiBold));
        const int space = 298 - QFontMetrics(Theme::uiFont(14,QFont::Bold)).horizontalAdvance(damage);
        if (text.count("→") < 2 && font.horizontalAdvance(text) <= space) title << text;
        else
        {
            for (const auto& move : moves(l,false,true).split(" → "))
            {
                if (title.isEmpty()) title << move;
                else if (font.horizontalAdvance(title.back()+" → "+move) <= space) title.back() += " → "+move;
                else title << "→ "+move;
            }
        }
        setSizeHint(QSize(0,56+17*int(title.size()-1)));
        setToolTip(text+"   "+damage+"\n"+stats);
        if (l.conditional)
            setToolTip(toolTip()+"\nThey can act just before landing. Coverage assumes they land.");
        setData(Qt::AccessibleTextRole,text+"   "+damage+"   "+stats);
    }
    bool operator<(const QListWidgetItem& b) const override
    {
        return score < static_cast<const Item&>(b).score;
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
        p->setPen(t.accentInk);
        p->drawText(content,Qt::AlignRight|Qt::AlignVCenter,row.damage);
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
        p->drawText(content.adjusted(0,content.height()-28,0,-5),Qt::AlignVCenter,row.stats);
        p->fillRect(o.rect.left(),o.rect.bottom(),o.rect.width(),1,t.line);
        p->restore();
    }
};

QListWidget* list()
{
    auto* l = new QListWidget;
    l->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    l->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    l->setMouseTracking(true);
    l->setCursor(Qt::PointingHandCursor);
    return l;
}
}

ComboFinder::ComboFinder()
{
    setObjectName("panel");
    setFixedWidth(377);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(15,14,15,12);
    layout->setSpacing(13);
    auto* header = new QHBoxLayout;
    auto* title = heading("COMBO FINDER");
    title->setProperty("accent",true);
    auto* close = button("Moments");
    close->setIconName("arrow-left-s-line");
    header->addWidget(close);
    header->addStretch();
    header->addWidget(title);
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
    progress->setToolTip("Screened counts projected attack timings. In-game counts controller sequences "
                         "tested by the emulator. Each result also passes a replay check.");
    found->addWidget(progress);
    empty = new QLabel;
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setMargin(15);
    found->addWidget(empty,1);
    routes = list();
    routes->setAccessibleName("Combos");
    routes->setItemDelegate(new Delegate(routes));
    found->addWidget(routes,1);
    detail = heading({});
    detail->setProperty("accent",true);
    steps = button("Inputs");
    steps->setCheckable(true);
    steps->setToolTip("Jump to the frame of each stick or button change.");
    auto* subhead = new QHBoxLayout;
    subhead->addWidget(detail);
    subhead->addStretch();
    subhead->addWidget(steps);
    found->addLayout(subhead);
    links = list();
    links->setWordWrap(true);
    links->setTextElideMode(Qt::ElideNone);
    links->setAccessibleName("Combo details");
    found->addWidget(links);
    results->hide();
    layout->addWidget(results,1);

    connect(cancel,&QPushButton::clicked,this,&ComboFinder::stop);
    connect(settings,&QPushButton::clicked,this,[this]{ reset(); edit(); });
    connect(routes,&QListWidget::currentItemChanged,this,[this](QListWidgetItem* item) {
        if (item) { used = true; select(false); }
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
        else showBranch(links->row(item),true);
    });
    connect(&worker,&QProcess::readyReadStandardOutput,this,&ComboFinder::read);
    connect(&worker,&QProcess::errorOccurred,this,[this](auto e) {
        if (e == QProcess::FailedToStart) finished(worker.errorString());
    });
    connect(&worker,&QProcess::finished,this,[this](int code,QProcess::ExitStatus exit) {
        read();
        const auto log = QString::fromUtf8(worker.readAllStandardError());
        const auto marker = QStringLiteral("Replay export failed: ");
        const int at = log.lastIndexOf(marker);
        QString error;
        if (!stopped && (code || exit != QProcess::NormalExit))
            error = at >= 0 ? log.mid(at+marker.size()).trimmed() : "The combo search stopped unexpectedly.";
        finished(error);
    });
}

ComboFinder::~ComboFinder()
{
    worker.disconnect(this);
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
    if (worker.state() == QProcess::NotRunning) return;
    stopped = true;
    worker.kill();
    worker.waitForFinished(1500);
}

void ComboFinder::reset(bool opening)
{
    stop();
    results->hide();
    form->show();
    routes->clear();
    links->clear();
    if (opening) autoOpener = true;
}

void ComboFinder::start(const QString& path, const QString& rom, int published, int record, int player, int opponent)
{
    reset();
    form->hide();
    results->show();
    detail->hide();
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
    used = stopped = chasing = false;
    tried = projected = 0;
    status();

    auto env = QProcessEnvironment::systemEnvironment();
    if (published) env.insert("RMG_PRACTICE_GROWING","1");
    else env.remove("RMG_PRACTICE_GROWING");
    worker.setProcessEnvironment(env);
    worker.setWorkingDirectory(QCoreApplication::applicationDirPath());
    auto request = KailleraExport::Combo::request(record,player,opponent,options);
    if (published) request.insert("published",published);
    const auto json = QJsonDocument(request).toJson(QJsonDocument::Compact);
    worker.start(QCoreApplication::applicationFilePath(),{"--combo-search",QString::fromUtf8(json),
                 "--export-krec",path,"--export-rom",rom});
}

void ComboFinder::read()
{
    while (worker.canReadLine())
    {
        const auto row = worker.readLine();
        const auto json = QJsonDocument::fromJson(row.mid(row.indexOf(' ')+1)).object();
        if (row.startsWith("SEARCH "))
        {
            tried = json["trials"].toInt();
            projected = json["projected"].toInt();
            chasing = json["chasing"].toBool();
            status();
        }
        else if (row.startsWith("COMBO ") || row.startsWith("OPENER "))
        {
            const auto lines = json["branches"].toArray();
            if (lines.size() != 1 && lines.size() != 4) continue;
            Route route(lines.size());
            bool valid = true;
            for (int i = 0; i < lines.size(); ++i)
                valid &= KailleraExport::Combo::decode(lines[i].toObject(),route[i]);
            if (valid) add(std::move(route),row.startsWith("OPENER "));
        }
    }
}

QString ComboFinder::counts() const
{
    return QString("%L1 screened   ·   %L2 in-game").arg(projected).arg(tried);
}

void ComboFinder::status()
{
    summary->setText(QString("COMBOS   %1").arg(routes->count()));
    progress->setText(tried == 0 ? "Restoring the replay…" :
        QString("%1   ·   %2").arg(chasing ? "Tech chases" : "Searching",counts()));
}

void ComboFinder::finished(const QString& error)
{
    cancel->hide();
    progress->setText(!error.isEmpty() ? error :
        QString("%1   ·   %2").arg(stopped ? "Stopped" : "Complete",counts()));
    if (!routes->count())
    {
        empty->setText(stopped ? "Edit the search to try again." :
            "No matching combo found. Try a different opener, a nearby frame or fewer route goals.");
        return;
    }
    if (static_cast<Item*>(routes->item(0))->opener)
    {
        summary->setText("OPENER");
        progress->setText("No linked follow-up found. You can still practice this opener.");
    }
}

void ComboFinder::add(Route route, bool opener)
{
    const QSignalBlocker block(routes);
    auto* item = new Item(std::move(route),opener);
    for (int i = 0; i < routes->count(); ++i)
    {
        auto* old = static_cast<Item*>(routes->item(i));
        if (old->key != item->key) continue;
        if (old->score > item->score)
        {
            delete item;
            return;
        }
        // Never replace the inputs under a playing cursor. An improved
        // alternative can still be listed alongside the active lesson.
        if (used && old == routes->currentItem()) continue;
        delete routes->takeItem(i);
        break;
    }
    routes->addItem(item);
    routes->sortItems(Qt::DescendingOrder);
    routes->show();
    empty->hide();
    status();
    // Follow improvements as they arrive, until the user chooses a
    // route, inspects its inputs, starts playback or scrubs the timeline.
    if (!routes->currentItem() || (!used && routes->item(0) == item))
    {
        routes->setCurrentRow(0);
        routes->scrollToTop();
        select(false);
    }
}

void ComboFinder::select(bool play)
{
    branch = 0;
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
        detail->setText(chase ? "INPUTS   ·   "+techName(line.tech).toUpper() : "YOUR INPUTS");
        // The word at index i drives the transition from frame i to i+1.
        // Consecutive identical inputs form a hold, including releases.
        for (int i = 0, end; i < int(line.inputs.size()); i = end)
        {
            const auto word = line.inputs[i].player;
            end = i+1;
            while (end < int(line.inputs.size()) && line.inputs[end].player == word) ++end;
            const auto range = end==i+1 ? QString("F%1").arg(end)
                                        : QString("F%1–%2").arg(i+1).arg(end);
            link(range+"     "+controls(word),i+1);
        }
    }
    else if (!chase)
    {
        detail->setText("JUMP TO HIT");
        int damage = 0;
        for (const auto& h : line.hits)
        {
            const auto label = h.frame == 0 ? "Already connected" : QString("+%1%").arg(h.damage-damage);
            link(QString("F%1    ·    %2     %3").arg(h.frame).arg(name(h.move),label),h.frame);
            damage = h.damage;
        }
        if (line.ko) link(QString("F%1    ·    KO").arg(line.koFrame),line.koFrame);
    }
    else
    {
        detail->setText(QString("COVERAGE   ·   REACT F%1").arg(line.techFrame+options.reaction+1));
        for (const auto& response : route)
            link(QString("%1  %2    ·    %3").arg(techName(response.tech),
                response.ko ? (response.returned ? QString("KO") : QString("KO, return unconfirmed")) :
                              QString("+%1%").arg(response.hits.back().damage),
                moves(response,true)),response.techFrame);
        links->setCurrentRow(branch);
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

void ComboFinder::showBranch(int i, bool play)
{
    const auto* selection = static_cast<Item*>(routes->currentItem());
    if (!selection || i<0 || i>=int(selection->route.size())) return;
    branch = i;
    if (selection->route.size()>1 && !steps->isChecked()) links->setCurrentRow(i);
    showRoute({selection->route[i],options,1},play);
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
    QString text = QString("F%1").arg(at);
    for (const auto& h : lesson->line.hits) if (h.frame == at) text += "   "+name(h.move);
    QToolTip::showText(e->globalPosition().toPoint(),text,this);
}

QString ComboTrack::description() const
{
    if (!lesson) return {};
    const auto& line = lesson->line;
    if (line.techFrame >= 0 && index >= line.techFrame &&
        index <= line.techFrame+lesson->options.reaction)
        return techName(line.tech)+QString("   ·   React on F%1").arg(line.techFrame+lesson->options.reaction+1);
    for (const auto& hit : line.hits)
        if (hit.frame >= index)
            return QString("F%1   ·   %2").arg(hit.frame).arg(name(hit.move));
    return QString("%1   ·   +%2%").arg(line.ko ? QString("KO") : name(line.hits.back().move)).arg(line.hits.back().damage);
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
    if (line.techFrame >= 0)
    {
        const int a = x(line.techFrame), b = x(std::min(length,line.techFrame+lesson->options.reaction));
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
