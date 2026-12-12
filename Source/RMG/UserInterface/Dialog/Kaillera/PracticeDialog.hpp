#pragma once
#include "Utilities/KailleraExport/PracticeArchive.hpp"
#include <QDialog>
#include <QElapsedTimer>
#include <functional>
#include <memory>

class QComboBox;
class QLabel;
class QListWidget;
class QProcess;
class QProgressBar;
class QPushButton;
class QTimer;
class ReplayScreen;
class PracticeTrack;

class PracticeDialog final : public QDialog
{
public:
    using Play = std::function<bool(const QByteArray&, const practice::Drill*)>;
    PracticeDialog(QWidget* parent, const QString& selected, Play play, std::function<void()> stop);
    void done(int result) override;

private:
    void choose();
    void openRecording(const QString& path);
    void convert(const QString& source, const QString& target, const QString& rom);
    void load(std::unique_ptr<KailleraExport::PracticeArchive> data, const QString& path);
    void indexGames();
    void search();
    void seek(int index);
    void toggle();
    void pause();
    void takeOver();
    void finish();
    void poll();
    void busy(bool converting);
    void report(const QString& error);
    int player() const;
    int opponent() const;

    Play play;
    std::function<void()> stop;
    std::unique_ptr<KailleraExport::PracticeArchive> archive;
    QProcess* worker = nullptr;
    QTimer* clock;
    QElapsedTimer elapsed;
    QElapsedTimer launch;
    double fraction = 0;
    int cursor = 0, duration = 240;
    bool skipCache = false, usedCache = false;
    bool training = false, updating = false;
    practice::Defense defense;
    QWidget* body;
    ReplayScreen* screen;
    PracticeTrack* timeline;
    QProgressBar* progress;
    QLabel *fileName, *stamp, *headline, *notice, *count;
    QComboBox *you, *rival, *yourCharacter, *theirCharacter, *kind, *moveFilter, *game, *speed, *early;
    QPushButton *openButton, *transport, *practiceButton, *cancelButton;
    QListWidget* moments;
};
