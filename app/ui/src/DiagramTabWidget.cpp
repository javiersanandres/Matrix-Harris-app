#include "DiagramTabWidget.h"
#include "Translation.h"
#include "DiagramView.h"
#include "UiStyle.h"

#include <QGraphicsItem>
#include <QContextMenuEvent>
#include <QGraphicsScene>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QCoreApplication>

#include <algorithm>

namespace ui {

    DiagramTabWidget::DiagramTabWidget(QGraphicsScene* shared_scene,
        const QString& name,
        bool            is_joint,
        QWidget* parent)
        : QWidget(parent)
        , is_joint_(is_joint)
        , name_(name)
    {
        setFixedSize(TAB_WIDTH, TAB_HEIGHT);
        setCursor(Qt::PointingHandCursor);
        setStyleSheet(QStringLiteral(R"(
QGraphicsView#miniature { background: #FAFBFD; border: 1px solid #EEF0F5; border-radius: 8px; }
QLabel#tabName { color: #3A4050; font-weight: 600; }
QLabel#tabName[active="true"] { color: #4F46E5; font-weight: 700; }
QLineEdit#tabNameEdit {
    border: 1px solid #6366F1; border-radius: 6px; padding: 1px 6px; background: white;
    color: #1F2330; selection-background-color: #6366F1;
}
QToolButton#tabTrash { border: none; border-radius: 6px; background: transparent; }
QToolButton#tabTrash:hover { background: #FDECEC; }
QToolButton#miniatureZoom {
    border: 1px solid #E3E6EE; border-radius: 6px; background: rgba(255, 255, 255, 230);
}
QToolButton#miniatureZoom:hover { background: #EEF0FF; border-color: #C7C9F9; }
)"));

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(8, 8, 8, 6);
        outer->setSpacing(5);

        // Miniature: zoom (wheel) and pan (drag) right
        // here, without selecting the tab; clicks on the rest of the card select it.
        miniature_view_ = new DiagramView(shared_scene, this);
        miniature_view_->setObjectName("miniature");
        miniature_view_->setThumbnailMode(true);
        // A right click on the miniature is the card's (its menu), not the diagram's.
        miniature_view_->setContextMenuPolicy(Qt::NoContextMenu);
        miniature_view_->viewport()->setContextMenuPolicy(Qt::NoContextMenu);
        miniature_view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        miniature_view_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        outer->addWidget(miniature_view_, 1);
        // Re-fit once the layout sizes it. The viewport (not the view) is what
        // fitInView measures, and it is resized only after the view itself.
        miniature_view_->viewport()->installEventFilter(this);
        if (shared_scene)
            connect(shared_scene, &QGraphicsScene::sceneRectChanged, this, &DiagramTabWidget::refitMiniature);

        // Bottom row: [room for the bin] ([joint glyph] name, centred) [bin].
        // The bin's slot is kept even while it is hidden, and mirrored on the
        // left, so the name stays centred and never shifts on hover.
        auto* bottom = new QHBoxLayout;
        bottom->setContentsMargins(0, 0, 0, 0);
        bottom->setSpacing(4);
        bottom->addSpacing(NAME_HEIGHT);

        name_box_ = new QWidget(this);
        auto* centred = new QHBoxLayout(name_box_);
        centred->setContentsMargins(0, 0, 0, 0);
        centred->setSpacing(5);
        centred->addStretch();
        if (is_joint_) {
            glyph_ = new QLabel(name_box_);
            glyph_->setPixmap(style::icon(style::Icon::Joint).pixmap(QSize(16, 16), devicePixelRatioF()));
            centred->addWidget(glyph_);
        }
        name_label_ = new QLabel(name_box_);
        name_label_->setObjectName("tabName");
        name_label_->setTextFormat(Qt::PlainText); // the diagram's name as typed, never as HTML
        name_label_->setFixedHeight(NAME_HEIGHT);
        name_label_->installEventFilter(this);
        centred->addWidget(name_label_);
        centred->addStretch();
        bottom->addWidget(name_box_, 1);

        name_edit_ = new QLineEdit(this);
        // A name longer than the field's usual limit (only a file can bring
        // one) is kept whole: cut, finishing the rename would rename it.
        name_edit_->setMaxLength(std::max(name_edit_->maxLength(), static_cast<int>(name.size())));
        name_edit_->setText(name);
        name_edit_->setObjectName("tabNameEdit");
        name_edit_->setAlignment(Qt::AlignCenter);
        name_edit_->setFixedHeight(NAME_HEIGHT);
        name_edit_->hide();
        name_edit_->installEventFilter(this);
        bottom->addWidget(name_edit_, 1);
        connect(name_edit_, &QLineEdit::editingFinished, this, [this] { finishRename(true); });

