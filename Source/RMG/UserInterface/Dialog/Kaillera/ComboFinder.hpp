#pragma once

#include <RMG-Core/Practice/Combo.hpp>
#include <QProcess>
#include <QWidget>
#include <functional>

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
    void reset(bool opening = false);
    void setFrame(int frame);
    void markUsed() { used = true; }
    std::function<void()> back, edit, find;
    std::function<void(const practice::combo::Lesson&,bool)> showRoute;
    std::function<void(int)> jump;

private:
    void read();
    void add(practice::combo::Route, bool opener);
    void select(bool play);
    void showBranch(int i, bool play);
    void details();
    void finished(const QString& error);
    void status();
    QString counts() const;
    QProcess worker;
    practice::combo::Options options;
    QWidget *form, *results, *goals, *di;
    QComboBox *first, *second, *finish, *multi, *direction, *after, *taps;
    QSpinBox *strength, *reaction;
    QPushButton *cancel, *goalsToggle, *steps;
    QLabel *summary, *progress, *detail, *empty;
    QListWidget *routes, *links;
    bool stopped = false, used = false, chasing = false, autoOpener = true;
    int tried = 0, projected = 0, branch = 0, playhead = 0;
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
