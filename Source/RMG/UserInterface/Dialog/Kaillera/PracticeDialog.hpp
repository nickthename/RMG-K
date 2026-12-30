#pragma once
#include "Utilities/KailleraExport/PracticeArchive.hpp"
#include <QDialog>
#include <QElapsedTimer>
#include <functional>
#include <memory>

namespace UserInterface { class MainWindow; namespace Dialog { class IconButton; } }
class QComboBox;
class QSpinBox;
class QLineEdit;
class QLabel;
class QListWidget;
class QProcess;
class QProgressBar;
class QPushButton;
class QTimer;
class QTemporaryDir;
class ReplayScreen;
class PracticePlayerSlider;
class PracticeTrack;
class PracticePreview;
class ComboFinder;
class ComboTrack;

class PracticeDialog final : public QDialog
{
public:
    using Play = std::function<bool(const QByteArray&, const practice::Drill*)>;
    ~PracticeDialog() override;
    PracticeDialog(UserInterface::MainWindow* parent, const QString& selected, Play play, std::function<void()> stop, bool saved = false);
    void done(int result) override;
    void changeEvent(QEvent* event) override;

private:
    void choose();
    void openRecording(const QString& path);
    void convert(const QString& source, const QString& target, const QString& rom);
    void load(std::unique_ptr<KailleraExport::PracticeArchive> data, const QString& path);
    void startPreview(bool force = false);
    void showFinder(bool open);
    void runSearch();
    void exportCombo();
    void waitForRoute();
    void clearRoute();
    void showRoute(const practice::combo::Lesson& result, bool play);
    void seekRoute(int frame);
    void moveBy(int frames);
    void publishFrames(int count, const QString& source, const std::shared_ptr<QTemporaryDir>& staging);
    void indexGames(int from = 0);
    void search(int from = 0);
    void seek(int index);
    void updatePicture(bool stepping = false);
    void updateStamp(int start,int end);
    void toggle();
    void pause();
    void resetFilters();
    int handoffIndex() const;
    practice::Drill selectedDrill() const;
    void saveSituation();
    void buildLibrary();
    void showLibrary(bool show);
    void filterLibrary();
    void refreshLibrary(const QString& select = {});
    void playSaved();
    void nextSituation();
    void startDrill(practice::Drill drill, const QByteArray& inputs, const QString& digest);
    void takeOver();
    void finish();
    void poll();
    void busy(bool converting);
    void report(const QString& error);
    int player() const;
    int opponent() const;

    UserInterface::MainWindow* host;
    Play play;
    std::function<void()> stop;
    // Destroy open files and the preview before cleaning up a cancelled conversion.
    std::shared_ptr<QTemporaryDir> partial;
    std::unique_ptr<KailleraExport::PracticeArchive> archive;
    std::unique_ptr<PracticePreview> preview;
    QProcess* worker = nullptr;
    QTimer* clock;
    QElapsedTimer elapsed;
    QElapsedTimer launch;
    double fraction = 0;
    int cursor = 0, duration = 240, styled = -1;
    QHash<int,int> headers;
    bool skipCache = false, usedCache = false;
    bool training = false, updating = false, browsing = false, advancing = false;
    QString savedPath;
    QWidget* collection;
    QListWidget* situations;
    QLineEdit* findSaved;
    QLabel* emptyLibrary;
    QPushButton *libraryButton, *saveButton;
    PracticePlayerSlider* you;
    QSpinBox *minimum[2], *maximum[2];
    QLabel* filterCount = nullptr;
    UserInterface::Dialog::IconButton *filters = nullptr, *clearFilters;
    practice::Defense defense;
    bool music = false;
    QWidget* body;
    ReplayScreen* screen;
    PracticeTrack* timeline;
    ComboFinder* finder;
    ComboTrack* comboTrack;
    QWidget* panel;
    QLabel *timing, *comboInfo;
    QPushButton *findButton, *debugButton;
    bool solving = false;
    QProgressBar* progress;
    QLabel *legend = nullptr;
    QLabel *fileName, *stamp, *headline, *notice, *count;
    QComboBox *yourCharacter, *theirCharacter, *kind, *moveFilter, *techFilter, *game, *speed, *early;
    QPushButton *openButton, *transport, *practiceButton, *cancelButton;
    QListWidget* moments;
};