        trash_btn_ = new QToolButton(this);
        trash_btn_->setObjectName("tabTrash");
        trash_btn_->setIcon(style::icon(style::Icon::Trash));
        trash_btn_->setIconSize(QSize(16, 16));
        trash_btn_->setFixedSize(NAME_HEIGHT, NAME_HEIGHT);
        trash_btn_->setToolTip(Tr::tr("Eliminar esquema"));
        QSizePolicy keep = trash_btn_->sizePolicy();
        keep.setRetainSizeWhenHidden(true);
        trash_btn_->setSizePolicy(keep);
        trash_btn_->hide();
        bottom->addWidget(trash_btn_);
        connect(trash_btn_, &QToolButton::clicked, this, &DiagramTabWidget::removeRequested);

        outer->addLayout(bottom);

        // The magnifiers float over the miniature; the wheel over them is still
        // the miniature's.
        zoom_box_ = new QWidget(this);
        auto* zooms = new QHBoxLayout(zoom_box_);
        zooms->setContentsMargins(0, 0, 0, 0);
        zooms->setSpacing(3);
        const QString wheel_tip = Tr::tr("También con la rueda del ratón sobre la miniatura, "
                                         "justo en el punto donde está el puntero.");
        for (const bool in : { true, false }) {
            auto* btn = new QToolButton(zoom_box_);
            btn->setObjectName("miniatureZoom");
            btn->setIcon(style::icon(in ? style::Icon::ZoomIn : style::Icon::ZoomOut));
            btn->setIconSize(QSize(14, 14));
            btn->setFixedSize(22, 22);
            btn->setAutoRepeat(true);
            btn->setToolTip((in ? Tr::tr("Acercar") : Tr::tr("Alejar")) + "\n" + wheel_tip);
            btn->installEventFilter(this);
            zooms->addWidget(btn);
            connect(btn, &QToolButton::clicked, this, [this, in] { miniature_view_->zoomAtCentre(in); });
            (in ? zoom_in_btn_ : zoom_out_btn_) = btn;
        }
        zoom_box_->adjustSize();
        zoom_box_->hide();

