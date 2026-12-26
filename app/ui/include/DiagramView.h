#pragma once

#include <QGraphicsView>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QPoint>

namespace ui {

    // ============================================================================
    // DiagramView
    //
    // QGraphicsView subclass used for both the central editing area and the
    // miniature tab thumbnails. Supports:
    //   - Zoom via the scroll wheel (with or without Ctrl), centred on the
    //     mouse cursor position. A box whose long name can still scroll takes
    //     the plain wheel first.
    //   - Zoom via zoomIn() / zoomOut() from the Edit menu (centres on viewport).
    //   - Pan by pressing and dragging (left button on background or middle button).
    //     No scrollbars are shown.
    //   - fitWithMargin(): fits the scene with a fixed pixel margin on all sides,
    //     used when switching tabs to avoid filling the whole viewport with a
    //     single node.
    //   - setInteractive(false) makes it a read-only miniature view for the tab bar.
    //
    // Each DiagramView tracks its own zoom level so that switching tabs restores
    // the previous zoom for that diagram.
    // ============================================================================
    class DiagramView : public QGraphicsView {
        Q_OBJECT

    public:
        explicit DiagramView(QGraphicsScene* scene, QWidget* parent = nullptr);

        // Zoom in / out by a fixed factor, centred on the current cursor position.
        void zoomIn();
        void zoomOut();
        // The same step, centred on the viewport wherever the cursor is (a
        // button sitting over the view must not become the zoom's centre).
        void zoomAtCentre(bool in);

        // Reset zoom to 100%.
        void resetZoom();

        // Fit the supplied scene rect into the view with a fixed pixel margin on
        // all sides. Use this instead of fitInView() to avoid the "single giant
        // node" effect when a diagram contains only a few items.
        // margin is in view pixels; thumbnails pass a small one.
        void fitWithMargin(const QRectF& scene_rect, double margin = MARGIN);

        double currentZoom() const { return current_zoom_; }

        // Apply an absolute zoom factor (used when restoring saved zoom on tab switch).
        // Sets the view transform so that current_zoom_ == factor.
        void applyZoomFactor(double factor) {
            // Exactly, out of the steps' range too: a saved fit may be below it.
            if (!(factor > 0.0)) return;
            resetTransform();
            scale(factor, factor);
            current_zoom_ = factor;
            emit zoomChanged(current_zoom_);
        }

        // Thumbnail mode (tab miniatures): the scene cannot be edited, any left
        // or middle drag pans (even over nodes), the wheel zooms as in the
        // editing view and is never passed on to the parent, and the idle
        // cursor is an open hand.
        void setThumbnailMode(bool on);

    signals:
        // Emitted whenever the zoom factor changes (zoom, fit, reset).
        void zoomChanged(double zoom);

    protected:
        void mousePressEvent(QMouseEvent* event) override;
        void mouseDoubleClickEvent(QMouseEvent* event) override;
        void mouseMoveEvent(QMouseEvent* event) override;
        void mouseReleaseEvent(QMouseEvent* event) override;
        void wheelEvent(QWheelEvent* event) override;

    private:
        void applyZoom(double factor);

        double  current_zoom_ = 1.0;
        bool    panning_ = false;
        bool    thumbnail_ = false;
        QPoint  pan_start_;

        static constexpr double ZOOM_STEP = 1.15;
        static constexpr double ZOOM_MIN = 0.05;
        static constexpr double ZOOM_MAX = 10.0;
        static constexpr double MARGIN = 40.0; // pixels of padding around scene
    };

} // namespace ui
