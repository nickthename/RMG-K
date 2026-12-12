#include "PracticeDialog.hpp"
#include <RMG-Core/Directories.hpp>
#include "n02_client.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
constexpr int pageSize = 100;
struct Move { const char* name; int first, last; };
constexpr Move moves[] = {
    {"Any move", -1, -1}, {"Jab", 0xbe, 0xbf}, {"Dash attack", 0xc0, 0xc0},
    {"Forward tilt", 0xc1, 0xc5}, {"Up tilt", 0xc7, 0xc7}, {"Down tilt", 0xc9, 0xc9},
    {"Forward smash", 0xca, 0xce}, {"Up smash", 0xcf, 0xcf}, {"Down smash", 0xd0, 0xd0},
    {"Neutral air", 0xd1, 0xd1}, {"Forward air", 0xd2, 0xd2}, {"Back air", 0xd3, 0xd3},
    {"Up air", 0xd4, 0xd4}, {"Down air", 0xd5, 0xd5}, {"Forward throw", 0xa9, 0xa9},
    {"Back throw", 0xaa, 0xaa}, {"Ledge attack", 0x5c, 0x5f}, {"Get-up attack", 0x4f, 0x50},
    {"Custom action ID", -2, -2}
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
}

QComboBox* PracticeDialog::choices(const QString& name, const QStringList& labels)
{
    auto* c = new QComboBox;
    c->setObjectName(name);
    c->addItems(labels);
    c->setProperty("taskField", true);
    return c;
}

QSpinBox* PracticeDialog::number(const QString& name, int low, int high, int value)
{
    auto* n = new QSpinBox;
    n->setObjectName(name);
    n->setRange(low, high);
    n->setValue(value);
    n->setProperty("taskField", true);
    return n;
}

QWidget* PracticeDialog::searchControls()
{
    auto* pane = new QWidget;
    auto* form = new QFormLayout(pane);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    QStringList ports{"P1","P2","P3","P4"};
    player = choices("player", ports);
    opponent = choices("opponent", ports);
    opponent->setCurrentIndex(1);
    form->addRow(tr("Play as"), row({player, new QLabel(tr("vs")), opponent}));
    event = choices("event", {tr("Hit landed"), tr("Hit taken"), tr("Move started"), tr("Hit their shield"),
        tr("Grab connected"), tr("They teched"), tr("They missed tech"), tr("I grabbed ledge"),
        tr("I landed"), tr("My combo ended"), tr("I lost a stock"), tr("Specific match frame")});
    atFrame = number("frame", 1, int(practice::maxFrames), 1);
    atFrame->hide();
    form->addRow(tr("Situation"), row({event, atFrame}));
    move = choices("move", {});
    for (auto& m : moves) move->addItem(tr(m.name));
    custom = number("action", 0, 65535, 0xdc);
    custom->setDisplayIntegerBase(16);
    custom->setPrefix("0x");
    custom->hide();
    form->addRow(tr("Move"), row({move, custom}));
    move->setToolTip(tr("For hits taken, this is the opponent’s move. Custom IDs support character-specific moves."));
    connect(move, &QComboBox::currentIndexChanged, this, [this](int i) {
        custom->setVisible(i == move->count()-1);
    });
    connect(event, &QComboBox::currentIndexChanged, this, [this](int i) {
        atFrame->setVisible(i == int(practice::Event::AtFrame));
        // A tech animation has already committed by the time it is visible.
        if (i == int(practice::Event::Tech) || i == int(practice::Event::Miss))
            early->setValue(std::max(18, early->value()));
        move->setEnabled(i <= 3);
        custom->setEnabled(i <= 3);
    });
    from = number("min", 0, 999, 0);
    to = number("max", 0, 999, 999);
    form->addRow(tr("Their % before"), row({from, new QLabel(tr("to")), to}));
    hits = number("hits", 0, 99, 0);
    hits->setSpecialValueText(tr("Any"));
    form->addRow(tr("Min hits on them"), hits);
    outcome = choices("outcome", {tr("Any outcome"), tr("They survived"), tr("They were KO’d")});
    form->addRow(tr("Outcome"), outcome);
    response = choices("response", {tr("Any response"), tr("Tech left"), tr("Tech right"),
                                  tr("Tech in place"), tr("Missed tech"), tr("Any successful tech")});
    form->addRow(tr("First response"), response);
    window = number("window", 1, 600, 180);
    window->setSuffix(tr(" frames"));
    form->addRow(tr("Check within"), window);
    auto* hint = new QLabel(tr("Hits are inferred from damage and actions. Other fighters or items can cause false matches. Survival requires the full window."));
    hint->setWordWrap(true);
    hint->setProperty("role","muted");
    form->addRow(hint);
    for (auto* box : pane->findChildren<QComboBox*>())
        connect(box, &QComboBox::currentIndexChanged, this, &PracticeDialog::refresh);
    for (auto* box : pane->findChildren<QSpinBox*>())
        connect(box, &QSpinBox::valueChanged, this, &PracticeDialog::refresh);
    return pane;
}

