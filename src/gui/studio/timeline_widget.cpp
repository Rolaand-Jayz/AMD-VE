#include "timeline_widget.hpp"

#include <algorithm>
#include <cmath>

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "clip_settings.hpp"
#include "studio_theme.hpp"

namespace studio {

namespace {
constexpr double kRulerH = 18.0;
constexpr double kSidePad = 14.0;
constexpr double kHandleGrab = 9.0;
}  // namespace

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(92);
}

void TimelineWidget::setDuration(double seconds, double fps) {
    duration_ = std::max(0.0, seconds);
    fps_ = fps;
    in_ = 0.0;
    out_ = duration_;
    position_ = std::clamp(position_, 0.0, duration_);
    update();
}

void TimelineWidget::setFilmstrip(const QImage& strip) {
    filmstrip_ = strip;
    update();
}

void TimelineWidget::setPosition(double seconds) {
    position_ = std::clamp(seconds, 0.0, duration_);
    update();
}

void TimelineWidget::setTrim(double in, double out) {
    in_ = std::clamp(in, 0.0, duration_);
    out_ = std::clamp(out <= 0.0 ? duration_ : out, in_, duration_);
    update();
}

void TimelineWidget::setRanges(const std::vector<Range>& ranges) {
    ranges_ = ranges;
    update();
}

void TimelineWidget::clear() {
    duration_ = 0.0;
    position_ = 0.0;
    in_ = out_ = 0.0;
    filmstrip_ = QImage();
    ranges_.clear();
    update();
}

QRectF TimelineWidget::trackRect() const {
    return QRectF(kSidePad, kRulerH + 4.0, width() - 2 * kSidePad, height() - kRulerH - 12.0);
}

double TimelineWidget::timeToX(double t) const {
    const QRectF r = trackRect();
    if (duration_ <= 0.0) {
        return r.left();
    }
    return r.left() + r.width() * (t / duration_);
}

double TimelineWidget::xToTime(double x) const {
    const QRectF r = trackRect();
    if (r.width() <= 0.0 || duration_ <= 0.0) {
        return 0.0;
    }
    return std::clamp((x - r.left()) / r.width(), 0.0, 1.0) * duration_;
}

void TimelineWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), theme::color(theme::Role::PanelBg));

    const QRectF track = trackRect();
    const QColor muted = theme::color(theme::Role::TextMuted);

    if (duration_ <= 0.0) {
        p.setPen(QColor(0x26, 0x28, 0x2e));
        p.setBrush(QColor(0x1f, 0x20, 0x24));
        p.drawRoundedRect(track, 6, 6);
        p.setPen(muted);
        p.drawText(track, Qt::AlignCenter, tr("No video selected"));
        return;
    }

    // Ruler ticks: pick a step that leaves ~80 px between labels.
    static const double steps[] = {0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600};
    double step = steps[std::size(steps) - 1];
    for (double s : steps) {
        if (track.width() * (s / duration_) >= 80.0) {
            step = s;
            break;
        }
    }
    QFont small = font();
    small.setPointSizeF(small.pointSizeF() * 0.82);
    p.setFont(small);
    for (double t = 0.0; t <= duration_ + 1e-6; t += step) {
        const double x = timeToX(t);
        p.setPen(QColor(0x3a, 0x3d, 0x44));
        p.drawLine(QPointF(x, kRulerH - 4), QPointF(x, kRulerH + 2));
        p.setPen(muted);
        p.drawText(QRectF(x + 3, 0, 80, kRulerH - 2), Qt::AlignLeft | Qt::AlignVCenter,
                   formatTimecode(t));
    }

    // Filmstrip
    QPainterPath clip;
    clip.addRoundedRect(track, 6, 6);
    p.save();
    p.setClipPath(clip);
    p.fillRect(track, QColor(0x1f, 0x20, 0x24));
    if (!filmstrip_.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(track, filmstrip_);
    }
    // Dim outside the trim range
    const double inX = timeToX(in_);
    const double outX = timeToX(out_);
    p.fillRect(QRectF(track.left(), track.top(), inX - track.left(), track.height()),
               QColor(0, 0, 0, 170));
    p.fillRect(QRectF(outX, track.top(), track.right() - outX, track.height()),
               QColor(0, 0, 0, 170));
    p.restore();

    // Preview ranges, drawn as bars along the bottom of the track.
    for (const auto& range : ranges_) {
        const double x0 = timeToX(range.start);
        const double x1 = std::max(x0 + 3.0, timeToX(range.end));
        const QRectF bar(x0, track.bottom() - 6, x1 - x0, 6);
        QColor c = theme::color(theme::Role::PreviewRange);
        c.setAlpha(range.active ? 255 : 150);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(c.red(), c.green(), c.blue(), 60));
        p.drawRect(bar);
        p.setBrush(c);
        p.drawRect(QRectF(bar.left(), bar.top(), bar.width() * std::clamp(range.progress, 0.0, 1.0),
                          bar.height()));
        if (range.active) {
            p.setPen(QPen(c, 1.5));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(x0, track.top(), x1 - x0, track.height()));
        }
    }

    // Trim range outline and handles
    const QColor accent = theme::color(theme::Role::Accent);
    p.setPen(QPen(accent, 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawLine(QPointF(inX, track.top()), QPointF(outX, track.top()));
    p.drawLine(QPointF(inX, track.bottom()), QPointF(outX, track.bottom()));
    for (const double x : {inX, outX}) {
        const bool isIn = x == inX;
        QRectF handle(isIn ? x - 7.0 : x, track.top() - 1, 7.0, track.height() + 2);
        QPainterPath path;
        path.addRoundedRect(handle, 3, 3);
        p.fillPath(path, accent);
        p.setPen(QPen(QColor(255, 255, 255, 200), 1.2));
        p.drawLine(QPointF(handle.center().x(), handle.center().y() - 6),
                   QPointF(handle.center().x(), handle.center().y() + 6));
    }

    // Playhead
    const double px = timeToX(position_);
    p.setPen(QPen(Qt::white, 2.0));
    p.drawLine(QPointF(px, kRulerH - 2), QPointF(px, track.bottom() + 3));
    QPainterPath head;
    head.moveTo(px - 6, kRulerH - 8);
    head.lineTo(px + 6, kRulerH - 8);
    head.lineTo(px, kRulerH);
    head.closeSubpath();
    p.fillPath(head, Qt::white);
}

void TimelineWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || duration_ <= 0.0) {
        return;
    }
    const double x = event->position().x();
    if (std::abs(x - (timeToX(in_) - 3.5)) <= kHandleGrab) {
        drag_ = Drag::In;
    } else if (std::abs(x - (timeToX(out_) + 3.5)) <= kHandleGrab) {
        drag_ = Drag::Out;
    } else {
        drag_ = Drag::Seek;
        emit scrubbing(true);
        position_ = xToTime(x);
        emit seekRequested(position_);
    }
    update();
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* event) {
    const double x = event->position().x();
    const double minLen = fps_ > 0.0 ? 1.0 / fps_ : 0.05;
    switch (drag_) {
        case Drag::None:
            if (duration_ > 0.0 && (std::abs(x - (timeToX(in_) - 3.5)) <= kHandleGrab ||
                                    std::abs(x - (timeToX(out_) + 3.5)) <= kHandleGrab)) {
                setCursor(Qt::SizeHorCursor);
            } else {
                unsetCursor();
            }
            return;
        case Drag::Seek:
            position_ = xToTime(x);
            emit seekRequested(position_);
            break;
        case Drag::In:
            in_ = std::clamp(xToTime(x), 0.0, out_ - minLen);
            emit trimChanged(in_, out_);
            break;
        case Drag::Out:
            out_ = std::clamp(xToTime(x), in_ + minLen, duration_);
            emit trimChanged(in_, out_);
            break;
    }
    update();
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent*) {
    if (drag_ == Drag::Seek) {
        emit scrubbing(false);
    }
    drag_ = Drag::None;
}

}  // namespace studio
