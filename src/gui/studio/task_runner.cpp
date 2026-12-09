#include "task_runner.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <thread>

#ifdef __linux__
#  include <sys/prctl.h>
#  include <unistd.h>
#endif

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>

#include "ave/video_processor.hpp"

namespace studio {

namespace {

QStringList toArgs(const std::vector<std::string>& argv) {
    QStringList out;
    for (std::size_t i = 1; i < argv.size(); ++i) {
        out << QString::fromStdString(argv[i]);
    }
    return out;
}

}  // namespace

TaskRunner::TaskRunner(QObject* parent)
    : QObject(parent), processor_(std::make_shared<ave::VideoProcessor>()) {
    processor_->setKeepBackendLoaded(true);
}

void TaskRunner::releaseEngine() {
    processor_->releaseBackend();
}

bool TaskRunner::engineLoaded() const {
    return processor_->hasLoadedBackend();
}

TaskRunner::~TaskRunner() {
    if (running_) {
        cancel();
    }
    if (alive_) {
        alive_->store(false);
    }
}

bool TaskRunner::start(const RenderTask& task, QString& error) {
    if (running_) {
        error = tr("Another render is already running.");
        return false;
    }
    task_ = task;
    cancelled_ = false;
    paused_ = false;
    stderrTail_.clear();
    cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
    pauseFlag_ = std::make_shared<std::atomic<bool>>(false);
    if (alive_) {
        alive_->store(false);
    }
    alive_ = std::make_shared<std::atomic<bool>>(true);

    if (!QDir().mkpath(task_.workDir)) {
        error = tr("Cannot create working folder %1").arg(task_.workDir);
        return false;
    }
    if (const QString outDir = QFileInfo(task_.outputPath).absolutePath(); !QDir().mkpath(outDir)) {
        error = tr("Cannot create output folder %1").arg(outDir);
        return false;
    }

    // Names this process as the folder's owner, so a later start of Studio
    // can tell a folder in use from one a crash left behind.
    if (QFile owner(task_.workDir + QStringLiteral("/owner.pid")); owner.open(QIODevice::WriteOnly)) {
        owner.write(QByteArray::number(QCoreApplication::applicationPid()));
    }

    const QFileInfo outputBefore(task_.outputPath);
    outputExistedBefore_ = outputBefore.exists();
    outputModifiedBefore_ = outputBefore.lastModified();
    outputSizeBefore_ = outputBefore.size();

    const bool prep = task_.prep.needed();
    prepWeight_ = prep ? (task_.prep.stabilize ? 0.20 : 0.08) : 0.0;
    finishWeight_ = task_.finishingFilter.empty() ? 0.0 : 0.10;

    running_ = true;
    if (prep) {
        std::string err;
        const std::string prepOut = (task_.workDir + QStringLiteral("/source.mkv")).toStdString();
        if (!ave::buildSourcePrepPlan(task_.inputPath.toStdString(), prepOut,
                                      task_.workDir.toStdString(), task_.prep, plan_, err)) {
            running_ = false;
            error = QString::fromStdString(err);
            cleanup();
            return false;
        }
        emit logLine(tr("%1: preparing source (trim/stabilize/deinterlace)").arg(task_.label));
        runPrepPass(0);
    } else {
        startProcessing(task_.inputPath);
    }
    return true;
}

void TaskRunner::cancel() {
    if (!running_) {
        return;
    }
    cancelled_ = true;
    if (cancelFlag_) {
        cancelFlag_->store(true);
    }
    if (pauseFlag_) {
        pauseFlag_->store(false);
    }
    if (process_ != nullptr && process_->state() != QProcess::NotRunning) {
        const qint64 pid = process_->processId();
        if (pid > 0 && paused_) {
            ::kill(static_cast<pid_t>(pid), SIGCONT);
        }
        process_->kill();
    }
    paused_ = false;
}

void TaskRunner::setPaused(bool paused) {
    if (!running_ || paused == paused_) {
        return;
    }
    paused_ = paused;
    if (pauseFlag_) {
        pauseFlag_->store(paused);
    }
    if (process_ != nullptr && process_->state() != QProcess::NotRunning) {
        const qint64 pid = process_->processId();
        if (pid > 0) {
            ::kill(static_cast<pid_t>(pid), paused ? SIGSTOP : SIGCONT);
        }
    }
    emit logLine(paused ? tr("%1: paused").arg(task_.label) : tr("%1: resumed").arg(task_.label));
}

void TaskRunner::reportPhase(Phase phase, double phaseFraction, const QString& message) {
    phaseFraction = std::clamp(phaseFraction, 0.0, 1.0);
    const double processWeight = 1.0 - prepWeight_ - finishWeight_;
    double overall = 0.0;
    QString label;
    switch (phase) {
        case Phase::Prep:
            overall = prepWeight_ * phaseFraction;
            label = tr("Preparing");
            break;
        case Phase::Process:
            overall = prepWeight_ + processWeight * phaseFraction;
            label = tr("Enhancing");
            break;
        case Phase::Finish:
            overall = prepWeight_ + processWeight + finishWeight_ * phaseFraction;
            label = tr("Finishing");
            break;
    }
    emit progress(overall, label, message);
}

void TaskRunner::runFfmpeg(const std::vector<std::string>& argv, Phase phase,
                           std::function<void()> onSuccess) {
    stdoutBuffer_.clear();
    stderrTail_.clear();
    process_ = new QProcess(this);
    auto* proc = process_;
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc, phase]() {
        stdoutBuffer_.append(proc->readAllStandardOutput());
        qsizetype nl = 0;
        while ((nl = stdoutBuffer_.indexOf('\n')) >= 0) {
            const std::string line = stdoutBuffer_.left(nl).trimmed().toStdString();
            stdoutBuffer_.remove(0, nl + 1);
            double seconds = 0.0;
            if (ave::parseFfmpegProgressSeconds(line, seconds) && task_.expectedDurationSec > 0) {
                double frac = seconds / task_.expectedDurationSec;
                if (phase == Phase::Prep && plan_.passes.size() > 1) {
                    frac = (static_cast<double>(prepPassIndex_) + frac) /
                           static_cast<double>(plan_.passes.size());
                }
                QString msg;
                if (phase == Phase::Prep) {
                    msg = task_.prep.stabilize && prepPassIndex_ + 1 < plan_.passes.size()
                              ? tr("Analysing camera motion…")
                              : tr("Preparing source…");
                } else {
                    msg = tr("Applying grain and encoding…");
                }
                reportPhase(phase, frac, msg);
            }
        }
    });
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
        stderrTail_ += QString::fromLocal8Bit(proc->readAllStandardError());
        if (stderrTail_.size() > 4000) {
            stderrTail_ = stderrTail_.right(4000);
        }
    });
    connect(proc, &QProcess::finished, this,
            [this, proc, onSuccess = std::move(onSuccess)](int code, QProcess::ExitStatus status) {
                proc->deleteLater();
                if (process_ == proc) {
                    process_ = nullptr;
                }
                if (cancelled_) {
                    finish(false, QString());
                    return;
                }
                if (status != QProcess::NormalExit || code != 0) {
                    const QString tail = stderrTail_.trimmed().section(QLatin1Char('\n'), -4);
                    finish(false, tr("FFmpeg failed (exit %1): %2").arg(code).arg(tail));
                    return;
                }
                onSuccess();
            });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            proc->deleteLater();
            if (process_ == proc) {
                process_ = nullptr;
            }
            finish(false, tr("Could not start ffmpeg. Is it installed and on PATH?"));
        }
    });
    // A pass that starts while the render is paused (the pause came during
    // the step before it) stays stopped until the render is resumed.
    connect(proc, &QProcess::started, this, [this, proc]() {
        if (paused_ && process_ == proc && proc->processId() > 0) {
            ::kill(static_cast<pid_t>(proc->processId()), SIGSTOP);
        }
    });
