#pragma once
#include <RMG-Core/Practice/Session.hpp>
#include <QDialog>
#include <QJsonObject>
#include <functional>

class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QCheckBox;

class PracticeDialog final : public QDialog
{
public:
    using Play = std::function<bool(const QString&, const practice::Drill*)>;
    PracticeDialog(QWidget* parent, const QString& selected, Play play, std::function<void()> stop);
    void done(int result) override;

private:
    QWidget* searchControls();
    QWidget* defenseControls();
    bool open(const QString& file);
    bool scan(const QString& file);
    void restoreSelection();
    void refresh();
    void showPage(int page);
    void practiceSelected();
    void setBusy(bool running);
    void stopSession();
    void poll();
    void saveTask();
    void loadTask();
    void refreshTasks(const QString& name = {});
    void storeTasks(QJsonObject changed, const QString& name);
    practice::Query filters() const;
    practice::Defense defense() const;
    QComboBox* choices(const QString& name, const QStringList& labels);
    QSpinBox* number(const QString& name, int low, int high, int value);

    Play play;
    std::function<void()> stop;
    QString krec, rmgr, pendingFile, tasksFile;
    practice::Timeline recording, imported;
    std::vector<practice::Opportunity> rows;
    QJsonObject tasks;
    int page = 0, restoreIndex = -1;
    bool busy = false, scanning = false;
    QWidget *controls, *sources;
    QLabel *sourceLabel, *summary, *status;
    QTableWidget* table;
    QComboBox *player, *opponent, *event, *move, *outcome, *response, *saved;
    QSpinBox *custom, *atFrame, *from, *to, *hits, *window, *lead, *early, *length;
    QComboBox *di, *direction, *strength, *escape;
    QCheckBox* reroll;
    QSpinBox* startHit;
    std::array<QComboBox*, 5> techs;
    std::array<QSpinBox*, 4> weights;
    QPushButton *start, *retry, *end, *back, *more, *save;
};
