#include "compare_viewer.hpp"

#include <algorithm>
#include <cmath>

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>
#include <QWheelEvent>

#include "studio_theme.hpp"

namespace studio {

namespace {
constexpr double kMinZoom = 0.05;
constexpr double kMaxZoom = 16.0;
constexpr double kPaneGap = 4.0;
}  // namespace

CompareViewer::CompareViewer(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setAcceptDrops(true);
    setMinimumSize(320, 200);
    setFocusPolicy(Qt::StrongFocus);
    placeholder_ = tr("Drop videos here or click Import");
}

void CompareViewer::setOriginal(const QImage& image, const QSize& sourceSize) {
    const QSize before = referenceSize();
    original_ = image;
    if (!sourceSize.isEmpty()) {
        sourceSize_ = sourceSize;
    } else if (!image.isNull() && sourceSize_.isEmpty()) {
        sourceSize_ = image.size();
    }
    clampPan();
    update();
    if (referenceSize() != before) {
        emit zoomChanged(effectiveZoom(), fit_);
    }
}

void CompareViewer::setEnhanced(const QImage& image, const QString& label) {
    enhanced_ = image;
    enhancedLabel_ = label;
    enhancedHint_.clear();
    update();
}

void CompareViewer::clearEnhanced(const QString& hint) {
    enhanced_ = QImage();
    enhancedLabel_.clear();
    enhancedHint_ = hint;
    update();
}

void CompareViewer::clearAll(const QString& placeholder) {
    original_ = QImage();
    enhanced_ = QImage();
    sourceSize_ = QSize();
    enhancedLabel_.clear();
    enhancedHint_.clear();
    placeholder_ = placeholder;
    fit_ = true;
    pan_ = {};
    update();
    emit zoomChanged(effectiveZoom(), fit_);
}

void CompareViewer::setOverlayText(const QString& text) {
    overlay_ = text;
    update();
}

void CompareViewer::setMode(Mode mode) {
    mode_ = mode;
    clampPan();
    update();
    emit zoomChanged(effectiveZoom(), fit_);
}

void CompareViewer::zoomToFit() {
    fit_ = true;
    pan_ = {};
    update();
    emit zoomChanged(effectiveZoom(), fit_);
}

void CompareViewer::setZoom(double zoom) {
    fit_ = false;
    zoom_ = std::clamp(zoom, kMinZoom, kMaxZoom);
    clampPan();
    update();
    emit zoomChanged(effectiveZoom(), fit_);
}

QSize CompareViewer::referenceSize() const {
    if (!sourceSize_.isEmpty()) {
        return sourceSize_;
    }
    if (!original_.isNull()) {
        return original_.size();
    }
    return enhanced_.size();
}

QRectF CompareViewer::paneRect(int pane) const {
    const QRectF r = QRectF(rect()).adjusted(8, 8, -8, -8);
    if (mode_ != Mode::SideBySide) {
        return r;
    }
    const double w = (r.width() - kPaneGap) / 2.0;
    return pane == 0 ? QRectF(r.left(), r.top(), w, r.height())
                     : QRectF(r.left() + w + kPaneGap, r.top(), w, r.height());
}

double CompareViewer::fitZoomFor(const QRectF& pane) const {
    const QSize ref = referenceSize();
    if (ref.isEmpty() || pane.width() <= 1.0 || pane.height() <= 1.0) {
        return 1.0;
    }
    return std::min(pane.width() / ref.width(), pane.height() / ref.height());
}

double CompareViewer::effectiveZoom() const {
    return fit_ ? fitZoomFor(paneRect(0)) : zoom_;
}

QRectF CompareViewer::imageRect(const QRectF& pane) const {
    const QSize ref = referenceSize();
    if (ref.isEmpty()) {
        return {};
    }
    const double z = effectiveZoom();
    const QSizeF size(ref.width() * z, ref.height() * z);
    const QPointF centre = pane.center() + (fit_ ? QPointF() : pan_);
    return QRectF(centre.x() - size.width() / 2.0, centre.y() - size.height() / 2.0,
                  size.width(), size.height());
}

void CompareViewer::clampPan() {
    if (fit_) {
        pan_ = {};
        return;
    }
    const QRectF pane = paneRect(0);
    const QSize ref = referenceSize();
    if (ref.isEmpty()) {
        pan_ = {};
        return;
    }
    const double halfW = std::max(0.0, (ref.width() * zoom_ - pane.width()) / 2.0);
    const double halfH = std::max(0.0, (ref.height() * zoom_ - pane.height()) / 2.0);
    pan_.setX(std::clamp(pan_.x(), -halfW, halfW));
    pan_.setY(std::clamp(pan_.y(), -halfH, halfH));
}

void CompareViewer::drawImageInto(QPainter& p, const QImage& img, const QRectF& target,
                                  const QRectF& clip) const {
    if (img.isNull()) {
        return;
    }
    p.save();
    p.setClipRect(clip);
    // Above 200 % show crisp pixels so detail can be judged honestly.
    const bool smooth = effectiveZoom() * (static_cast<double>(referenceSize().width()) /
                                           std::max(1, img.width())) < 2.0;
    p.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
    p.drawImage(target, img);
    p.restore();
}

void CompareViewer::drawPill(QPainter& p, const QPointF& anchor, const QString& text,
                             bool alignRight) const {
    if (text.isEmpty()) {
        return;
    }
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.92);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    const QFontMetricsF fm(f);
    const QSizeF size(fm.horizontalAdvance(text) + 18.0, fm.height() + 8.0);
    QRectF r(alignRight ? anchor.x() - size.width() : anchor.x(), anchor.y(), size.width(),
             size.height());
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(10, 12, 16, 190));
    p.drawRoundedRect(r, size.height() / 2.0, size.height() / 2.0);
    p.setPen(QColor(235, 238, 245));
    p.drawText(r, Qt::AlignCenter, text);
}

