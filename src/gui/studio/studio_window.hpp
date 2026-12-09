#pragma once

#include <deque>
#include <memory>
#include <optional>
#include <vector>

#include <QDateTime>
#include <QElapsedTimer>
#include <QImage>
#include <QMainWindow>
#include <QPointer>
#include <QSet>

#include "ave/app_settings.hpp"
#include "ave/backend.hpp"
#include "ave/model_manager.hpp"
#include "clip_settings.hpp"
#include "task_runner.hpp"

class QComboBox;
class QLabel;
class QListWidget;
class QMessageBox;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QTableWidget;
class QTimer;
class QToolButton;

namespace studio {

class CompareViewer;
class ControlPanel;
class FilmstripBuilder;
class FrameStream;
class TimelineWidget;

// ─────────────────────────────────────────────────────────────────
// StudioWindow — the main window.
//
//   ┌ top bar: import · view mode · zoom · engine · models · settings ┐
//   │ videos │        before/after viewer          │  control panel  │
//   │  list  │  transport · trim · timeline         │  (per video)    │
//   │        ├──────────────────────────────────────┤  preview/export │
//   │        │  Previews | Export queue | Log        │                 │
//   └ status bar: engine · GPU telemetry ──────────────────────────────┘
//
// Every imported video keeps its own settings and trim range. "Preview"
// renders a short clip from the playhead and the viewer compares it with
// the source frame-for-frame. "Export" adds the video to the queue.
// ─────────────────────────────────────────────────────────────────
class StudioWindow final : public QMainWindow {
    Q_OBJECT
  public:
    explicit StudioWindow(QWidget* parent = nullptr);
    ~StudioWindow() override;

    void importFiles(const QStringList& paths);

  protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

  private:
    enum class ItemStatus { Queued, Running, Done, Failed, Cancelled };

    struct Clip {
        QString id;
        QString path;
        SourceInfo info;
        bool probed = false;
        QString probeError;
        QImage thumb;
        QImage filmstrip;
        bool filmstripRequested = false;
        ClipSettings settings;
        double trimIn = 0.0;
        double trimOut = 0.0;  // 0 = end of file
        double position = 0.0;
        QString lastExportPath;
    };

    struct PreviewItem {
        QString id;
        int number = 0;
        QString clipId;
        double start = 0.0;
        double duration = 0.0;
        QString outputPath;
        ClipSettings settings;
        QString summary;
        ItemStatus status = ItemStatus::Queued;
        double progress = 0.0;
        QString error;
        double renderSec = 0.0;
        RenderTask task;
    };

    struct ExportItem {
        QString id;
        QString clipId;
        QString name;
        QString outputPath;
        ItemStatus status = ItemStatus::Queued;
        double progress = 0.0;
        QString phase;
        QString message;
        QString error;
        double elapsedSec = 0.0;
        ClipSettings settings;  // as they were when the export was queued
        RenderTask task;
    };

    struct ActiveRender {
        bool isPreview = false;
        QString itemId;
        QElapsedTimer timer;
        // First-time model compile for this frame size, when one is running.
        bool compiling = false;
        QString compileSize;
        QElapsedTimer compileTimer;
        qint64 compileMs = 0;  // finished compiles, kept out of the time-left estimate
    };

    // ── UI construction ─────────────────────────────────────────
    void buildUi();
    QWidget* buildTopBar();
    QWidget* buildMediaPanel();
    QWidget* buildCenter();
    QWidget* buildBottomTabs();
    void buildShortcuts();
    void buildStatusBar();

    // ── Clips ───────────────────────────────────────────────────
    void openImportDialog();
    QString addClip(const QString& path, const ClipSettings* settings = nullptr,
                    double trimIn = 0.0, double trimOut = 0.0);
    void probeClip(const QString& id);
    void removeSelectedClips();
    void selectClip(const QString& id);
    Clip* clipById(const QString& id);
    Clip* currentClip();
    void refreshClipItem(const QString& id);
    void refreshMediaHeader();
    void ensureFilmstrip(Clip& clip);

    // ── Viewer / transport ──────────────────────────────────────
    void seekTo(double seconds, bool precise);
    void requestFrames(bool precise);
    void togglePlay();
    void startPlayback();
    void stopPlayback();
    void stepFrames(int frames);
    void setTrimIn();
    void setTrimOut();
    void resetTrim();
    void applyTrimToClip(double in, double out);
    void updateTransportLabels();
    void refreshTimelineRanges();
    const PreviewItem* previewCovering(const QString& clipId, double t) const;
    QString enhancedLabelFor(const PreviewItem& preview) const;
    void setViewMode(int mode);

    // ── Settings / dialogs ──────────────────────────────────────
    void onPanelSettingsChanged();
    void applySettingsToAll();
    void openFilterDialog();
    void openModelManager();
    void openSettingsDialog();
    void openClassicWindow();
    void showBackendProbe();
    ave::BackendType currentEngine() const;
    void refreshEngineHints();

