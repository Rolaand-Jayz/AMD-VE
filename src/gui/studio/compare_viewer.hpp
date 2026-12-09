#pragma once

#include <QImage>
#include <QPointF>
#include <QString>
#include <QWidget>

namespace studio {

// ─────────────────────────────────────────────────────────────────
// CompareViewer — before/after preview surface.
//   • Split: one picture, original left of a draggable divider and the
//     enhanced result to the right.
//   • Side by side: two panes sharing zoom and pan.
//   • Original / Enhanced: one side only.
// Zoom is relative to source pixels (1.0 = 100 %); "fit" scales to the
// widget. Wheel zooms around the cursor, drag pans, double-click toggles
// fit ↔ 100 %. The enhanced image is drawn into the same rectangle as the
// original, so an upscaled result lines up pixel-for-pixel on screen.
// ─────────────────────────────────────────────────────────────────
class CompareViewer final : public QWidget {
    Q_OBJECT
  public:
    enum class Mode { Split, SideBySide, Original, Enhanced };

    explicit CompareViewer(QWidget* parent = nullptr);

    void setOriginal(const QImage& image, const QSize& sourceSize = {});
    void setEnhanced(const QImage& image, const QString& label = QString());
    void clearEnhanced(const QString& hint = QString());
    void clearAll(const QString& placeholder);
    void setOverlayText(const QString& text);  // empty hides it

    void setMode(Mode mode);
    Mode mode() const { return mode_; }

    void zoomToFit();
    void setZoom(double zoom);  // 1.0 = 100 % of source pixels
    double effectiveZoom() const;
    bool isFit() const { return fit_; }

  signals:
    void zoomChanged(double zoom, bool fit);
    void filesDropped(const QStringList& paths);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

  private:
    QSize referenceSize() const;
    QRectF paneRect(int pane) const;   // pane area: 0 = whole/left, 1 = right
    QRectF imageRect(const QRectF& pane) const;
    double fitZoomFor(const QRectF& pane) const;
    void clampPan();
    void drawPill(QPainter& p, const QPointF& anchor, const QString& text, bool alignRight) const;
    void drawImageInto(QPainter& p, const QImage& img, const QRectF& target,
                       const QRectF& clip) const;
    bool nearDivider(const QPointF& pos) const;

    QImage original_;
    QImage enhanced_;
    QSize sourceSize_;
    QString enhancedLabel_;
    QString enhancedHint_;
    QString placeholder_;
    QString overlay_;
    Mode mode_ = Mode::Split;
    bool fit_ = true;
    double zoom_ = 1.0;
    QPointF pan_;           // offset of the image centre from the pane centre, in widget px
    double split_ = 0.5;    // divider position across the image (0..1)
    bool draggingSplit_ = false;
    bool panning_ = false;
    QPointF lastMouse_;
};

}  // namespace studio