#ifdef __linux__
    // The pass ends with this app. One that was paused when the app crashed
    // or was killed would otherwise stay stopped for good, holding its files.
    const pid_t parent = ::getpid();
    proc->setChildProcessModifier([parent]() {
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parent) {
            ::_exit(127);  // the app went away before the request took effect
        }
    });
#endif
    proc->start(QString::fromStdString(argv.front()), toArgs(argv));
}

void TaskRunner::runPrepPass(std::size_t index) {
    prepPassIndex_ = index;
    if (index >= plan_.passes.size()) {
        startProcessing(task_.workDir + QStringLiteral("/source.mkv"));
        return;
    }
    runFfmpeg(plan_.passes[index], Phase::Prep, [this, index]() { runPrepPass(index + 1); });
}

void TaskRunner::startProcessing(const QString& inputPath) {
    ave::VideoJob job = task_.job;
    job.inputPath = inputPath.toStdString();
    const bool finishing = !task_.finishingFilter.empty();
    const QString processedPath =
        finishing ? task_.workDir + QStringLiteral("/enhanced.mkv") : task_.outputPath;
    job.outputPath = processedPath.toStdString();
    if (finishing) {
        // Lossless hand-off to the finishing pass.
        job.encode.codec = "ffv1";
        job.encode.profile.clear();
        job.encode.preset = "medium";
    }
    job.cancelFlag = cancelFlag_.get();
    job.pauseFlag = pauseFlag_.get();

    QPointer<TaskRunner> self(this);
    auto alive = alive_;
    job.progressCb = [self, alive](int overall, int /*taskPct*/, const std::string& msg) {
        if (!alive->load()) return;
        const QString qmsg = QString::fromStdString(msg);
        QMetaObject::invokeMethod(self, [self, overall, qmsg]() {
            if (self && self->running_) {
                self->reportPhase(Phase::Process, overall / 100.0, qmsg);
            }
        }, Qt::QueuedConnection);
    };
    job.framePreviewCb = [self, alive](const std::uint8_t* rgb, int width, int height) {
        if (!alive->load()) return;
        QImage img(rgb, width, height, width * 3, QImage::Format_RGB888);
        QImage copy = img.copy();
        QMetaObject::invokeMethod(self, [self, copy]() {
            if (self && self->running_) {
                emit self->liveFrame(copy);
            }
        }, Qt::QueuedConnection);
    };

    emit logLine(tr("%1: enhancement pipeline started").arg(task_.label));
    reportPhase(Phase::Process, 0.0, tr("Starting enhancement pipeline…"));
    auto cancelFlag = cancelFlag_;
    auto pauseFlag = pauseFlag_;
    std::thread([self, alive, job, cancelFlag, pauseFlag, finishing, processedPath,
                 processor = processor_]() {
        std::string error;
        const bool ok = processor->process(job, error);
        if (!alive->load()) return;
        const QString qerr = QString::fromStdString(error);
        QMetaObject::invokeMethod(self, [self, ok, qerr, finishing, processedPath]() {
            if (!self || !self->running_) return;
            if (self->cancelled_) {
                self->finish(false, QString());
            } else if (!ok) {
                self->finish(false, qerr.isEmpty() ? tr("Enhancement failed.") : qerr);
            } else if (finishing) {
                self->runFinishingPass(processedPath);
            } else {
                self->finish(true, QString());
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void TaskRunner::runFinishingPass(const QString& inputPath) {
    emit logLine(tr("%1: finishing pass (grain + final encode)").arg(task_.label));
    const auto argv = ave::buildFinishingPassArgs(inputPath.toStdString(),
                                                  task_.outputPath.toStdString(),
                                                  task_.finishingFilter, task_.job.encode);
    runFfmpeg(argv, Phase::Finish, [this]() { finish(true, QString()); });
}

void TaskRunner::removeUnfinishedOutput() {
    // Don't leave a half-written output behind. A file that was already
    // there and that this render never got to touch stays.
    const QFileInfo outputNow(task_.outputPath);
    const bool untouched = outputExistedBefore_ && outputNow.exists()
        && outputNow.lastModified() == outputModifiedBefore_
        && outputNow.size() == outputSizeBefore_;
    if (!untouched) {
        QFile::remove(task_.outputPath);
    }
}

void TaskRunner::abandon() {
    if (!running_) {
        return;
    }
    cancel();
    if (alive_) {
        alive_->store(false);  // the render thread's late callbacks are ignored
    }
    if (process_ != nullptr) {
        process_->disconnect(this);
        process_->waitForFinished(2000);
    }
    running_ = false;
    paused_ = false;
    removeUnfinishedOutput();
    cleanup();
}

bool TaskRunner::processExists(qint64 pid) {
    if (pid <= 0) {
        return false;
    }
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
}

void TaskRunner::finish(bool ok, const QString& error) {
    if (!running_) {
        return;
    }
    running_ = false;
    paused_ = false;
    const bool wasCancelled = cancelled_;
    if (!ok) {
        removeUnfinishedOutput();
    } else {
        reportPhase(Phase::Finish, 1.0, tr("Done"));
    }
    cleanup();
    emit finished(ok, wasCancelled, error);
}

void TaskRunner::cleanup() {
    if (!task_.workDir.isEmpty()) {
        QDir(task_.workDir).removeRecursively();
    }
}

}  // namespace studio