QWidget* PracticeDialog::defenseControls()
{
    auto* pane = new QWidget;
    auto* form = new QFormLayout(pane);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    di = choices("di", {tr("Recorded"), tr("None"), tr("Smash"), tr("Slide"), tr("Random")});
    direction = choices("direction", {tr("Away"), tr("Toward"), tr("Left"), tr("Right"), tr("Up"), tr("Down"), tr("Random")});
    strength = choices("strength", {tr("High"), tr("Medium"), tr("Low")});
    startHit = number("firstHit", 1, 99, 1);
    form->addRow(tr("DI"), row({di, direction}));
    form->addRow(tr("Strength"), strength);
    form->addRow(tr("Start on hit"), startHit);
    escape = choices("escape", {tr("Recorded"), tr("Neutral"), tr("Jump"), tr("Neutral air"), tr("Up B"),
                                tr("Down B"), tr("Fast fall"), tr("Shield"), tr("Up tilt"), tr("Neutral B"),
                                tr("Jab"), tr("Down tilt"), tr("Forward air"), tr("Back air"), tr("Up air"), tr("Down air")});
    form->addRow(tr("Act out of combo"), escape);
    for (int i = 0; i < 5; ++i)
    {
        techs[i] = choices("tech" + QString::number(i), {tr("Recorded"), tr("Random"), tr("Left"),
                           tr("Right"), tr("In place"), tr("Miss"), tr("Forward"), tr("Backward")});
        form->addRow(i == 4 ? tr("Tech 5+") : tr("Tech %1").arg(i+1), techs[i]);
    }
    auto* grid = new QGridLayout;
    const QStringList titles{tr("Left"), tr("Right"), tr("In place"), tr("Miss")};
    for (int i = 0; i < 4; ++i)
    {
        weights[i] = number("weight" + QString::number(i), 0, 100, i == 3 ? 10 : 30);
        grid->addWidget(new QLabel(titles[i]),0,i);
        grid->addWidget(weights[i],1,i);
    }
    form->addRow(tr("Random weights"), grid);
    reroll = new QCheckBox(tr("Reroll on each retry"));
    reroll->setChecked(true);
    form->addRow(reroll);
    return pane;
}

