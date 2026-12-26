#include "NodeItem.h"
#include "DiagramScene.h"
#include "MinimizingProgressDialog.h"
#include "NodeVisuals.h"
#include "LayoutTypes.h"
#include "UiStyle.h"

#include <QFontMetricsF>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneWheelEvent>

#include <QPainter>
#include <QCursor>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPen>
#include <QBrush>
#include <QFont>
#include <algorithm>
#include <cmath>

using namespace hypergraph_logic;

namespace ui {

    NodeItem::NodeItem(Node* node, const QRectF& rect, QGraphicsItem* parent)
        : QGraphicsRectItem(rect, parent)
        , node_(node)
    {
        setPen(QPen(Qt::black, 1.5));
        setAcceptHoverEvents(true);
        setZValue(1.0); // nodes above edges
        setToolTip(style::plainTip(style::shownName(QString::fromStdString(node->getName()), style::SHOWN_NAME_IN_TIP)));
    }

    QPainterPath NodeItem::shape() const {
        // The band along the edges lets a circle or a rhombus be grabbed by the
        // edges of its box too, where its handles are drawn.
        const QRectF r = rect();
        QPainterPath band;
        band.addRect(r.adjusted(-HANDLE_REACH, -HANDLE_REACH, HANDLE_REACH, HANDLE_REACH));
        QPainterPath inside;
        inside.addRect(r.adjusted(HANDLE_REACH, HANDLE_REACH, -HANDLE_REACH, -HANDLE_REACH));
        return node_visuals::shapePath(node_->getShape(), r).united(band.subtracted(inside));
    }

    QRectF NodeItem::boundingRect() const {
        const QRectF glow = rect().adjusted(-GLOW_MARGIN, -GLOW_MARGIN, GLOW_MARGIN, GLOW_MARGIN);
        return resizing_ ? glow.adjusted(-GLOW_MARGIN, -SIZE_CHIP_ROOM, GLOW_MARGIN, 0) : glow;
    }

    void NodeItem::noteView(const QWidget* viewport) {
        // The view the mouse is in: a diagram is also shown, much smaller, in
        // its tab's miniature, so the scene's first view may not be this one.
        const QGraphicsView* view = viewport ? qobject_cast<const QGraphicsView*>(viewport->parentWidget()) : nullptr;
        if (!view && scene() && !scene()->views().isEmpty()) view = scene()->views().first();
        if (view) zoom_ = std::max(0.05, std::abs(view->transform().m11()));
    }

    bool NodeItem::canResize() const {
        if (mark_ != SelectionMark::None || dragging_ || scrolling_) return false;
        auto* ds = qobject_cast<DiagramScene*>(scene());
        return ds && ds->canResizeBoxes();
    }

    const node_visuals::LabelOverflow& NodeItem::overflow() const {
        if (!overflow_ || overflow_rect_ != rect()) {
            overflow_ = node_visuals::labelOverflow(node_->getAttributes(), rect(), node_->getBoxSizes());
            overflow_rect_ = rect();
        }
        return *overflow_;
    }

    bool NodeItem::onScrollBar(const QPointF& pos) const {
        if (mark_ != SelectionMark::None || resizing_ || dragging_) return false;
        const node_visuals::LabelOverflow& o = overflow();
        if (o.max_scroll <= 0.0) return false;
        // A few pixels on screen to each side of the slim bar, at any zoom, but
        // never past the box's edge: just outside it the box is still resized.
        const double zoom = zoom_;
        const double grab = std::max(2.0, 4.0 / zoom);
        QRectF zone = node_visuals::labelScrollBar(o, label_scroll_).track.adjusted(-grab, 0.0, grab, 0.0);
        zone.setRight(std::min(zone.right(), rect().right()));
        return zone.contains(pos);
    }

    void NodeItem::scrollThumbTo(double thumb_top) {
        const double next = node_visuals::labelScrollForThumb(overflow(), thumb_top);
        if (next == label_scroll_) return;
        label_scroll_ = next;
        update();
    }

    int NodeItem::edgesAt(const QPointF& pos) const {
        if (!canResize() || onScrollBar(pos)) return 0;
        // The same reach on screen at any zoom, but never so much that the
        // middle of the box (which moves it) disappears.
        const double zoom = zoom_;
        const double reach = std::min(HANDLE_REACH / zoom, std::min(rect().width(), rect().height()) / 4.0);
        return node_visuals::resizeEdgesAt(rect(), pos, std::max(HANDLE_REACH, reach));
    }

    void NodeItem::showResizeCursor(int edges) {
        if (mark_ != SelectionMark::None) return; // the mark decides the cursor
        if (edges) setCursor(node_visuals::resizeCursor(edges));
        else       unsetCursor();
    }

