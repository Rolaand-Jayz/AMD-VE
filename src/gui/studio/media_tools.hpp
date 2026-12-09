#pragma once

#include <functional>

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>

namespace studio {

// ─────────────────────────────────────────────────────────────────
// FFmpeg-backed helpers for the viewer and timeline. They run ffmpeg
// through QProcess so nothing blocks the UI thread and every request
// can be cancelled by deleting its owner.
// ─────────────────────────────────────────────────────────────────

/// Grab one frame at `timeSec`. `maxHeight` <= 0 keeps full resolution.
/// `done` runs on the UI thread with a null image on failure. The request
/// is dropped silently when `context` is destroyed first.
void grabFrameAsync(QObject* context,
                    const QString& path,
                    double timeSec,
                    int maxHeight,
                    std::function<void(const QImage&, const QString& error)> done);

/// Builds a strip of `count` thumbnails across the file, one ffmpeg seek
/// per thumbnail, and reports the composed strip when finished.
class FilmstripBuilder final : public QObject {
    Q_OBJECT
  public:
    FilmstripBuilder(const QString& path, double durationSec, int count, int thumbHeight,
                     QObject* parent = nullptr);
    void start();

  signals:
    void finished(const QImage& strip);

  private:
    void grabNext();

    QString path_;
    double duration_ = 0.0;
    int count_ = 0;
    int thumbHeight_ = 0;
    int index_ = 0;
    QImage strip_;
};

/// Real-time decode of a file from a start time, scaled to a fixed size.
/// Emits frames paced at the source frame rate (ffmpeg `-re`).
class FrameStream final : public QObject {
    Q_OBJECT
  public:
    explicit FrameStream(QObject* parent = nullptr);
    ~FrameStream() override;

    /// Start decoding `path` at `startSec`, scaled to `size` (even dims).
    void start(const QString& path, double startSec, QSize size, double fps);
    void stop();
    bool isRunning() const;

  signals:
    /// `timeSec` is the position of the frame in the file.
    void frameReady(const QImage& frame, double timeSec);
    void ended();

  private:
    void onReadyRead();

    QProcess* process_ = nullptr;
    QByteArray buffer_;
    QSize size_;
    double startSec_ = 0.0;
    double fps_ = 30.0;
    qint64 frameIndex_ = 0;
};

/// Video encoders this ffmpeg build offers (names as used by -c:v).
QStringList availableFfmpegEncoders();

}  // namespace studio