PracticeDialog::PracticeDialog(QWidget* parent, const QString& selected, Play launch, std::function<void()> halt)
    : QDialog(parent), play(std::move(launch)), stop(std::move(halt))
{
    setWindowTitle(tr("Replay practice  ·  Smash 64"));
    resize(1020, 685);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(12);
    sources = new QWidget;
    auto* scanButton = button(tr("Scan selected replay"));
    scanButton->setEnabled(!selected.isEmpty());
    auto* choose = button(tr("Open replay…"));
    auto* attach = button(tr("Pair .krec…"));
    attach->setToolTip(tr("Scan the original session to make an imported .rmgr playable."));
    saved = new QComboBox;
    saved->setMinimumContentsLength(14);
    saved->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto* load = button(tr("Load task"));
    auto* remove = button(tr("Delete task"));
    remove->setProperty("dangerOnHover",true);
    auto* bar = row({scanButton, choose, attach, saved, load, remove});
    bar->setContentsMargins(0,0,0,0);
    bar->setStretch(3,1);
    sources->setLayout(bar);
    layout->addWidget(sources);
    sourceLabel = new QLabel(selected.isEmpty() ? tr("Open a .krec session or a .rmgr match to begin.")
                                               : tr("Selected  ·  %1").arg(QFileInfo(selected).fileName()));
    sourceLabel->setTextFormat(Qt::PlainText);
    sourceLabel->setWordWrap(true);
    sourceLabel->setProperty("role", "section");
    layout->addWidget(sourceLabel);

    controls = new QWidget;
    auto* columns = new QHBoxLayout(controls);
    columns->setContentsMargins(0,0,0,0);
    columns->setSpacing(16);
    auto* tabs = new QTabWidget;
    tabs->addTab(searchControls(), tr("Find situations"));
    tabs->addTab(defenseControls(), tr("Opponent defense"));
    columns->addWidget(tabs);
    auto* results = new QVBoxLayout;
    summary = new QLabel;
    summary->setProperty("role","section");
    back = button(tr("Previous"));
    more = button(tr("Next"));
    auto* pages = row({summary,back,more});
    pages->setStretch(0,1);
    results->addLayout(pages);
    table = new QTableWidget(0,6);
    table->setObjectName("practiceResults");
    table->setHorizontalHeaderLabels({tr("Game"), tr("Frame"), tr("Action"), tr("Their %"), tr("Response"), tr("Outcome")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->horizontalHeader()->setMinimumSectionSize(60);
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    table->verticalHeader()->setDefaultSectionSize(34);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    results->addWidget(table, 1);
    lead = number("lead", 0, 300, 45);
    early = number("early", 0, 300, 0);
    length = number("length", 1, 30, 5);
    length->setSuffix(tr(" s"));
    results->addLayout(row({new QLabel(tr("Lead-in")), lead, new QLabel(tr("Take over early")), early,
                            new QLabel(tr("Practice")), length}));
    auto* help = new QLabel(tr("Lead-in plays the recording. Set early takeover in frames to change a tech before it happens. Controller 1 drives your chosen port. D-pad down retries."));
    help->setWordWrap(true);
    help->setProperty("role","muted");
    results->addWidget(help);
    columns->addLayout(results, 1);
    layout->addWidget(controls,1);

    start = button(tr("Start practice"));
    start->setDefault(true);
    save = button(tr("Save task…"));
    retry = button(tr("Retry"));
    retry->setProperty("kind","primary");
    end = button(tr("Stop"));
    end->setProperty("kind","danger");
    auto* close = button(tr("Close"));
    status = new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    auto* footer = row({status,save,start,retry,end,close});
    footer->setStretch(0,1);
    layout->addLayout(footer);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(scanButton, &QPushButton::clicked, this, [this, selected] { open(selected); });
    connect(choose, &QPushButton::clicked, this, [this] {
        auto file = QFileDialog::getOpenFileName(this, tr("Open replay"), {}, tr("Smash replays (*.rmgr *.krec)"));
        if (!file.isEmpty()) open(file);
    });
    connect(attach, &QPushButton::clicked, this, [this] {
        if (rmgr.isEmpty()) { status->setText(tr("Open an RMGR match to pair first.")); return; }
        auto file = QFileDialog::getOpenFileName(this, tr("Choose the original session"), QFileInfo(rmgr).path(), tr("Sessions (*.krec)"));
        if (!file.isEmpty()) scan(file);
    });
    connect(back, &QPushButton::clicked, this, [this] { showPage(page-1); });
    connect(more, &QPushButton::clicked, this, [this] { showPage(page+1); });
    connect(start, &QPushButton::clicked, this, &PracticeDialog::practiceSelected);
    connect(table, &QTableWidget::cellDoubleClicked, this, [this] { practiceSelected(); });
    connect(retry, &QPushButton::clicked, this, [] { practice::retry(); });
    connect(end, &QPushButton::clicked, this, &PracticeDialog::stopSession);
    connect(save, &QPushButton::clicked, this, &PracticeDialog::saveTask);
    connect(load, &QPushButton::clicked, this, &PracticeDialog::loadTask);
    connect(remove, &QPushButton::clicked, this, [this] {
        QString name = saved->currentText();
        if (!tasks.contains(name) || QMessageBox::question(this, tr("Delete task"), tr("Delete “%1”?").arg(name)) != QMessageBox::Yes) return;
        auto changed = tasks;
        changed.remove(name);
        storeTasks(changed, {});
    });

    tasksFile = QString::fromStdU32String((CoreGetUserDataDirectory() / "practice-tasks.json").u32string());
    QFile file(tasksFile);
    if (file.open(QIODevice::ReadOnly)) tasks = QJsonDocument::fromJson(file.readAll()).object();
    refreshTasks();
    setBusy(false);
    refresh();
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &PracticeDialog::poll);
    timer->start(80);
}

practice::Query PracticeDialog::filters() const
{
    practice::Query q;
    q.player = player->currentIndex();
    q.opponent = opponent->currentIndex();
    q.event = practice::Event(event->currentIndex());
    if (event->currentIndex() <= 3)
    {
        const auto& m = moves[move->currentIndex()];
        q.firstAction = m.first == -2 ? custom->value() : m.first;
        q.lastAction = m.last == -2 ? custom->value() : m.last;
    }
    q.minDamage = from->value();
    q.maxDamage = to->value();
    q.minHits = hits->value();
    q.outcome = practice::Outcome(outcome->currentIndex());
    q.response = practice::Response(response->currentIndex());
    q.window = window->value();
    q.frame = atFrame->value();
    return q;
}

practice::Defense PracticeDialog::defense() const
{
    practice::Defense d;
    d.di = practice::DI(di->currentIndex());
    d.direction = practice::Direction(direction->currentIndex());
    d.strength = strength->currentIndex();
    d.firstHit = startHit->value();
    d.escape = practice::Escape(escape->currentIndex());
    for (int i=0; i<5; ++i) d.techs[i] = practice::Tech(techs[i]->currentIndex());
    for (int i=0; i<4; ++i) d.weights[i] = weights[i]->value();
    d.reroll = reroll->isChecked();
    return d;
}

bool PracticeDialog::open(const QString& file)
{
    if (busy) return false;
    if (file.endsWith(".rmgr", Qt::CaseInsensitive))
    {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly) || input.size() > (128 << 20))
        {
            status->setText(tr("Cannot read this replay or it exceeds 128 MiB."));
            return false;
        }
        std::string error;
        if (!practice::readRmgr(input.readAll().toStdString(), imported, error))
        {
            status->setText(QString::fromStdString(error));
            return false;
        }
        rmgr = file;
        krec.clear();
        recording.clear();
        sourceLabel->setText(QFileInfo(file).fileName());
        status->setText(tr("Pair the original .krec to play these situations."));
        refresh();
        return true;
    }
    if (!scan(file)) return false;
    imported.clear();
    rmgr.clear();
    recording.clear();
    krec.clear();
    sourceLabel->setText(QFileInfo(file).fileName());
    refresh();
    return true;
}