    // ── Rendering ───────────────────────────────────────────────
    void requestPreview(double durationSec);
    void cancelPreview();
    void exportClip(const QString& clipId, const QString& explicitOutput = QString());
    void exportCurrent();
    void exportCurrentAs();
    void exportAll();
    bool buildTask(const Clip& clip, bool preview, double start, double end,
                   const QString& outputPath, RenderTask& task, QString& error) const;
    QString defaultOutputPath(const Clip& clip) const;
    bool outputPathTaken(const QString& path) const;
    void scheduleNext();
    void onRunnerProgress(double fraction, const QString& phase, const QString& message);
    void onRunnerFinished(bool ok, bool cancelled, const QString& error);
    void onLiveFrame(const QImage& frame);
    void showRenderFailure(const QString& title, const QString& error);
    PreviewItem* previewById(const QString& id);
    ExportItem* exportById(const QString& id);
    bool rendering() const;

    // ── Bottom tabs ─────────────────────────────────────────────
    void refreshPreviewTable();
    void comparePreview(const QString& id);
    void restorePreviewSettings(const QString& id);
    void removeSelectedPreviews();
    void clearPreviews();
    QString selectedPreviewId() const;
    void refreshExportTable();
    void updateExportRow(const ExportItem& item);
    void togglePause();
    void cancelCurrentExport();
    void removeSelectedExports();
    void clearFinishedExports();
    void openOutputFolder();

    // ── Misc ────────────────────────────────────────────────────
    void log(const QString& line);
    void noteCompileLine(const QString& line);
    void probeEncoders();
    void probeEngines();
    void removeStaleWorkDirs();
    void requestTelemetry();
    void saveSession() const;
    void loadSession();
    QString cacheDir() const;
    static QString newId();
    static QString statusText(ItemStatus s);

    // ── State ───────────────────────────────────────────────────
    ave::AppSettings appSettings_;
    ave::ModelManager modelManager_;
    std::vector<Clip> clips_;
    QString currentClipId_;
    std::vector<PreviewItem> previews_;
    std::vector<ExportItem> exports_;
    QString activePreviewId_;  // preview the viewer compares against
    int previewCounter_ = 0;
    std::optional<ActiveRender> active_;
    bool paused_ = false;
    bool closing_ = false;        // the window is going away: start nothing new
    bool closeWaiting_ = false;  // closeEvent is inside one of its waits
    bool engineProbeRunning_ = false;  // renders wait for it: both set up the GPU runtime
    // The probe thread itself is still inside the engines' runtimes. Unlike
    // engineProbeRunning_ it is not released by the 20 s limit on holding
    // renders; closing the window waits for it.
    bool engineProbeThreadRunning_ = false;
    // Queued renders that asked for one of `from` are changed to the automatic choice.
    void retargetQueuedToAuto(const std::vector<ave::BackendType>& from);
    bool scriptEngineSelected() const;
    bool sessionLoaded_ = false;  // the saved session has been read in
    QStringList pendingImports_;  // files handed over before that
    bool playing_ = false;
    bool scrubbing_ = false;
    quint64 frameSerial_ = 0;
    double playEnhancedOffset_ = 0.0;
    QString playEnhancedPreviewId_;
    std::map<QString, QString> encoderFailures_;
    QSet<QString> encodersOk_;  // passed the test encode
    bool telemetryInFlight_ = false;

    // ── Widgets ─────────────────────────────────────────────────
    TaskRunner* runner_ = nullptr;
    CompareViewer* viewer_ = nullptr;
    TimelineWidget* timeline_ = nullptr;
    ControlPanel* panel_ = nullptr;
    QListWidget* mediaList_ = nullptr;
    QLabel* mediaCount_ = nullptr;
    QComboBox* engineCombo_ = nullptr;
    QComboBox* zoomCombo_ = nullptr;
    std::vector<QToolButton*> modeButtons_;
    QToolButton* playButton_ = nullptr;
    QLabel* timecode_ = nullptr;
    QLabel* trimLabel_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QTableWidget* previewTable_ = nullptr;
    QTableWidget* exportTable_ = nullptr;
    QPushButton* pauseButton_ = nullptr;
    QPushButton* cancelExportButton_ = nullptr;
    QPlainTextEdit* logView_ = nullptr;
    QLabel* statusEngine_ = nullptr;
    QLabel* statusTelemetry_ = nullptr;
    QLabel* statusQueue_ = nullptr;
    QTimer* telemetryTimer_ = nullptr;
    QTimer* engineIdleTimer_ = nullptr;
    FrameStream* originalStream_ = nullptr;
    FrameStream* enhancedStream_ = nullptr;
    QPointer<FilmstripBuilder> filmstripBuilder_;
    QPointer<QMessageBox> failureBox_;
};

}  // namespace studio