        refreshName();
    }

    QWidget* DiagramTabWidget::miniature() const {
        return miniature_view_;
    }

    QWidget* DiagramTabWidget::nameArea() const {
        return name_edit_->isVisible() ? static_cast<QWidget*>(name_edit_) : name_box_;
    }

    void DiagramTabWidget::setScene(QGraphicsScene* scene) {
        if (QGraphicsScene* old = miniature_view_->scene())
            disconnect(old, nullptr, this, nullptr);
        miniature_view_->setScene(scene);
        if (scene)
            connect(scene, &QGraphicsScene::sceneRectChanged, this, &DiagramTabWidget::refitMiniature);
        refitMiniature();
        updateZoomButtons();
    }

    void DiagramTabWidget::setActive(bool active) {
        // Leaving a tab closes its name editor, keeping what was typed.
        if (!active) finishRename(true);
        active_ = active;
        name_label_->setProperty("active", active);
        name_label_->style()->unpolish(name_label_);
        name_label_->style()->polish(name_label_);
        refreshName();
        update();
    }

    void DiagramTabWidget::setDisplayName(const QString& name) {
        name_ = name;
        name_edit_->setMaxLength(std::max(name_edit_->maxLength(), static_cast<int>(name.size())));
        // While it is being renamed, the field keeps what has been typed.
        if (name_edit_->isHidden()) name_edit_->setText(name);
        refreshName();
    }

    void DiagramTabWidget::refreshName() {
        // Everything the row holds besides the name: margins, the two bin
        // slots, spacing and, on the joint tab, its glyph.
        const int room = TAB_WIDTH - 16 - 2 * NAME_HEIGHT - 16 - (is_joint_ ? 21 : 0);
        name_label_->setText(style::fittedName(style::styledMetrics(name_label_), name_, room));
        const QString tip_name = style::shownName(name_, style::SHOWN_NAME_IN_TIP);
        name_label_->setToolTip(style::plainTip(is_joint_ ? tip_name : tip_name + Tr::tr("\nDoble clic para renombrar")));
    }

    void DiagramTabWidget::refitMiniature() {
        QGraphicsScene* scene = miniature_view_->scene();
        if (scene && !scene->sceneRect().isEmpty())
            miniature_view_->fitWithMargin(scene->sceneRect(), 6.0);
        updateZoomButtons();
    }

    bool DiagramTabWidget::miniatureEmpty() const {
        const QGraphicsScene* scene = miniature_view_->scene();
        const QList<QGraphicsItem*> items = scene ? scene->items() : QList<QGraphicsItem*>();
        return std::none_of(items.begin(), items.end(),
            [](const QGraphicsItem* item) { return item->isVisible(); });
    }

    void DiagramTabWidget::updateZoomButtons() {
        if (!hovered_ || miniatureEmpty()) {
            zoom_box_->hide();
            return;
        }
        const QRect mini = miniature_view_->geometry();
        zoom_box_->move(mini.right() - zoom_box_->width() - 4, mini.top() + 4);
        zoom_box_->show();
        zoom_box_->raise();
    }

    void DiagramTabWidget::resizeEvent(QResizeEvent* event) {
        QWidget::resizeEvent(event);
        refreshName();
    }

    void DiagramTabWidget::paintEvent(QPaintEvent*) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF card = QRectF(rect()).adjusted(1, 1, -1, -1);

        QColor border = style::palette::line;
        QColor fill = Qt::white;
        double width = 1.0;
        if (active_) {
            border = style::palette::accent;
            fill = QColor(0xF7, 0xF7, 0xFF);
            width = 2.0;
        }
        else if (hovered_) {
            border = QColor(0xC7, 0xC9, 0xF9);
        }
        p.setPen(QPen(border, width));
        p.setBrush(fill);
        p.drawRoundedRect(card, 12, 12);

        if (active_) {
            // Accent strip along the top edge of the active card.
            QLinearGradient g(card.topLeft(), card.topRight());
            g.setColorAt(0, style::palette::accent);
            g.setColorAt(1, style::palette::violet);
            p.setPen(Qt::NoPen);
            p.setBrush(g);
            p.drawRoundedRect(QRectF(card.left() + 14, card.top() + 0.5, card.width() - 28, 3.0), 1.5, 1.5);
        }
    }

    void DiagramTabWidget::mousePressEvent(QMouseEvent* event) {
        if (event->button() == Qt::LeftButton) emit clicked();
    }

    void DiagramTabWidget::contextMenuEvent(QContextMenuEvent* event) {
        if (is_joint_) return;
        emit menuRequested(event->globalPos());
        event->accept();
    }

    void DiagramTabWidget::enterEvent(QEnterEvent* event) {
        QWidget::enterEvent(event);
        hovered_ = true;
        if (!is_joint_ && name_edit_->isHidden()) trash_btn_->show();
        updateZoomButtons();
        refreshName();
        update();
    }

    void DiagramTabWidget::leaveEvent(QEvent* event) {
        QWidget::leaveEvent(event);
        hovered_ = false;
        trash_btn_->hide();
        updateZoomButtons();
        refreshName();
        update();
    }

    bool DiagramTabWidget::eventFilter(QObject* watched, QEvent* event) {
        if (watched == miniature_view_->viewport() && event->type() == QEvent::Resize) {
            refitMiniature();
            return false;
        }
        if (watched == miniature_view_->viewport()) {
            // An empty diagram has nothing to pan or zoom: there the miniature
            // is one more part of the card, and a click on it selects the tab.
            const bool empty = miniatureEmpty();
            // (Not while dragging: the view shows a closed hand then.)
            const bool hovering = event->type() == QEvent::Enter || (event->type() == QEvent::MouseMove
                && static_cast<QMouseEvent*>(event)->buttons() == Qt::NoButton);
            if (hovering)
                miniature_view_->viewport()->setCursor(empty ? Qt::PointingHandCursor : Qt::OpenHandCursor);
            if (empty && event->type() == QEvent::MouseButtonPress
                && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
                emit clicked();
                return true;
            }
        }
        if ((watched == zoom_in_btn_ || watched == zoom_out_btn_) && event->type() == QEvent::Wheel) {
            auto* wheel = static_cast<QWheelEvent*>(event);
            QWidget* viewport = miniature_view_->viewport();
            QWheelEvent forwarded(viewport->mapFromGlobal(wheel->globalPosition()), wheel->globalPosition(),
                wheel->pixelDelta(), wheel->angleDelta(), wheel->buttons(), wheel->modifiers(),
                wheel->phase(), wheel->inverted(), wheel->source(), wheel->pointingDevice());
            QCoreApplication::sendEvent(viewport, &forwarded);
            return true;
        }
        if (watched == name_label_ && event->type() == QEvent::MouseButtonDblClick && !is_joint_) {
            startRename();
            return true;
        }
        if (watched == name_edit_ && event->type() == QEvent::KeyPress
            && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            finishRename(false);
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

    void DiagramTabWidget::startRename() {
        if (is_joint_) return;
        name_edit_->setText(name_);
        name_box_->hide();
        trash_btn_->hide();
        name_edit_->show();
        name_edit_->setFocus();
        name_edit_->selectAll();
    }

    void DiagramTabWidget::finishRename(bool commit) {
        if (name_edit_->isHidden()) return; // editingFinished also fires on hide
        name_edit_->hide();
        name_box_->show();
        // Still under the mouse, it gets its delete button back (enterEvent
        // would only show it on the next entry).
        if (hovered_ && !is_joint_) trash_btn_->show();
        if (commit) {
            QString new_name = name_edit_->text().trimmed();
            if (new_name.isEmpty()) new_name = Tr::tr("Esquema nuevo");
            if (new_name != name_) {
                name_ = new_name;
                emit renamed(new_name);
            }
        }
        refreshName();
    }

} // namespace ui
