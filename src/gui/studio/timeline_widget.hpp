#pragma once

#include <vector>

#include <QImage>
#include <QWidget>

namespace studio {

// ─────────────────────────────────────────────────────────────────
// TimelineWidget — scrub bar under the viewer.
// Shows a thumbnail filmstrip, a time ruler, the trim range (in/out
// handles, outside is dimmed), rendered preview ranges and the
// playhead. Click/drag to seek, drag the brackets to trim.
// ─────────────────────────────────────────────────────────────────
class TimelineWidget final : public QWidget {
    Q_OBJECT
  public:
    struct Range {
        double start = 0.0;
        double end = 0.0;
        bool active = false;   // the preview currently compared
        double progress = 1.0; // < 1 while rendering
    };

    explicit TimelineWidget(QWidget* parent = nullptr);

    void setDuration(double seconds, double fps);
    void setFilmstrip(const QImage& strip);
    void setPosition(double seconds);
    void setTrim(double in, double out);
    void setRanges(const std::vector<Range>& ranges);
    void clear();

    double position() const { return position_; }
    double trimIn() const { return in_; }
    double trimOut() const { return out_; }
    double duration() const { return duration_; }

    QSize sizeHint() const override { return {600, 92}; }
    QSize minimumSizeHint() const override { return {200, 92}; }

  signals:
    void seekRequested(double seconds);
    void scrubbing(bool active);
    void trimChanged(double in, double out);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

  private:
    enum class Drag { None, Seek, In, Out };
    QRectF trackRect() const;
    double xToTime(double x) const;
    double timeToX(double t) const;

    double duration_ = 0.0;
    double fps_ = 0.0;
    double position_ = 0.0;
    double in_ = 0.0;
    double out_ = 0.0;
    QImage filmstrip_;
    std::vector<Range> ranges_;
    Drag drag_ = Drag::None;
};

}  // namespace studio