    void NodeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) {
        Q_UNUSED(option);
        Q_UNUSED(widget);
        painter->setRenderHint(QPainter::Antialiasing);

        const bool candidate = mark_ == SelectionMark::Candidate;
        const bool origin = mark_ == SelectionMark::Origin;
        const QPainterPath outline = node_visuals::shapePath(node_->getShape(), rect());

        if (candidate || origin) {
            // Soft glow under the node: a few wide, translucent strokes of its own
            // outline. Candidates breathe with the scene's pulse and flare up
            // under the mouse; the origin glows steadily in amber.
            const QColor base = origin ? style::palette::amber : style::palette::accent;
            double pulse = 0.0;
            if (candidate)
                if (auto* ds = qobject_cast<DiagramScene*>(scene())) pulse = ds->selectionPulse();
            const double strength = origin ? 0.8 : (hovered_ ? 1.0 : 0.45 + 0.35 * pulse);
            const double reach = origin ? 7.0 : (hovered_ ? 11.0 : 6.0 + 4.0 * pulse);
            painter->setBrush(Qt::NoBrush);
            for (int ring = 3; ring >= 1; --ring) {
                QColor c = base;
                c.setAlphaF(static_cast<float>(strength * (0.10 + 0.08 * (3 - ring))));
                painter->setPen(QPen(c, reach * ring / 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter->drawPath(outline);
            }
        }

        node_visuals::PaintOptions opts;
        opts.outline = pen();
        opts.label_scroll = label_scroll_;
        opts.show_scroll_indicator = hovered_ || scrolling_;
        opts.scroll_bar_active = bar_hovered_ || scrolling_;
        opts.sizes = node_->getBoxSizes();
        node_visuals::paintNode(painter, node_->getAttributes(), rect(), opts);

        if (candidate || origin) {
            // Crisp ring on top, so the node's own outline reads as selected.
            const QColor ring = origin ? style::palette::amber : style::palette::accent;
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(ring, (hovered_ && candidate) ? 3.2 : 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawPath(outline);
        }

        if (resizing_ || (hovered_ && canResize())) {
            // Zoomed in, the handles keep their size on screen instead of growing
            // with the box; zoomed out, they shrink along with it, so they never
            // dwarf it. The size chip keeps its size on screen, to stay readable.
            const double screen_unit = 1.0 / std::max(0.05, std::abs(painter->worldTransform().m11()));
            node_visuals::paintResizeFrame(painter, rect(), resizing_ ? resizing_ : hover_edges_,
                std::min(screen_unit, 1.0));
            if (resizing_) node_visuals::paintSizeChip(painter, rect(), screen_unit);
        }
    }

    void NodeItem::setSelectionMark(SelectionMark mark) {
        if (mark_ == mark) return;
        mark_ = mark;
        setOpacity(mark == SelectionMark::Unavailable ? 0.28 : 1.0);
        switch (mark) {
        case SelectionMark::Candidate:   setCursor(Qt::PointingHandCursor); break;
        case SelectionMark::Unavailable: setCursor(Qt::ForbiddenCursor); break;
        default:                         unsetCursor(); break;
        }
        update();
    }

    void NodeItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event) {
        noteView(event->widget());
        hovered_ = true;
        update();
        QGraphicsRectItem::hoverEnterEvent(event);
    }

    void NodeItem::hoverMoveEvent(QGraphicsSceneHoverEvent* event) {
        noteView(event->widget());
        const int edges = edgesAt(event->pos());
        showResizeCursor(edges);
        const bool on_bar = onScrollBar(event->pos());
        if (edges != hover_edges_ || on_bar != bar_hovered_) {
            hover_edges_ = edges;
            bar_hovered_ = on_bar;
            update();
        }
        QGraphicsRectItem::hoverMoveEvent(event);
    }

    void NodeItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event) {
        hovered_ = false;
        hover_edges_ = 0;
        bar_hovered_ = false;
        if (mark_ == SelectionMark::None) unsetCursor();
        update();
        QGraphicsRectItem::hoverLeaveEvent(event);
    }

    void NodeItem::wheelEvent(QGraphicsSceneWheelEvent* event) {
        // Scroll the label only when it overflows its box and can still move in
        // the requested direction; otherwise let the view handle the wheel.
        const double max_scroll = overflow().max_scroll;
        if (max_scroll <= 0.0 || (event->modifiers() & Qt::ControlModifier)) {
            event->ignore();
            return;
        }
        const double step = QFontMetricsF(node_visuals::labelFont(node_->getAttributes())).lineSpacing();
        const double next = std::clamp(label_scroll_ - (event->delta() / 120.0) * step, 0.0, max_scroll);
        if (next == label_scroll_) {
            event->ignore();
            return;
        }
        label_scroll_ = next;
        update();
        event->accept();
    }

    void NodeItem::mousePressEvent(QGraphicsSceneMouseEvent* event) {
        noteView(event->widget());
        if (event->button() == Qt::LeftButton && onScrollBar(event->pos())) {
            // The label's scroll bar: the thumb follows the mouse from where it
            // was grabbed; pressed elsewhere on the bar, its middle jumps there.
            const QRectF thumb = node_visuals::labelScrollBar(overflow(), label_scroll_).thumb;
            const double y = event->pos().y();
            scroll_grab_ = (y >= thumb.top() && y <= thumb.bottom()) ? y - thumb.top() : thumb.height() / 2.0;
            scrolling_ = true;
            scrollThumbTo(y - scroll_grab_);
            update();
            return;
        }
        if (event->button() == Qt::LeftButton) {
            press_pos_ = event->scenePos();
            drag_start_x_ = event->scenePos().x();
            drag_current_x_ = drag_start_x_;
            drag_start_y_ = event->scenePos().y();       
            drag_current_y_ = drag_start_y_;
            dragging_ = false;
            const int edges = edgesAt(event->pos());
            if (edges) {
                prepareGeometryChange(); // room for the size chip
                resizing_ = edges;
                press_rect_ = rect();
                update();
            }
        }
        // Do NOT call base — we handle selection ourselves.
    }

    void NodeItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event) {
        if (!(event->buttons() & Qt::LeftButton)) return;

        if (scrolling_) {
            scrollThumbTo(event->pos().y() - scroll_grab_);
            return;
        }

        if (resizing_) {
            // Both sides move, so the centre stays where the layout keeps it.
            QSizeF size = node_visuals::resizedBox(press_rect_.size(), resizing_, event->scenePos() - press_pos_);
            size.setWidth(std::max(size.width(), node_->getLinesWidth())); // never narrower than its lines need
            const QPointF c = press_rect_.center();
            setRect(QRectF(c - QPointF(size.width(), size.height()) / 2.0, size));
            return;
        }

        double dx = std::abs(event->scenePos().x() - press_pos_.x());
        double dy = std::abs(event->scenePos().y() - press_pos_.y());

        DiagramScene* ds = qobject_cast<DiagramScene*>(scene());
        if (!dragging_ && (dx > DRAG_THRESHOLD || dy > DRAG_THRESHOLD)) {
            // Any movement past the threshold, in either direction, starts a
            // drag: the scene lifts the box (shadow, slight zoom).
            dragging_ = true;
            if (ds) ds->beginBoxDrag(this);
        }

        if (dragging_) {
            // Follow the cursor freely in 2D, and let the scene show where the
            // box would land.
            drag_current_x_ = event->scenePos().x();
            drag_current_y_ = event->scenePos().y();
            setPos(event->scenePos() - press_pos_);
            if (ds) ds->updateBoxDrag(this);
        }
    }

    void NodeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
        if (event->button() == Qt::LeftButton && scrolling_) {
            scrolling_ = false;
            bar_hovered_ = hovered_ && onScrollBar(event->pos());
            update();
            return;
        }
        if (event->button() == Qt::LeftButton && resizing_) {
            Qt::Orientations sides;
            if (resizing_ & (node_visuals::ResizeLeft | node_visuals::ResizeRight)) sides |= Qt::Horizontal;
            if (resizing_ & (node_visuals::ResizeTop | node_visuals::ResizeBottom)) sides |= Qt::Vertical;
            const QSizeF size = rect().size();
            prepareGeometryChange();
            resizing_ = 0;
            update();
            // Queued: the scene rebuilds every item, this one included. The box
            // is held until then: whatever comes first (a removal finishing) may
            // take it out of the graph, and the editor then refuses the edit.
            if (DiagramScene* ds = qobject_cast<DiagramScene*>(scene()))
                QMetaObject::invokeMethod(ds, [ds, node = node_->shared_from_this(), size, sides]() {
                    MinimizingProgressDialog::whenIdle(ds, [ds, node, size, sides] { ds->resizeNode(node.get(), size, sides); });
                    }, Qt::QueuedConnection);
            return;
        }

        if (event->button() == Qt::LeftButton && dragging_) {
            dragging_ = false;

            // Notify the scene — it will call relocateNode.
            DiagramScene* ds = qobject_cast<DiagramScene*>(scene());
            if (ds) {
                ds->endBoxDrag();
                // Pass the scene-space centre of where the box was dropped.
                const QPointF dropped = mapToScene(rect().center());
                double new_x = dropped.x();
                double new_y = dropped.y();
                // The scene will handle calling the editor and then rebuild().
                // The box is held until then (see the resize above).
                QMetaObject::invokeMethod(ds, [ds, node = node_->shared_from_this(), new_x, new_y]() {
                    // Find the NodeItem again after potential rebuild — but since
                    // we have the Node we emit a signal instead.
                    // DiagramScene listens via a connection set up in its ctor.
                    MinimizingProgressDialog::whenIdle(ds, [ds, node, new_x, new_y] {
                        emit ds->nodeRelocated(node.get(), new_x, new_y);
                    });
                    }, Qt::QueuedConnection);
            }
            return;
        }

        if (event->button() == Qt::LeftButton && !dragging_) {
            // Single click — handled by DiagramScene::mousePressEvent which
            // intercepts item clicks before forwarding here. Nothing to do.
        }
    }

    void NodeItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) {
        // Clicking quickly on the scroll bar scrolls; it opens no dialog.
        if (event->button() == Qt::LeftButton && onScrollBar(event->pos())) {
            mousePressEvent(event);
            return;
        }
        DiagramScene* ds = qobject_cast<DiagramScene*>(scene());
        if (ds) ds->showNodeProperties(this);
    }

    void NodeItem::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) {
        DiagramScene* ds = qobject_cast<DiagramScene*>(scene());
        if (ds) ds->showNodeContextMenu(this, event->scenePos());
    }

} // namespace ui