bool PracticeDialog::scan(const QString& file)
{
    if (busy) return false;
    if (!QFileInfo(file).isFile() || !play(file, nullptr))
    {
        status->setText(tr("Could not start the scan. Check the recording and stop any running game."));
        restoreIndex = -1;
        return false;
    }
    pendingFile = file;
    scanning = true;
    setBusy(true);
    return true;
}

void PracticeDialog::refresh()
{
    const auto q = filters();
    const auto& source = imported.empty() ? recording : imported;
    rows = practice::search(source, q);
    showPage(0);
    if (q.player == q.opponent) summary->setText(tr("Choose two different ports"));
    else if (q.minDamage > q.maxDamage) summary->setText(tr("Check the percent range"));
}

void PracticeDialog::showPage(int p)
{
    const auto& source = imported.empty() ? recording : imported;
    page = std::clamp(p, 0, std::max(0, (int(rows.size())-1) / pageSize));
    const int begin = page * pageSize;
    int count = std::min(pageSize, int(rows.size()) - begin);
    summary->setText(count ? tr("%1–%2 of %3 situations").arg(begin+1).arg(begin+count).arg(rows.size())
                           : tr("No matching situations"));
    back->setEnabled(page > 0);
    more->setEnabled(begin + count < int(rows.size()));
    table->setRowCount(count);
    for (int i=0; i<count; ++i)
    {
        const auto& r = rows[begin+i];
        const auto& f = source[r.index];
        const auto& o = source[r.index-1].ports[opponent->currentIndex()];
        const QStringList cells = {QString::number(f.game), QString::number(f.number),
            actionName(r.action), QString::number(o.damage) + "%",
            r.response == practice::Response::Any ? QStringLiteral("—") : response->itemText(int(r.response)),
            r.koAfter == -2 ? tr("Incomplete") : r.koAfter == -1 ? tr("Survived") : tr("KO +%1f").arg(r.koAfter)};
        for (int j=0; j<cells.size(); ++j)
        {
            auto* item = new QTableWidgetItem(cells[j]);
            item->setTextAlignment(Qt::AlignCenter);
            item->setToolTip(cells[j]);
            table->setItem(i,j,item);
        }
    }
    if (count) table->selectRow(0);
    start->setEnabled(!busy && count && !recording.empty());
    save->setEnabled(!busy && count);
}