void CompareViewer::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), theme::color(theme::Role::ViewerBg));

    const QSize ref = referenceSize();
    if (ref.isEmpty()) {
        p.setPen(theme::color(theme::Role::TextMuted));
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 1.25);
        p.setFont(f);
        const QRectF box = QRectF(rect()).adjusted(40, 40, -40, -40);
        QPen dash(theme::color(theme::Role::Border), 1.5, Qt::DashLine);
        p.setPen(dash);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(box, 14, 14);
        p.setPen(theme::color(theme::Role::TextMuted));
        p.drawText(box, Qt::AlignCenter, placeholder_);
        return;
    }

    const QString originalLabel = tr("Original");
    // Without a rendered frame the "enhanced" side shows the dimmed source;
    // say so rather than label the source as enhanced.
    const QString enhancedLabel = enhanced_.isNull()       ? tr("Not rendered")
                                  : enhancedLabel_.isEmpty() ? tr("Enhanced")
                                                             : enhancedLabel_;

    auto drawMissingEnhanced = [&](const QRectF& area) {
        if (!enhanced_.isNull() || enhancedHint_.isEmpty()) {
            return;
        }
        QFont f = font();
        p.setFont(f);
        p.setPen(QColor(220, 224, 232));
        QRectF box = area.adjusted(12, 12, -12, -12);
        QFontMetricsF fm(f);
        const QRectF textRect = fm.boundingRect(box, Qt::AlignCenter | Qt::TextWordWrap,
                                                enhancedHint_)
                                    .adjusted(-14, -10, 14, 10);
        p.setBrush(QColor(10, 12, 16, 200));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(textRect, 10, 10);
        p.setPen(QColor(220, 224, 232));
        p.drawText(box, Qt::AlignCenter | Qt::TextWordWrap, enhancedHint_);
    };

    switch (mode_) {
        case Mode::Original:
        case Mode::Enhanced: {
            const QRectF pane = paneRect(0);
            const QRectF target = imageRect(pane);
            const bool showEnhanced = mode_ == Mode::Enhanced;
            drawImageInto(p, showEnhanced ? enhanced_ : original_, target, pane);
            if (showEnhanced) {
                drawMissingEnhanced(pane);
            }
            drawPill(p, pane.topLeft() + QPointF(10, 10),
                     showEnhanced ? enhancedLabel : originalLabel, false);
            break;
        }
        case Mode::SideBySide: {
            for (int pane = 0; pane < 2; ++pane) {
                const QRectF area = paneRect(pane);
                p.fillRect(area, theme::color(theme::Role::ViewerBg).darker(115));
                drawImageInto(p, pane == 0 ? original_ : enhanced_, imageRect(area), area);
                if (pane == 1) {
                    drawMissingEnhanced(area);
                }
                drawPill(p, area.topLeft() + QPointF(10, 10),
                         pane == 0 ? originalLabel : enhancedLabel, false);
            }
            break;
        }
        case Mode::Split: {
            const QRectF pane = paneRect(0);
            const QRectF target = imageRect(pane);
            const double divX = target.left() + target.width() * split_;
            const double clampedX = std::clamp(divX, pane.left(), pane.right());
            const QRectF leftClip(pane.left(), pane.top(), clampedX - pane.left(), pane.height());
            const QRectF rightClip(clampedX, pane.top(), pane.right() - clampedX, pane.height());
            drawImageInto(p, original_, target, leftClip);
            if (!enhanced_.isNull()) {
                drawImageInto(p, enhanced_, target, rightClip);
            } else {
                drawImageInto(p, original_, target, rightClip);
                p.fillRect(rightClip.intersected(target), QColor(0, 0, 0, 150));
                drawMissingEnhanced(rightClip.intersected(target));
            }
            // Divider + handle
            const QColor accent = theme::color(theme::Role::Accent);
            p.setPen(QPen(QColor(255, 255, 255, 230), 2.0));
            p.drawLine(QPointF(clampedX, pane.top()), QPointF(clampedX, pane.bottom()));
            const QPointF handle(clampedX, pane.center().y());
            p.setBrush(accent);
            p.setPen(QPen(Qt::white, 2.0));
            p.drawEllipse(handle, 15, 15);
            p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath arrows;
            arrows.moveTo(handle + QPointF(-4, -5));
            arrows.lineTo(handle + QPointF(-9, 0));
            arrows.lineTo(handle + QPointF(-4, 5));
            arrows.moveTo(handle + QPointF(4, -5));
            arrows.lineTo(handle + QPointF(9, 0));
            arrows.lineTo(handle + QPointF(4, 5));
            p.setBrush(Qt::NoBrush);
            p.drawPath(arrows);
            drawPill(p, QPointF(clampedX - 10, pane.top() + 10), originalLabel, true);
            drawPill(p, QPointF(clampedX + 10, pane.top() + 10), enhancedLabel, false);
            break;
        }
    }

    if (!overlay_.isEmpty()) {
        QFont f = font();
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        const QFontMetricsF fm(f);
        const QSizeF size(fm.horizontalAdvance(overlay_) + 28.0, fm.height() + 14.0);
        const QRectF r(width() / 2.0 - size.width() / 2.0, height() - size.height() - 18.0,
                       size.width(), size.height());
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(10, 12, 16, 215));
        p.drawRoundedRect(r, 8, 8);
        p.setPen(QColor(240, 242, 248));
        p.drawText(r, Qt::AlignCenter, overlay_);
    }
}

