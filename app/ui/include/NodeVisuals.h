#pragma once

#include "Node.h"

#include <QColor>
#include <QFont>
#include <QPainterPath>
#include <QPen>
#include <QRectF>

#include <optional>

class QPainter;

namespace ui::node_visuals {

    // ============================================================================
    // NodeVisuals
    //
    // Single source of truth for how a real node looks: its outline, its fill
    // (including the fire-with-ashes split), and its label. Used by the editing
    // scene (NodeItem), the static renderer, and every dialog preview, so what
    // the user sees in a dialog is exactly what lands on the canvas.
    //
    // All geometry is expressed relative to the node's bounding box `box`
    // (getWidth() x getHeight(), centred on the node).
    // ============================================================================

    // A fire with ashes ("Hogar") is painted white with a black band along its
    // bottom, the ashes, whose share of the box's height is the node's own or
    // its shape's default (NodeAttributes::ashesShare). The label goes in the
    // larger of the two parts: black on the white one, white on the ashes.
    // The functions below take the shapes' defaults as `sizes` (the built-in
    // ones without them), as boxSize does.

    // ── Colour conversion ────────────────────────────────────────────────────────
    QColor toQColor(const hypergraph_logic::Color& c);
    hypergraph_logic::Color fromQColor(const QColor& c);

    // Black or white, whichever reads better on top of `background`.
    QColor contrastingTextColour(const QColor& background);

    // ── Geometry ─────────────────────────────────────────────────────────────────

    // Size of the box a node with these attributes occupies on the canvas
    // (Node::getWidth() x Node::getHeight()), with `sizes` as its shapes'
    // default sizes (the built-in ones without them).
    QSizeF boxSize(const hypergraph_logic::NodeAttributes& attributes,
        const hypergraph_logic::BoxSizes* sizes = nullptr);

    // Outline of the shape inscribed in box.
    QPainterPath shapePath(hypergraph_logic::NodeShape shape, const QRectF& box);

    // Area where the label may be drawn: the largest comfortable rectangle
    // inside the shape, restricted to the larger part for a fire with ashes.
    QRectF labelRect(const hypergraph_logic::NodeAttributes& attributes, const QRectF& box,
        const hypergraph_logic::BoxSizes* sizes = nullptr);

    // Font used for the label (application font at the node's font size).
    QFont labelFont(const hypergraph_logic::NodeAttributes& attributes);

    // How far the label can be scrolled when its wrapped text is taller than
    // labelRect (0 when everything fits).
    double maxLabelScroll(const hypergraph_logic::NodeAttributes& attributes, const QRectF& box,
        const hypergraph_logic::BoxSizes* sizes = nullptr);

    // An overflowing label's text measured once (laying it out is the costly
    // part): the area it is drawn in and how tall it is.
    struct LabelOverflow {
        QRectF area;
        double content = 0.0;    // height of the wrapped text
        double max_scroll = 0.0; // content - area height (0 when it fits)
    };
    LabelOverflow labelOverflow(const hypergraph_logic::NodeAttributes& attributes, const QRectF& box,
        const hypergraph_logic::BoxSizes* sizes = nullptr);

    // The label's scroll bar (box units): a slim track along the label area's
    // right edge and the thumb in it at `scroll`. Only meaningful when the
    // label overflows (max_scroll > 0).
    struct LabelScrollBar {
        QRectF track;
        QRectF thumb;
    };
    LabelScrollBar labelScrollBar(const LabelOverflow& overflow, double scroll);

    // The scroll that puts the thumb's top at `thumb_top` (clamped).
    double labelScrollForThumb(const LabelOverflow& overflow, double thumb_top);

    // ── Painting ─────────────────────────────────────────────────────────────────

    struct PaintOptions {
        // Replaces the node's own fill (used for highlight / drag feedback). The
        // label then uses whichever of black/white contrasts with it.
        std::optional<QColor> fill_override;
        QPen outline = QPen(Qt::black, 1.5);
        // Vertical scroll of the label, in the box's units (0 = top).
        double label_scroll = 0.0;
        // Draw the slim scroll indicator when the label overflows (the canvas
        // shows it only while the mouse is over the node).
        bool show_scroll_indicator = false;
        // The mouse is on the scroll bar or drags it: drawn wider and darker.
        bool scroll_bar_active = false;
        // The shapes' defaults the node follows (its graph's, Node::getBoxSizes).
        const hypergraph_logic::BoxSizes* sizes = nullptr;
    };

    // Paints the whole node (fill, outline and clipped label) inside box.
    void paintNode(QPainter* painter,
        const hypergraph_logic::NodeAttributes& attributes,
        const QRectF& box,
        const PaintOptions& options = {});

    // ── Resizing ─────────────────────────────────────────────────────────────────
    //
    // A box is resized by dragging the edges (or corners) of its bounding box,
    // on the canvas and in the dialogs' preview alike. Both sides move, so the
    // box keeps its centre, which is where the layout keeps it.

    // Edges of a box, combined as flags.
    enum ResizeEdge { ResizeLeft = 1, ResizeRight = 2, ResizeTop = 4, ResizeBottom = 8 };

    // The edges of box within `reach` of pos (0 if none).
    int resizeEdgesAt(const QRectF& box, const QPointF& pos, double reach);

    // The cursor that drags those edges (Qt::ArrowCursor for none).
    Qt::CursorShape resizeCursor(int edges);

    // The size of a box that measured `start` once its `edges` are dragged by
    // `delta` (box units), within the limits of LayoutTypes.h, in whole pixels.
    // A side changes only its own dimension; a corner keeps the box's
    // proportions (as far as those limits allow).
    QSizeF resizedBox(const QSizeF& start, int edges, const QPointF& delta);

    // The box's frame with a handle on each corner and edge; the handle of
    // `active` (the edges under the mouse or being dragged) stands out. `unit`
    // is the length of a screen pixel in the painter's units, so the handles
    // keep their size whatever the zoom.
    void paintResizeFrame(QPainter* painter, const QRectF& box, int active, double unit = 1.0);

    // The box's size ("120 × 50") in a chip just above it.
    void paintSizeChip(QPainter* painter, const QRectF& box, double unit = 1.0);

    // ── The ashes of a Hogar ─────────────────────────────────────────────────────
    //
    // In the dialogs' previews (never on the canvas), the line between the
    // white part and the ashes can be dragged up or down, like an edge.

    // The y of that line for ashes taking `share` of the box's height.
    double ashesLineY(const QRectF& box, double share);

    // The share the ashes take with the line at y, within the limits of
    // LayoutTypes.h, in whole hundredths.
    double ashesShareAt(const QRectF& box, double y);

    // Whether pos is on the line, within `reach` of it and away from the box's
    // sides (where the edges' own handles are).
    bool onAshesLine(const QRectF& box, double share, const QPointF& pos, double reach);

    // The line across the shape with a handle in its middle; it stands out
    // when active (under the mouse or being dragged). `unit` as in
    // paintResizeFrame.
    void paintAshesHandle(QPainter* painter, hypergraph_logic::NodeShape shape, const QRectF& box,
        double share, bool active, double unit = 1.0);

    // The black band's share ("Negro 25 %") in a chip just right of the handle.
    void paintAshesChip(QPainter* painter, const QRectF& box, double share, double unit = 1.0);

} // namespace ui::node_visuals