void PracticeDialog::practiceSelected()
{
    if (busy || table->currentRow() < 0 || rows.empty()) return;
    const auto q = filters();
    int index = int(rows[page * pageSize + table->currentRow()].index);
    if (!imported.empty())
        index = practice::align(imported, index, recording, q.player, q.opponent);
    if (index < 0 || index >= int(recording.size()))
    {
        status->setText(tr("No unique match for this moment. Pair its original .krec or scan that session directly."));
        return;
    }
    const auto& target = recording[index];
    if (!target.ports[q.player].human || !target.ports[q.opponent].human)
    {
        status->setText(tr("Takeover needs two recorded human ports."));
        return;
    }
    // Stay inside this game even if the requested lead-in overlaps character select.
    int handoff = index;
    while (handoff > 0 && index - handoff < early->value() && recording[handoff-1].game == target.game)
        --handoff;
    int anchor = handoff;
    while (anchor > 0 && handoff - anchor < lead->value() && recording[anchor-1].game == target.game)
        --anchor;
    practice::Drill d;
    d.player = q.player;
    d.opponent = q.opponent;
    d.start = recording[anchor];
    d.handoff = recording[handoff];
    d.duration = index - handoff + length->value() * 60;
    d.defense = defense();
    if (!play(krec, &d))
    {
        status->setText(tr("Could not start practice. Check the replay and stop any running game."));
        return;
    }
    scanning = false;
    setBusy(true);
}

void PracticeDialog::setBusy(bool running)
{
    busy = running;
    controls->setEnabled(!busy);
    sources->setEnabled(!busy);
    retry->setVisible(busy && !scanning);
    retry->setEnabled(false);
    end->setVisible(busy);
    start->setVisible(!busy);
    save->setVisible(!busy);
    start->setEnabled(!busy && !rows.empty() && !recording.empty());
    save->setEnabled(!busy && !rows.empty());
    if (busy) status->setText(tr("Starting replay…"));
}

void PracticeDialog::stopSession()
{
    if (!busy) return;
    practice::cancel();
    stop();
    setBusy(false);
    restoreIndex = -1;
    status->setText(tr("Stopped"));
}

void PracticeDialog::done(int result)
{
    stopSession();
    QDialog::done(result);
}

void PracticeDialog::poll()
{
    if (!busy) return;
    const auto state = practice::status();
    switch (state.phase)
    {
    case practice::Phase::Playing:
        retry->setEnabled(true);
        status->setText(state.elapsed < 0
            ? tr("Attempt %1   ·   Lead-in   ·   %2 inputs to takeover").arg(state.attempt).arg(-state.elapsed)
            : tr("Attempt %1   ·   %2 frames   ·   D-pad down retries").arg(state.attempt).arg(state.elapsed));
        break;
    case practice::Phase::Scanning:
    case practice::Phase::Seeking:
        status->setText(tr("%1   ·   %2 / %3 records").arg(scanning ? tr("Scanning") : tr("Seeking"))
                        .arg(n02::playbackGetCurrentFrame()).arg(n02::playbackGetTotalFrames()));
        break;
    case practice::Phase::Error:
        stopSession();
        status->setText(QString::fromStdString(state.message));
        break;
    case practice::Phase::Done:
        setBusy(false);
        if (scanning)
        {
            recording = practice::takeScan();
            krec = pendingFile;
            const auto name = QFileInfo(krec).fileName();
            sourceLabel->setText(rmgr.isEmpty() ? name : QFileInfo(rmgr).fileName() + "  ·  " + name);
            status->setText(recording.empty() ? tr("No playable VS frames found in this recording.") :
                tr("Select a situation and set your opponent’s defense."));
            refresh();
            restoreSelection();
        }
        else status->setText(tr("Practice ended"));
        break;
    default:
        if (!n02::isPlaybackActive())
        {
            stopSession();
            status->setText(tr("Playback did not start. Check the replay and the matching ROM."));
        }
        break;
    }
}

