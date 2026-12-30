#pragma once

#include "Utilities/KailleraExport/ComboDifficulty.hpp"
#include <QProcess>
#include <QWidget>
#include <functional>

class QJsonObject;
class QLabel;
class QComboBox;
class QSpinBox;
class QPushButton;
class QListWidget;
class QListWidgetItem;

class ComboFinder final : public QWidget
{
public:
    ComboFinder();
    ~ComboFinder() override;
    void suggest(const practice::Frame&, int player, int opponent);
    void start(const QString& path, const QString& rom, int published, int record, int player, int opponent);
    void stop();
    void setLessons(practice::Drill&, int slowdown) const;
    void restoreLesson(const practice::combo::Lesson&);
    void reset(bool opening = false);
    void setFrame(int frame);
    QJsonObject debugInfo(int record, int player, int opponent) const;
    void markUsed() { used = true; }
    std::function<void()> back, edit, find, clearSelection;
    std::function<void(const practice::combo::Lesson&,bool)> showRoute;
    std::function<void(int)> jump;

private:
    struct Search
    {
        QProcess worker;
        int tried = 0, projected = 0, checks = 0, frames = 0;
        bool active = false, chasing = false;
    };
    void read(Search&);
    void add(practice::combo::Route, std::vector<KailleraExport::Combo::Execution>, bool opener, bool practical);
    void filter();
    void select(bool play);
    void showBranch(int i, bool play);
    void details();
    void finished(Search&, const QString& error);
    void status();
    QString counts() const;
    std::array<Search,2> searches;
    QString failure;
    practice::combo::Options options;
    QWidget *form, *results, *goals, *di;
    QComboBox *first, *second, *finish, *multi, *direction, *after, *taps, *difficulty;
    QSpinBox *strength, *reaction;
    QPushButton *cancel, *goalsToggle, *steps, *previousChase;
    QLabel *summary, *progress, *detail, *empty, *title, *filterLabel;
    QListWidget *routes, *links;
    bool stopped = false, used = false, autoOpener = true;
    int visible = 0, branch = 0, playhead = 0;
    size_t depth = 0;
};

// A frame scrubber and two controller displays occupy the space normally
// used by the set and game timelines.
class ComboTrack final : public QWidget
{
public:
    ComboTrack();
    std::shared_ptr<const practice::combo::Lesson> lesson;
    std::function<void(int)> jump;
    int index = 0;
    QString description() const;

private:
    int frameAt(int x) const;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void paintEvent(QPaintEvent*) override;
};
