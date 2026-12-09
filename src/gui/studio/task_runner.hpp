#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <QDateTime>
#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QProcess>
#include <QString>

#include "ave/job.hpp"
#include "ave/source_prep.hpp"

namespace ave {
class VideoProcessor;
}

namespace studio {

// One render: optional FFmpeg source pass(es) → enhancement pipeline →
// optional FFmpeg finishing pass. Used for both previews and exports.
struct RenderTask {
    QString id;
    QString label;                  // for log lines
    QString inputPath;
    ave::SourcePrepOptions prep;    // applied when prep.needed()
    ave::VideoJob job;              // stages, filters, backend, encode
    QString outputPath;             // final file
    std::string finishingFilter;    // empty = no finishing pass
    QString workDir;                // scratch, removed afterwards
    double expectedDurationSec = 0; // length of the output, for progress
};

class TaskRunner final : public QObject {
    Q_OBJECT
  public:
    explicit TaskRunner(QObject* parent = nullptr);
    ~TaskRunner() override;

    bool start(const RenderTask& task, QString& error);
    void cancel();
    void setPaused(bool paused);
    bool isPaused() const { return paused_; }
    bool isRunning() const { return running_; }
    /// For a render that did not stop in time when the window closes: drops
    /// it without waiting, removing its unfinished output and scratch folder.
    void abandon();
    /// True when a process with this id exists (also one of another user).
    static bool processExists(qint64 pid);
    /// Frees the engine kept loaded between renders (GPU memory included).
    void releaseEngine();
    bool engineLoaded() const;
    const RenderTask& task() const { return task_; }

  signals:
    /// `fraction` covers the whole task (0..1); `phase` is a short label.
    void progress(double fraction, const QString& phase, const QString& message);
    void liveFrame(const QImage& frame);
    void logLine(const QString& line);
    void finished(bool ok, bool cancelled, const QString& error);

  private:
    enum class Phase { Prep, Process, Finish };
    void runPrepPass(std::size_t index);
    void startProcessing(const QString& inputPath);
    void runFinishingPass(const QString& inputPath);
    void runFfmpeg(const std::vector<std::string>& argv, Phase phase,
                   std::function<void()> onSuccess);
    void reportPhase(Phase phase, double phaseFraction, const QString& message);
    void finish(bool ok, const QString& error);
    void removeUnfinishedOutput();
    void cleanup();

    RenderTask task_;
    ave::SourcePrepPlan plan_;
    bool running_ = false;
    bool paused_ = false;
    bool cancelled_ = false;
    // The output file as it was before this render, so a failed render only
    // removes what it wrote itself.
    bool outputExistedBefore_ = false;
    QDateTime outputModifiedBefore_;
    qint64 outputSizeBefore_ = 0;
    QProcess* process_ = nullptr;
    QByteArray stdoutBuffer_;
    QString stderrTail_;
    std::shared_ptr<std::atomic<bool>> cancelFlag_;
    std::shared_ptr<std::atomic<bool>> pauseFlag_;
    std::shared_ptr<std::atomic<bool>> alive_;
    // Long-lived so the engine and its loaded models carry over between
    // renders; shared with the render thread, which may outlive this object.
    std::shared_ptr<ave::VideoProcessor> processor_;
    double prepWeight_ = 0.0;
    double finishWeight_ = 0.0;
    std::size_t prepPassIndex_ = 0;
};

}  // namespace studio