void PracticeDialog::refreshTasks(const QString& name)
{
    saved->clear();
    saved->setPlaceholderText(tr("Saved tasks"));
    saved->addItems(tasks.keys());
    saved->setCurrentIndex(saved->findText(name));
}

void PracticeDialog::storeTasks(QJsonObject changed, const QString& name)
{
    QSaveFile file(tasksFile);
    auto bytes = QJsonDocument(changed).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    {
        status->setText(tr("Could not save tasks to %1").arg(tasksFile));
        return;
    }
    tasks = std::move(changed);
    refreshTasks(name);
    status->setText(name.isEmpty() ? tr("Task removed") : tr("Saved %1").arg(name));
}

void PracticeDialog::saveTask()
{
    if (busy || table->currentRow() < 0 || rows.empty()) return;
    const auto index = rows[page * pageSize + table->currentRow()].index;
    QString name = QInputDialog::getText(this, tr("Save practice task"), tr("Task name"),
                  QLineEdit::Normal, saved->currentText()).trimmed();
    if (name.isEmpty() || (tasks.contains(name) && QMessageBox::question(this, tr("Replace task"),
        tr("Replace “%1”?").arg(name)) != QMessageBox::Yes)) return;
    QJsonObject obj{{"version",1},{"krec",krec},{"rmgr",rmgr},{"index",int(index)},{"reroll",reroll->isChecked()}};
    for (auto* c : controls->findChildren<QComboBox*>())
        if (c->property("taskField").toBool()) obj[c->objectName()] = c->currentIndex();
    for (auto* n : controls->findChildren<QSpinBox*>())
        if (n->property("taskField").toBool()) obj[n->objectName()] = n->value();
    auto changed = tasks;
    changed.insert(name,obj);
    storeTasks(changed,name);
}

void PracticeDialog::loadTask()
{
    auto obj = tasks.value(saved->currentText()).toObject();
    if (obj.value("version").toInt() != 1) { status->setText(tr("Select a saved task.")); return; }
    auto match = obj.value("rmgr").toString(), session = obj.value("krec").toString();
    if ((!session.isEmpty() && !QFileInfo(session).isFile()) || (!match.isEmpty() && !QFileInfo(match).isFile()))
    {
        status->setText(tr("The saved recording is missing. Restore it at its original path."));
        return;
    }
    for (auto* c : controls->findChildren<QComboBox*>())
        if (c->property("taskField").toBool())
            c->setCurrentIndex(std::clamp(obj.value(c->objectName()).toInt(), 0, c->count()-1));
    for (auto* n : controls->findChildren<QSpinBox*>())
        if (n->property("taskField").toBool()) n->setValue(obj.value(n->objectName()).toInt(n->value()));
    reroll->setChecked(obj.value("reroll").toBool(true));
    restoreIndex = obj.value("index").toInt(-1);
    if (match == rmgr && session == krec && (!recording.empty() || !imported.empty()))
    {
        refresh();
        restoreSelection();
        return;
    }
    if (!match.isEmpty())
    {
        if (!open(match)) { restoreIndex = -1; return; }
        if (session.isEmpty()) restoreSelection();
        else scan(session);
    }
    else if (!session.isEmpty()) open(session);
}

void PracticeDialog::restoreSelection()
{
    if (restoreIndex < 0) return;
    auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return int(r.index) == restoreIndex; });
    if (it == rows.end())
        status->setText(tr("The saved situation was not found. Check the source recording."));
    else
    {
        int n = int(it - rows.begin());
        showPage(n / pageSize);
        table->selectRow(n % pageSize);
        status->setText(tr("Loaded %1").arg(saved->currentText()));
    }
    restoreIndex = -1;
}
