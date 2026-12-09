#include "media_tools.hpp"

#include <algorithm>

#include <QPainter>
#include <QRegularExpression>

namespace studio {

namespace {

QStringList frameGrabArgs(const QString& path, double timeSec, int maxHeight) {
    QStringList args = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
                        QStringLiteral("error"), QStringLiteral("-nostdin")};
    if (timeSec > 0.0) {
        args << QStringLiteral("-ss") << QString::number(timeSec, 'f', 4);
    }
    args << QStringLiteral("-i") << path << QStringLiteral("-an") << QStringLiteral("-frames:v")
         << QStringLiteral("1");
    if (maxHeight > 0) {
        args << QStringLiteral("-vf")
             << QStringLiteral("scale=-2:'min(%1,ih)':flags=bicubic").arg(maxHeight);
    }
    args << QStringLiteral("-f") << QStringLiteral("image2pipe") << QStringLiteral("-c:v")
         << QStringLiteral("bmp") << QStringLiteral("-");
    return args;
}

}  // namespace

void grabFrameAsync(QObject* context,
                    const QString& path,
                    double timeSec,
                    int maxHeight,
                    std::function<void(const QImage&, const QString&)> done) {
    auto* proc = new QProcess(context);
    QObject::connect(
        proc, &QProcess::finished, context,
        [proc, done = std::move(done)](int exitCode, QProcess::ExitStatus status) {
            const QByteArray out = proc->readAllStandardOutput();
            const QString err = QString::fromLocal8Bit(proc->readAllStandardError()).trimmed();
            proc->deleteLater();
            QImage img;
            if (status == QProcess::NormalExit && exitCode == 0) {
                img.loadFromData(out, "BMP");
            }
            if (img.isNull()) {
                done(QImage(), err.isEmpty() ? QStringLiteral("ffmpeg could not decode a frame")
                                             : err);
                return;
            }
            done(img.convertToFormat(QImage::Format_RGB32), QString());
        });
    QObject::connect(proc, &QProcess::errorOccurred, context,
                     [proc](QProcess::ProcessError e) {
                         if (e == QProcess::FailedToStart) {
                             proc->deleteLater();
                         }
                     });
    proc->start(QStringLiteral("ffmpeg"), frameGrabArgs(path, timeSec, maxHeight));
}

// ── FilmstripBuilder ─────────────────────────────────────────────

FilmstripBuilder::FilmstripBuilder(const QString& path, double durationSec, int count,
                                   int thumbHeight, QObject* parent)
    : QObject(parent),
      path_(path),
      duration_(durationSec),
      count_(std::max(1, count)),
      thumbHeight_(std::max(16, thumbHeight)) {}

void FilmstripBuilder::start() {
    index_ = 0;
    grabNext();
}

void FilmstripBuilder::grabNext() {
    if (index_ >= count_) {
        emit finished(strip_);
        return;
    }
    const double t = duration_ > 0.0
        ? duration_ * (static_cast<double>(index_) + 0.5) / static_cast<double>(count_)
        : 0.0;
    QPointer<FilmstripBuilder> self(this);
    grabFrameAsync(this, path_, t, thumbHeight_, [self](const QImage& img, const QString&) {
        if (!self) {
            return;
        }
        if (!img.isNull()) {
            if (self->strip_.isNull()) {
                self->strip_ = QImage(img.width() * self->count_, img.height(),
                                      QImage::Format_RGB32);
                self->strip_.fill(Qt::black);
            }
            QPainter p(&self->strip_);
            p.drawImage(self->index_ * (self->strip_.width() / self->count_), 0, img);
        }
        ++self->index_;
        self->grabNext();
    });
}

// ── FrameStream ──────────────────────────────────────────────────

FrameStream::FrameStream(QObject* parent) : QObject(parent) {}

FrameStream::~FrameStream() {
    stop();
}

void FrameStream::start(const QString& path, double startSec, QSize size, double fps) {
    stop();
    size_ = QSize(std::max(2, size.width() - size.width() % 2),
                  std::max(2, size.height() - size.height() % 2));
    startSec_ = std::max(0.0, startSec);
    fps_ = fps > 0.0 ? fps : 30.0;
    frameIndex_ = 0;
    buffer_.clear();

    process_ = new QProcess(this);
    process_->setReadChannel(QProcess::StandardOutput);
    connect(process_, &QProcess::readyReadStandardOutput, this, &FrameStream::onReadyRead);
    connect(process_, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        onReadyRead();
        emit ended();
    });
    QStringList args = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
                        QStringLiteral("error"), QStringLiteral("-nostdin"),
                        QStringLiteral("-re")};
    if (startSec_ > 0.0) {
        args << QStringLiteral("-ss") << QString::number(startSec_, 'f', 4);
    }
    args << QStringLiteral("-i") << path << QStringLiteral("-an") << QStringLiteral("-vf")
         << QStringLiteral("scale=%1:%2:flags=bilinear").arg(size_.width()).arg(size_.height())
         << QStringLiteral("-f") << QStringLiteral("rawvideo") << QStringLiteral("-pix_fmt")
         << QStringLiteral("rgb24") << QStringLiteral("-");
    process_->start(QStringLiteral("ffmpeg"), args);
}

void FrameStream::stop() {
    if (process_ == nullptr) {
        return;
    }
    process_->disconnect(this);
    if (process_->state() != QProcess::NotRunning) {
        process_->kill();
        process_->waitForFinished(500);
    }
    process_->deleteLater();
    process_ = nullptr;
    buffer_.clear();
}

bool FrameStream::isRunning() const {
    return process_ != nullptr && process_->state() != QProcess::NotRunning;
}

void FrameStream::onReadyRead() {
    if (process_ == nullptr) {
        return;
    }
    buffer_.append(process_->readAllStandardOutput());
    const qsizetype frameBytes =
        static_cast<qsizetype>(size_.width()) * size_.height() * 3;
    // Only the newest complete frame is shown; older ones are dropped.
    QImage latest;
    double latestTime = 0.0;
    while (buffer_.size() >= frameBytes) {
        QImage img(reinterpret_cast<const uchar*>(buffer_.constData()), size_.width(),
                   size_.height(), size_.width() * 3, QImage::Format_RGB888);
        latest = img.copy();
        latestTime = startSec_ + static_cast<double>(frameIndex_) / fps_;
        ++frameIndex_;
        buffer_.remove(0, frameBytes);
    }
    if (!latest.isNull()) {
        emit frameReady(latest, latestTime);
    }
}

// ── Encoders ─────────────────────────────────────────────────────

QStringList availableFfmpegEncoders() {
    static QStringList cached = [] {
        QStringList out;
        QProcess p;
        p.start(QStringLiteral("ffmpeg"),
                {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
        if (!p.waitForFinished(5000)) {
            p.kill();
            return out;
        }
        const QString text = QString::fromLocal8Bit(p.readAllStandardOutput());
        static const QRegularExpression line(QStringLiteral("^\\s*V[A-Z.]{5}\\s+(\\S+)"));
        for (const QString& l : text.split(QLatin1Char('\n'))) {
            const auto m = line.match(l);
            if (m.hasMatch()) {
                out << m.captured(1);
            }
        }
        return out;
    }();
    return cached;
}

}  // namespace studio