bool CompareViewer::nearDivider(const QPointF& pos) const {
    if (mode_ != Mode::Split || referenceSize().isEmpty()) {
        return false;
    }
    const QRectF target = imageRect(paneRect(0));
    const double divX = target.left() + target.width() * split_;
    return std::abs(pos.x() - divX) < 14.0;
}

void CompareViewer::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        return;
    }
    lastMouse_ = event->position();
    if (nearDivider(event->position())) {
        draggingSplit_ = true;
    } else if (!fit_) {
        panning_ = true;
        setCursor(Qt::ClosedHandCursor);
    } else if (mode_ == Mode::Split) {
        // Click anywhere in fit mode moves the divider there.
        const QRectF target = imageRect(paneRect(0));
        if (target.width() > 0) {
            split_ = std::clamp((event->position().x() - target.left()) / target.width(), 0.0, 1.0);
            draggingSplit_ = true;
            update();
        }
    }
}

void CompareViewer::mouseMoveEvent(QMouseEvent* event) {
    const QPointF pos = event->position();
    if (draggingSplit_) {
        const QRectF target = imageRect(paneRect(0));
        if (target.width() > 0) {
            split_ = std::clamp((pos.x() - target.left()) / target.width(), 0.0, 1.0);
            update();
        }
        return;
    }
    if (panning_) {
        pan_ += pos - lastMouse_;
        lastMouse_ = pos;
        clampPan();
        update();
        return;
    }
    if (nearDivider(pos)) {
        setCursor(Qt::SplitHCursor);
    } else if (!fit_) {
        setCursor(Qt::OpenHandCursor);
    } else {
        unsetCursor();
    }
}

void CompareViewer::mouseReleaseEvent(QMouseEvent*) {
    draggingSplit_ = false;
    if (panning_) {
        panning_ = false;
        setCursor(fit_ ? Qt::ArrowCursor : Qt::OpenHandCursor);
    }
}

void CompareViewer::mouseDoubleClickEvent(QMouseEvent* event) {
    if (referenceSize().isEmpty()) {
        return;
    }
    if (fit_) {
        // Zoom to 100 % centred on the clicked point.
        const QRectF pane = paneRect(0);
        const QRectF target = imageRect(pane);
        const double before = effectiveZoom();
        const QPointF rel = (event->position() - target.center()) / before;
        fit_ = false;
        zoom_ = 1.0;
        pan_ = -rel * zoom_ + (event->position() - pane.center());
        clampPan();
        update();
        emit zoomChanged(effectiveZoom(), fit_);
    } else {
        zoomToFit();
    }
}

void CompareViewer::wheelEvent(QWheelEvent* event) {
    if (referenceSize().isEmpty()) {
        return;
    }
    const double steps = event->angleDelta().y() / 120.0;
    if (steps == 0.0) {
        return;
    }
    const QRectF pane = paneRect(0);
    const double before = effectiveZoom();
    const double after = std::clamp(before * std::pow(1.2, steps), kMinZoom, kMaxZoom);
    if (after <= fitZoomFor(pane) && steps < 0) {
        zoomToFit();
        return;
    }
    const QPointF mouse = event->position();
    const QPointF centre = pane.center() + (fit_ ? QPointF() : pan_);
    const QPointF rel = (mouse - centre) / before;
    fit_ = false;
    zoom_ = after;
    pan_ = mouse - pane.center() - rel * after;
    clampPan();
    update();
    emit zoomChanged(effectiveZoom(), fit_);
}

void CompareViewer::resizeEvent(QResizeEvent*) {
    clampPan();
    if (fit_) {
        emit zoomChanged(effectiveZoom(), fit_);
    }
}

void CompareViewer::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void CompareViewer::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths << url.toLocalFile();
        }
    }
    if (!paths.isEmpty()) {
        emit filesDropped(paths);
    }
}

}  // namespace studio
