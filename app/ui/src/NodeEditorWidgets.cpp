#include "NodeEditorWidgets.h"
#include "Translation.h"
#include "NodeVisuals.h"
#include "LayoutTypes.h"
#include "UiStyle.h"

#include <QColorDialog>
#include <QEnterEvent>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <cmath>

using namespace hypergraph_logic;

namespace ui {

    namespace nv = node_visuals;

    // ============================================================================
    // Theme
    // ============================================================================

    namespace {
        const QColor ACCENT("#6366F1");
        const QColor INK("#1F2330");
        const QColor MUTED("#7A8194");
        const QColor BORDER("#D6DAE4");

        // Width of the colour pickers and the font size, so the tick boxes on their
        // right line up in one column.
        constexpr int EDITOR_WIDTH = 196;
        constexpr int CHIP_WIDTH = 210; // a value of one of the boxes being fused

        QString hexOf(const QColor& c) { return c.name(QColor::HexRgb).toUpper(); }

        QString shapeName(NodeShape shape) {
            switch (shape) {
            case NodeShape::Circle:  return Tr::tr("Círculo");
            case NodeShape::Rhombus: return Tr::tr("Rombo");
            case NodeShape::RoundedRectangle: return Tr::tr("Rectángulo redondeado");
            default:                 return Tr::tr("Rectángulo");
            }
        }

        // Shorter names for the shape tiles, where the full one does not fit.
        QString shapeTileName(NodeShape shape) {
            return shape == NodeShape::RoundedRectangle ? Tr::tr("Redondeado") : shapeName(shape);
        }

        // "120 × 50 px", marked when it is just the shape's default.
        QString sizeText(const NodeAttributes& a, const BoxSizes* sizes) {
            return QStringLiteral("%1 × %2 px%3").arg(qRound(a.boxWidth(sizes))).arg(qRound(a.boxHeight(sizes)))
                .arg(a.width || a.height ? QString() : Tr::tr(" (de la forma)"));
        }

        // A value on a merge chip: what fits beside its arrow (and its picture, if
        // it has one), and the whole of it in its tooltip.
        void setChipText(QLabel* label, const QString& text, bool with_picture = false) {
            const int room = CHIP_WIDTH - (with_picture ? 82 : 50);
            label->setText(style::styledMetrics(label).elidedText(text, Qt::ElideRight, room));
            label->setToolTip(style::plainTip(style::shownName(text, style::SHOWN_NAME_IN_TIP)));
        }

        QString fireName(FireState fire) {
            switch (fire) {
            case FireState::Fire:          return Tr::tr("Capa negra");
            case FireState::FireWithAshes: return Tr::tr("Hogar");
            default:                       return Tr::tr("Ninguno");
            }
        }

        // Small rounded colour sample with a thin border.
        QPixmap swatchPixmap(const QColor& colour, const QSize& size, qreal dpr) {
            QPixmap pm(size * dpr);
            pm.setDevicePixelRatio(dpr);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(0, 0, 0, 60), 1.0));
            p.setBrush(colour);
            p.drawRoundedRect(QRectF(0.5, 0.5, size.width() - 1.0, size.height() - 1.0), 4, 4);
            return pm;
        }

        // Neutral attributes used for the shape / fire icons.
        NodeAttributes iconAttributes(NodeShape shape, FireState fire = FireState::None) {
            NodeAttributes a;
            a.shape = shape;
            a.fire = fire;
            if (fire == FireState::None) a.colour = nv::fromQColor(QColor("#E8E9FF"));
            else                         a.applyFireColours();
            return a;
        }

        QColor mix(const QColor& c, const QColor& towards, double t) {
            return QColor::fromRgbF(
                c.redF() + (towards.redF() - c.redF()) * t,
                c.greenF() + (towards.greenF() - c.greenF()) * t,
                c.blueF() + (towards.blueF() - c.blueF()) * t);
        }

        QLabel* sectionTitle(const QString& text) {
            auto* label = new QLabel(text.toUpper());
            label->setObjectName("sectionTitle");
            return label;
        }

        QLabel* fieldLabel(const QString& text) {
            auto* label = new QLabel(text);
            label->setObjectName("fieldLabel");
            return label;
        }
    } // namespace

    namespace dialog_theme {
        QString styleSheet() {
            return QStringLiteral(R"(
QDialog#NodeDialog { background: transparent; }
QFrame#nodeDialogCard { background: #F5F6FA; border: 1px solid #C9CDD9; border-radius: 14px; }
QFrame#card { background: white; border: 1px solid #E3E6EF; border-radius: 14px; }
QLabel { color: #1F2330; }
QLabel#sectionTitle { color: #8A90A2; font-size: 8pt; font-weight: 700; letter-spacing: 1px; padding-top: 6px; }
QLabel#fieldLabel { color: #3A4050; font-weight: 600; }
QLabel#hint { color: #8A90A2; font-size: 8pt; }
QLabel#columnTitle { color: #1F2330; font-weight: 700; font-size: 10pt; }
QLabel#previewTitle { color: #8A90A2; font-size: 8pt; font-weight: 700; letter-spacing: 1px; }
QLineEdit, QComboBox {
    border: 1px solid #D6DAE4; border-radius: 8px; padding: 5px 8px;
    background: white; color: #1F2330; selection-background-color: #6366F1;
}
QLineEdit:focus, QComboBox:focus { border: 1px solid #6366F1; }
QFrame#previewFields {
    background: rgba(255, 255, 255, 235); border: 1px solid #E3E6EF; border-radius: 10px;
}
QSpinBox#settingSpin {
    border: 1px solid #D6DAE4; border-radius: 8px; padding: 5px 8px;
    background: white; color: #1F2330; selection-background-color: #6366F1;
}
QSpinBox#settingSpin:focus { border: 1px solid #6366F1; }
QLabel#unit { color: #8A90A2; }
QSpinBox#previewSpin {
    border: 1px solid transparent; border-radius: 6px; padding: 2px 4px; background: transparent;
    color: #1F2330; font-weight: 600; selection-background-color: #6366F1;
}
QSpinBox#previewSpin:hover { background: #F4F5F9; }
QSpinBox#previewSpin:focus { border-color: #6366F1; background: white; }
QSpinBox#previewSpin[inherited="true"] { color: #8A90A2; font-weight: 400; }
QLabel#previewUnit { color: #8A90A2; font-size: 8pt; }
QToolButton#previewReset {
    border: none; border-radius: 6px; background: #EEF0FF; color: #4F46E5;
    font-weight: 700; padding: 2px 7px;
}
QToolButton#previewReset:hover { background: #E2E4FF; }
QToolButton#previewReset:disabled { background: transparent; color: #C4C7D3; }
QComboBox::drop-down { border: none; width: 18px; }
QToolButton#pickerButton {
    border: 1px solid #D6DAE4; border-radius: 8px; padding: 4px 22px 4px 8px;
    background: white; color: #1F2330; text-align: left;
}
QToolButton#pickerButton:hover { border-color: #6366F1; background: #F7F7FF; }
QToolButton#pickerButton:disabled { color: #A0A5B5; background: #F3F4F7; border-color: #E3E6EF; }
QToolButton#pickerButton::menu-indicator { subcontrol-position: right center; right: 8px; }
QToolButton#sizeButton {
    border: 1px solid #D6DAE4; border-radius: 8px; background: white; padding: 3px;
}
QToolButton#sizeButton:hover { border-color: #6366F1; background: #F7F7FF; }
QMenu#colourMenu { background: white; border: 1px solid #D6DAE4; }
QToolButton#paletteWide {
    border: 1px solid transparent; border-radius: 6px; padding: 4px 6px;
    background: transparent; color: #1F2330; text-align: left;
}
QToolButton#paletteWide:hover { background: #EEF0FF; border-color: #C7C9F9; }
QPushButton#primary {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #6366F1, stop:1 #8B5CF6);
    color: white; border: none; border-radius: 9px; padding: 9px 26px; font-weight: 700;
}
QPushButton#primary:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #575AE8, stop:1 #7E4FEF);
}
QPushButton#primary:pressed { background: #4F46E5; }
QPushButton#primary:disabled { background: #C7C9D9; color: #F4F5FA; }
QPushButton#secondary {
    background: white; color: #3A4050; border: 1px solid #D6DAE4; border-radius: 9px;
    padding: 9px 20px; font-weight: 600;
}
QPushButton#secondary:hover { background: #F1F2F7; }
QPushButton#ghost {
    background: #EEF0FF; color: #4F46E5; border: 1px solid #D9DBFB; border-radius: 8px;
    padding: 5px 12px; font-weight: 600;
}
QPushButton#ghost:hover { background: #E2E4FF; }
QListWidget#shapeList { border: none; background: transparent; outline: none; }
QListWidget#shapeList::item {
    border: 1px solid #E3E6EF; border-radius: 10px; margin: 3px; padding-top: 4px;
    color: #3A4050; background: white;
}
QListWidget#shapeList::item:hover { border-color: #A5A8F5; background: #FAFAFF; }
QListWidget#shapeList::item:selected { border: 2px solid #6366F1; background: #EEF0FF; color: #1F2330; }
QPushButton#chip {
    background: white; border: 1px solid #E3E6EF; border-radius: 8px; padding: 0; text-align: left;
}
QPushButton#chip:hover { border-color: #6366F1; background: #F7F7FF; }
QPushButton#chip[chosen="true"] { background: #EEF0FF; border: 1px solid #6366F1; }
QPushButton#chip:disabled { background: #F6F7FA; border-color: #EDEEF3; }
QLabel#chipArrow {
    border: 1px solid #D6DAE4; border-radius: 11px; background: white; color: #6366F1; font-weight: 700;
}
QPushButton#chip:hover QLabel#chipArrow { border-color: #6366F1; }
QLabel#chipArrow[active="true"] { background: #6366F1; color: white; border-color: #6366F1; }
QLabel#chipArrow:disabled { color: #C4C7D3; border-color: #E3E6EF; }
QFrame#sideHeader { background: #F8F8FC; border: 1px solid #E6E8EF; border-radius: 10px; }
QScrollArea#dialogScroll { background: transparent; border: none; }
QWidget#dialogBody { background: transparent; }
QFrame#dialogFooter {
    background: #F5F6FA; border: none; border-bottom-left-radius: 13px; border-bottom-right-radius: 13px;
}
QFrame#dialogFooter[divided="true"] { border-top: 1px solid #E3E6EF; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 4px 2px 4px 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0 4px 2px 4px; }
QScrollBar::handle:vertical { background: #C9CDD9; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:horizontal { background: #C9CDD9; border-radius: 4px; min-width: 30px; }
QScrollBar::handle:hover { background: #A5A8F5; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
)");
        }

        void repolish(QWidget* w) {
            w->style()->unpolish(w);
            w->style()->polish(w);
            w->update();
        }
    } // namespace dialog_theme

    QPixmap renderNodeIcon(const NodeAttributes& attributes, const QSize& size, qreal dpr) {
        QPixmap pm(size * dpr);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);

        const QSizeF box = nv::boxSize(attributes);
        const double scale = std::min({ 1.0,
            (size.width() - 2.0) / box.width(),
            (size.height() - 2.0) / box.height() });

        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(size.width() / 2.0, size.height() / 2.0);
        p.scale(scale, scale);
        nv::PaintOptions opts;
        opts.outline = QPen(INK, 1.5 / std::max(scale, 0.35));
        nv::paintNode(&p, attributes, QRectF(-box.width() / 2.0, -box.height() / 2.0,
            box.width(), box.height()), opts);
        return pm;
    }

    // ============================================================================
    // DialogBanner
    // ============================================================================

    DialogBanner::DialogBanner(Glyph glyph, const QString& title, const QString& subtitle, QWidget* parent)
        : QWidget(parent), glyph_(glyph), title_(title), subtitle_(subtitle)
    {
        setFixedHeight(86);
        setCursor(Qt::SizeAllCursor); // it is how the dialog is moved

        close_ = new QToolButton(this);
        close_->setText(QStringLiteral("✕"));
        close_->setToolTip(Tr::tr("Cerrar (Esc)"));
        close_->setCursor(Qt::PointingHandCursor);
        close_->setFixedSize(30, 30);
        close_->setStyleSheet(QStringLiteral(
            "QToolButton { color: white; background: transparent; border: none; border-radius: 15px;"
            " font-size: 11pt; font-weight: 700; }"
            "QToolButton:hover { background: rgba(255, 255, 255, 45); }"
            "QToolButton:pressed { background: rgba(255, 255, 255, 75); }"));
        connect(close_, &QToolButton::clicked, this, &DialogBanner::closeRequested);
    }

    void DialogBanner::resizeEvent(QResizeEvent* event) {
        QWidget::resizeEvent(event);
        close_->move(width() - close_->width() - 12, 12);
    }

    void DialogBanner::mousePressEvent(QMouseEvent* event) {
        if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
        dragging_ = true;
        drag_offset_ = event->globalPosition().toPoint() - window()->frameGeometry().topLeft();
        event->accept();
    }

    void DialogBanner::mouseMoveEvent(QMouseEvent* event) {
        if (!dragging_) return QWidget::mouseMoveEvent(event);
        window()->move(event->globalPosition().toPoint() - drag_offset_);
        event->accept();
    }

    void DialogBanner::mouseReleaseEvent(QMouseEvent* event) {
        dragging_ = false;
        QWidget::mouseReleaseEvent(event);
    }

    void DialogBanner::paintEvent(QPaintEvent*) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = rect();

        // Only the top corners are rounded, following the dialog's card (whose
        // radius is one pixel larger, as the banner sits inside its border).
        constexpr double RADIUS = 13.0;
        QPainterPath top_rounded;
        top_rounded.addRoundedRect(r.adjusted(0, 0, 0, RADIUS), RADIUS, RADIUS);
        QPainterPath clip;
        clip.addRect(r);
        p.setClipPath(top_rounded.intersected(clip));

        QLinearGradient bg(r.topLeft(), r.bottomRight());
        bg.setColorAt(0.0, QColor("#4F46E5"));
        bg.setColorAt(0.55, QColor("#7C3AED"));
        bg.setColorAt(1.0, QColor("#C026D3"));
        p.fillRect(r, bg);

        // Decorative bubbles.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 22));
        p.drawEllipse(QPointF(r.right() - 60, r.top() + 10), 70, 70);
        p.setBrush(QColor(255, 255, 255, 14));
        p.drawEllipse(QPointF(r.right() - 170, r.bottom() + 20), 55, 55);

        // Glyph badge.
        const QPointF c(46, r.center().y());
        p.setBrush(QColor(255, 255, 255, 50));
        p.drawEllipse(c, 24, 24);
        p.setPen(QPen(Qt::white, 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        switch (glyph_) {
        case Glyph::Create:
            p.drawLine(c + QPointF(-9, 0), c + QPointF(9, 0));
            p.drawLine(c + QPointF(0, -9), c + QPointF(0, 9));
            break;
        case Glyph::Edit: {
            p.save();
            p.translate(c);
            p.rotate(-45);
            p.drawRoundedRect(QRectF(-9, -3.5, 15, 7), 1.5, 1.5);
            QPainterPath tip;
            tip.moveTo(6, -3.5);
            tip.lineTo(11, 0);
            tip.lineTo(6, 3.5);
            p.drawPath(tip);
            p.restore();
            break;
        }
        case Glyph::Fuse:
            p.drawEllipse(c + QPointF(-5, 0), 8, 8);
            p.drawEllipse(c + QPointF(5, 0), 8, 8);
            break;
        case Glyph::Settings: {
            // Three sliders, each with its knob somewhere along it.
            const double knobs[] = { -4.0, 5.0, -1.0 };
            for (int i = 0; i < 3; ++i) {
                const double y = (i - 1) * 7.0;
                p.drawLine(c + QPointF(-10, y), c + QPointF(10, y));
                p.save();
                p.setBrush(Qt::white);
                p.drawEllipse(c + QPointF(knobs[i], y), 2.8, 2.8);
                p.restore();
            }
            break;
        }
        }

        // Title + subtitle.
        QFont title_font = font();
        title_font.setPointSizeF(font().pointSizeF() * 1.55);
        title_font.setBold(true);
        p.setFont(title_font);
        p.setPen(Qt::white);
        const QRectF text_area(84, 16, r.width() - 130, 30); // clear of the close button
        p.drawText(text_area, Qt::AlignLeft | Qt::AlignVCenter, title_);

        QFont sub_font = font();
        sub_font.setPointSizeF(font().pointSizeF() * 0.95);
        p.setFont(sub_font);
        p.setPen(QColor(255, 255, 255, 215));
        p.drawText(QRectF(84, 46, r.width() - 130, 24), Qt::AlignLeft | Qt::AlignVCenter, subtitle_);
    }

    // ============================================================================
    // ShapeList
    // ============================================================================

    ShapeList::ShapeList(QWidget* parent) : QListWidget(parent) {
        setObjectName("shapeList");
        setViewMode(QListView::IconMode);
        setFlow(QListView::LeftToRight);
        setMovement(QListView::Static);
        setResizeMode(QListView::Adjust);
        setIconSize(PICTURE);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setSelectionMode(QAbstractItemView::SingleSelection);
        setCursor(Qt::PointingHandCursor);
    }

    void ShapeList::addShape(NodeShape shape, const QPixmap& picture, const QString& name, const QString& tip) {
        auto* item = new QListWidgetItem(QIcon(picture), name);
        item->setToolTip(tip);
        item->setData(Qt::UserRole, static_cast<int>(shape));
        item->setTextAlignment(Qt::AlignHCenter | Qt::AlignBottom);
        addItem(item);
        fitTiles();
    }

    bool ShapeList::event(QEvent* event) {
        const bool handled = QListWidget::event(event);
        // The font in use is known once the dialog's style reaches the list.
        if (event->type() == QEvent::Polish || event->type() == QEvent::FontChange) fitTiles();
        return handled;
    }

    void ShapeList::fitTiles() {
        constexpr int MARGIN = 8, ROOM_IN_A_ROW = 540;
        int width = 98;
        for (int i = 0; i < count(); ++i)
            width = std::max(width, fontMetrics().horizontalAdvance(item(i)->text()) + 24);
        const QSize tile(width, std::max(72, 56 + fontMetrics().height()));

        const int tiles = std::max(count(), 1);
        const bool one_row = tiles * width + MARGIN <= ROOM_IN_A_ROW;
        const int columns = one_row ? tiles : 2;
        const int rows = (tiles + columns - 1) / columns;
        setWrapping(!one_row);
        setGridSize(tile);
        for (int i = 0; i < count(); ++i) item(i)->setSizeHint(tile - QSize(6, 6));
        setFixedHeight(rows * tile.height() + MARGIN);
        setMinimumWidth(columns * width + MARGIN);
        // Two by two: no wider, or a third would go up to the first row.
        setMaximumWidth(one_row ? QWIDGETSIZE_MAX : columns * width + MARGIN);
    }

    // ============================================================================
    // TickBox
    // ============================================================================

    TickBox::TickBox(const QString& text, const QIcon& icon, QWidget* parent)
        : QAbstractButton(parent)
    {
        setText(text);
        setIcon(icon);
        setIconSize(QSize(30, 18));
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        QFont f = font();
        f.setWeight(QFont::DemiBold);
        setFont(f);
    }

    QSize TickBox::sizeHint() const {
        const QFontMetrics fm(font());
        int w = 1 + BOX + GAP + fm.horizontalAdvance(text()) + 2;
        if (!icon().isNull()) w += iconSize().width() + 6;
        const int h = std::max({ BOX + 4, fm.height() + 4, icon().isNull() ? 0 : iconSize().height() + 4 });
        return QSize(w, h);
    }

    void TickBox::enterEvent(QEnterEvent* event) {
        hovered_ = true;
        update();
        QAbstractButton::enterEvent(event);
    }

    void TickBox::leaveEvent(QEvent* event) {
        hovered_ = false;
        update();
        QAbstractButton::leaveEvent(event);
    }

    void TickBox::paintEvent(QPaintEvent*) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool enabled = isEnabled();

        // Box: same border width and radius on every side.
        const QRectF box(1.5, (height() - BOX) / 2.0 + 0.5, BOX - 1.0, BOX - 1.0);
        QColor border = isChecked() ? ACCENT : (hovered_ || hasFocus() ? ACCENT : QColor("#B8BDCC"));
        if (!enabled) border = QColor("#D6DAE4");
        p.setPen(QPen(border, 1.5));
        p.setBrush(isChecked() ? (enabled ? ACCENT : QColor("#C7C9D9")) : QColor(Qt::white));
        p.drawRoundedRect(box, 5, 5);

        if (isChecked()) {
            QPainterPath tick;
            tick.moveTo(box.left() + box.width() * 0.25, box.top() + box.height() * 0.52);
            tick.lineTo(box.left() + box.width() * 0.43, box.top() + box.height() * 0.70);
            tick.lineTo(box.left() + box.width() * 0.76, box.top() + box.height() * 0.32);
            p.setPen(QPen(Qt::white, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPath(tick);
        }

        int x = BOX + GAP + 1;
        if (!icon().isNull()) {
            const QSize is = iconSize();
            icon().paint(&p, QRect(x, (height() - is.height()) / 2, is.width(), is.height()),
                Qt::AlignCenter, enabled ? QIcon::Normal : QIcon::Disabled);
            x += is.width() + 6;
        }
        p.setPen(enabled ? QColor("#3A4050") : QColor("#A0A5B5"));
        p.drawText(QRect(x, 0, width() - x, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
    }

    // ============================================================================
    // ColorPickerButton
    // ============================================================================

    ColorPickerButton::ColorPickerButton(QWidget* parent)
        : QToolButton(parent)
    {
        setObjectName("pickerButton");
        setPopupMode(QToolButton::InstantPopup);
        setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        setIconSize(QSize(30, 18));
        setMinimumWidth(180);
        setCursor(Qt::PointingHandCursor);

        menu_ = new QMenu(this);
        menu_->setObjectName("colourMenu");
        setMenu(menu_);
        connect(menu_, &QMenu::aboutToShow, this, &ColorPickerButton::rebuildMenu);

        refreshFace();
    }

    void ColorPickerButton::setColour(const QColor& colour, bool automatic) {
        colour_ = colour;
        automatic_ = automatic;
        refreshFace();
    }

    void ColorPickerButton::refreshFace() {
        setIcon(QIcon(swatchPixmap(colour_, iconSize(), devicePixelRatioF())));
        setText(automatic_ ? Tr::tr("Automático") : hexOf(colour_));
        setToolTip(automatic_
            ? Tr::tr("Automático (%1): negro o blanco según el fondo").arg(hexOf(colour_))
            : hexOf(colour_));
    }

    void ColorPickerButton::rebuildMenu() {
        menu_->clear();

        auto* panel = new QWidget;
        auto* v = new QVBoxLayout(panel);
        v->setContentsMargins(10, 10, 10, 8);
        v->setSpacing(6);

        const qreal dpr = devicePixelRatioF();

        auto choose = [this](const QColor& c) {
            menu_->close();
            setColour(c, false);
            emit colourPicked(c);
        };

        auto makeSwatch = [&](const QColor& c) {
            auto* b = new QToolButton;
            b->setFixedSize(20, 20);
            b->setCursor(Qt::PointingHandCursor);
            b->setToolTip(hexOf(c));
            const bool selected = !automatic_ && c.rgb() == colour_.rgb();
            b->setStyleSheet(QStringLiteral(
                "QToolButton { background: %1; border: %2; border-radius: 4px; }"
                "QToolButton:hover { border: 2px solid #6366F1; }")
                .arg(c.name(), selected ? "2px solid #1F2330" : "1px solid rgba(0,0,0,45)"));
            connect(b, &QToolButton::clicked, this, [choose, c] { choose(c); });
            return b;
        };

        auto addGrid = [&](const QList<QColor>& colours, int columns) {
            auto* grid = new QGridLayout;
            grid->setSpacing(4);
            for (int i = 0; i < colours.size(); ++i)
                grid->addWidget(makeSwatch(colours[i]), i / columns, i % columns);
            grid->setColumnStretch(columns, 1); // keep short rows packed to the left
            v->addLayout(grid);
        };

        auto addCaption = [&](const QString& text) {
            auto* l = new QLabel(text);
            l->setStyleSheet("color: #8A90A2; font-size: 8pt; font-weight: 700;");
            v->addWidget(l);
        };

        if (automatic_available_) {
            auto* automatic = new QToolButton;
            automatic->setObjectName("paletteWide");
            automatic->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            automatic->setIcon(QIcon(swatchPixmap(colour_, QSize(18, 18), dpr)));
            automatic->setText(Tr::tr("Automático  —  negro o blanco según el fondo"));
            automatic->setCheckable(true);
            automatic->setChecked(automatic_);
            automatic->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            connect(automatic, &QToolButton::clicked, this, [this] {
                menu_->close();
                emit automaticPicked();
            });
            v->addWidget(automatic);
        }

        // Theme colours with tints (lighter) and shades (darker), as in Word.
        const QList<QColor> base = {
            QColor("#FFFFFF"), QColor("#000000"), QColor("#E7E6E6"), QColor("#44546A"), QColor("#4472C4"),
            QColor("#ED7D31"), QColor("#A5A5A5"), QColor("#FFC000"), QColor("#5B9BD5"), QColor("#70AD47") };
        QList<QColor> theme = base;
        for (int row = 0; row < 5; ++row) {
            for (const QColor& c : base) {
                const double l = c.lightnessF();
                if (l > 0.85) {
                    static const double darken[] = { 0.05, 0.15, 0.25, 0.35, 0.5 };
                    theme << mix(c, Qt::black, darken[row]);
                }
                else if (l < 0.1) {
                    static const double lighten[] = { 0.5, 0.35, 0.25, 0.15, 0.05 };
                    theme << mix(c, Qt::white, lighten[row]);
                }
                else {
                    static const double amount[] = { 0.8, 0.6, 0.4, 0.25, 0.5 };
                    theme << (row < 3 ? mix(c, Qt::white, amount[row]) : mix(c, Qt::black, amount[row]));
                }
            }
        }
        addCaption(Tr::tr("Colores del tema"));
        addGrid(theme, 10);

        addCaption(Tr::tr("Colores estándar"));
        addGrid({ QColor("#FFFFC8"), QColor("#C00000"), QColor("#FF0000"), QColor("#FFFF00"), QColor("#92D050"),
                  QColor("#00B050"), QColor("#00B0F0"), QColor("#0070C0"), QColor("#002060"), QColor("#7030A0") }, 10);

        addCaption(Tr::tr("Usados en el proyecto"));
        if (recent_.isEmpty()) {
            auto* none = new QLabel(Tr::tr("Aún no se ha elegido ningún color."));
            none->setStyleSheet("color: #A0A5B5; font-size: 8pt;");
            v->addWidget(none);
        }
        else {
            addGrid(recent_, 10);
        }

        auto* line = new QFrame;
        line->setFrameShape(QFrame::HLine);
        line->setStyleSheet("color: #E3E6EF;");
        v->addWidget(line);

        auto* more = new QToolButton;
        more->setObjectName("paletteWide");
        more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        {
            // Little colour wheel as the icon.
            QPixmap pm(QSize(18, 18) * dpr);
            pm.setDevicePixelRatio(dpr);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            QConicalGradient wheel(9, 9, 0);
            for (int i = 0; i <= 6; ++i) wheel.setColorAt(i / 6.0, QColor::fromHsvF(std::fmod(i / 6.0, 1.0), 0.85, 1.0));
            p.setPen(Qt::NoPen);
            p.setBrush(wheel);
            p.drawEllipse(QRectF(1, 1, 16, 16));
            more->setIcon(QIcon(pm));
        }
        more->setText(Tr::tr("Más colores…"));
        more->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(more, &QToolButton::clicked, this, [this] {
            menu_->close();
            QTimer::singleShot(0, this, &ColorPickerButton::openMoreColours);
        });
        v->addWidget(more);

        auto* action = new QWidgetAction(menu_);
        action->setDefaultWidget(panel);
        menu_->addAction(action);
    }

    void ColorPickerButton::openMoreColours() {
        for (int i = 0; i < recent_.size() && i < QColorDialog::customCount(); ++i)
            QColorDialog::setCustomColor(i, recent_[i]);

        const QColor chosen = QColorDialog::getColor(colour_, window(), Tr::tr("Más colores"),
            QColorDialog::DontUseNativeDialog);
        if (!chosen.isValid()) return;
        setColour(chosen, false);
        emit colourPicked(chosen);
    }

    // ============================================================================
    // FontSizeSelector
    // ============================================================================

    namespace {
        const QList<int>& fontPresets() {
            static const QList<int> presets = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 26, 28, 36, 48, 72 };
            return presets;
        }

        // "A" with a small up/down triangle, like Word's grow/shrink font buttons.
        QIcon sizeStepIcon(bool grow, qreal dpr) {
            const QSize size(22, 20);
            QPixmap pm(size * dpr);
            pm.setDevicePixelRatio(dpr);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            QFont f;
            f.setBold(true);
            f.setPixelSize(grow ? 15 : 12);
            p.setFont(f);
            p.setPen(INK);
            p.drawText(QRectF(0, 0, 14, 20), Qt::AlignCenter, QStringLiteral("A"));
            QPainterPath tri;
            if (grow) { tri.moveTo(15, 8); tri.lineTo(21, 8); tri.lineTo(18, 3); }
            else      { tri.moveTo(15, 4); tri.lineTo(21, 4); tri.lineTo(18, 9); }
            tri.closeSubpath();
            p.setPen(Qt::NoPen);
            p.setBrush(ACCENT);
            p.drawPath(tri);
            return QIcon(pm);
        }
    } // namespace

    FontSizeSelector::FontSizeSelector(QWidget* parent)
        : QWidget(parent)
    {
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(6);

        combo_ = new QComboBox(this);
        combo_->setEditable(true);
        combo_->setInsertPolicy(QComboBox::NoInsert);
        for (int s : fontPresets()) combo_->addItem(QString::number(s));
        combo_->setValidator(new QIntValidator(MIN_SIZE, MAX_SIZE, combo_));
        combo_->setFixedWidth(84);
        combo_->setToolTip(Tr::tr("Tamaño de fuente (pt)"));

        grow_ = new QToolButton(this);
        grow_->setObjectName("sizeButton");
        grow_->setIcon(sizeStepIcon(true, devicePixelRatioF()));
        grow_->setIconSize(QSize(22, 20));
        grow_->setToolTip(Tr::tr("Aumentar tamaño de fuente"));
        grow_->setCursor(Qt::PointingHandCursor);

        shrink_ = new QToolButton(this);
        shrink_->setObjectName("sizeButton");
        shrink_->setIcon(sizeStepIcon(false, devicePixelRatioF()));
        shrink_->setIconSize(QSize(22, 20));
        shrink_->setToolTip(Tr::tr("Disminuir tamaño de fuente"));
        shrink_->setCursor(Qt::PointingHandCursor);

        auto* unit = new QLabel(QStringLiteral("pt"), this);
        unit->setObjectName("hint");

        h->addWidget(combo_);
        h->addWidget(unit);
        h->addSpacing(4);
        h->addWidget(grow_);
        h->addWidget(shrink_);
        h->addStretch();

        // Live update while typing, as long as the text is a valid size.
        connect(combo_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
            bool ok = false;
            const int v = text.toInt(&ok);
            if (!ok || v < MIN_SIZE || v > MAX_SIZE || v == value_) return;
            value_ = v;
            emit valueChanged(value_);
        });
        connect(combo_->lineEdit(), &QLineEdit::editingFinished, this, &FontSizeSelector::commitText);
        // The field reports the end of editing only for a valid size: an
        // emptied field (or "0") must be put back too when the user leaves it.
        combo_->lineEdit()->installEventFilter(this);
        connect(grow_, &QToolButton::clicked, this, [this] { step(true); });
        connect(shrink_, &QToolButton::clicked, this, [this] { step(false); });

        setValue(value_);
    }

    void FontSizeSelector::setValue(int size) {
        size = std::clamp(size, MIN_SIZE, MAX_SIZE);
        const bool changed = size != value_;
        value_ = size;
        const QSignalBlocker block(combo_);
        combo_->setCurrentText(QString::number(size));
        if (changed) emit valueChanged(value_);
    }

    bool FontSizeSelector::eventFilter(QObject* watched, QEvent* event) {
        if (combo_ && watched == combo_->lineEdit()) {
            if (event->type() == QEvent::FocusOut) commitText();
            else if (event->type() == QEvent::KeyPress) {
                const int key = static_cast<QKeyEvent*>(event)->key();
                if (key == Qt::Key_Return || key == Qt::Key_Enter) commitText();
            }
        }
        return QWidget::eventFilter(watched, event);
    }

    void FontSizeSelector::commitText() {
        // Restore the last valid value if the text was left empty or invalid.
        bool ok = false;
        const int v = combo_->currentText().toInt(&ok);
        if (!ok || v < MIN_SIZE || v > MAX_SIZE) {
            const QSignalBlocker block(combo_);
            combo_->setCurrentText(QString::number(value_));
        }
    }

    void FontSizeSelector::step(bool grow) {
        const auto& presets = fontPresets();
        int next = value_;
        if (grow) {
            auto it = std::upper_bound(presets.begin(), presets.end(), value_);
            next = (it != presets.end()) ? *it : value_ + 10;
        }
        else {
            auto it = std::lower_bound(presets.begin(), presets.end(), value_);
            if (it != presets.begin()) next = *std::prev(it);
            else                       next = value_ - 1;
        }
        setValue(next);
    }

    // ============================================================================
    // NodePreview
    // ============================================================================

    NodePreview::NodePreview(QWidget* parent)
        : QWidget(parent)
    {
        setMinimumSize(300, 140);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

        // The size in pixels, in the bottom right corner: [ 100 × 50 px ↺ ], and
        // under it, for a Hogar, its black band: [ Banda negra 25 % ↺ ].
        auto* fields = new QFrame(this);
        fields->setObjectName("previewFields");
        fields_ = fields;
        auto* rows = new QVBoxLayout(fields);
        rows->setContentsMargins(6, 3, 4, 3);
        rows->setSpacing(2);
        auto* h = new QHBoxLayout;
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(2);
        rows->addLayout(h);
        auto makeSpin = [](double min, double max, const QString& what) {
            auto* spin = new QSpinBox;
            spin->setObjectName("previewSpin");
            spin->setRange(static_cast<int>(min), static_cast<int>(max));
            spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
            spin->setKeyboardTracking(false); // one change per typed value, not per digit
            spin->setAlignment(Qt::AlignCenter);
            spin->setFixedWidth(46);
            spin->setToolTip(Tr::tr("%1 de la caja, en píxeles (de %2 a %3)")
                .arg(what).arg(static_cast<int>(min)).arg(static_cast<int>(max)));
            return spin;
        };
        auto makeUnit = [](const QString& text) {
            auto* label = new QLabel(text);
            label->setObjectName("previewUnit");
            return label;
        };
        width_ = makeSpin(MIN_NODE_WIDTH, MAX_NODE_WIDTH, Tr::tr("Ancho"));
        height_ = makeSpin(MIN_NODE_HEIGHT, MAX_NODE_HEIGHT, Tr::tr("Alto"));
        reset_ = new QToolButton;
        reset_->setObjectName("previewReset");
        reset_->setText(QStringLiteral("↺"));
        reset_->setCursor(Qt::PointingHandCursor);
        reset_->setToolTip(Tr::tr("Volver al tamaño de la forma (y seguirlo si cambia)"));
        h->addWidget(width_);
        h->addWidget(makeUnit(QStringLiteral("×")));
        h->addWidget(height_);
        h->addWidget(makeUnit(QStringLiteral("px")));
        h->addSpacing(6);
        h->addWidget(reset_);

        connect(width_, &QSpinBox::valueChanged, this, [this](int v) {
            if (!syncing_) emit sizeEdited(static_cast<double>(v), attributes_.height);
        });
        connect(height_, &QSpinBox::valueChanged, this, [this](int v) {
            if (!syncing_) emit sizeEdited(attributes_.width, static_cast<double>(v));
        });
        connect(reset_, &QToolButton::clicked, this, [this] { emit sizeEdited(std::nullopt, std::nullopt); });

        ashes_row_ = new QWidget;
        auto* a = new QHBoxLayout(ashes_row_);
        a->setContentsMargins(0, 0, 0, 0);
        a->setSpacing(2);
        ashes_ = makeSpin(MIN_ASHES_SHARE * 100.0, MAX_ASHES_SHARE * 100.0, Tr::tr("Altura de la banda negra"));
        ashes_->setToolTip(Tr::tr("Altura de la banda negra, en porcentaje de la caja (de %1 a %2)")
            .arg(qRound(MIN_ASHES_SHARE * 100.0)).arg(qRound(MAX_ASHES_SHARE * 100.0)));
        ashes_reset_ = new QToolButton;
        ashes_reset_->setObjectName("previewReset");
        ashes_reset_->setText(QStringLiteral("↺"));
        ashes_reset_->setCursor(Qt::PointingHandCursor);
        ashes_reset_->setToolTip(Tr::tr("Volver a la banda negra de la forma (y seguirla si cambia)"));
        a->addStretch();
        a->addWidget(makeUnit(Tr::tr("Banda negra")));
        a->addSpacing(4);
        a->addWidget(ashes_);
        a->addWidget(makeUnit(QStringLiteral("%")));
        a->addSpacing(6);
        a->addWidget(ashes_reset_);
        rows->addWidget(ashes_row_);
        connect(ashes_, &QSpinBox::valueChanged, this, [this](int v) {
            if (!syncing_) emit ashesEdited(v / 100.0);
        });
        connect(ashes_reset_, &QToolButton::clicked, this, [this] { emit ashesEdited(std::nullopt); });
        ashes_row_->setVisible(false);
        fields_->setVisible(false);
    }

    void NodePreview::setAttributes(const NodeAttributes& attributes) {
        attributes_ = attributes;
        syncFields();
        if (!drag_edges_) zoomToFit(); // while dragging, the zoom holds so the box follows the mouse
        update();
    }

    void NodePreview::setBoxSizes(const BoxSizes& sizes) {
        box_sizes_ = sizes;
        syncFields();
        zoomToFit();
        update();
    }

    void NodePreview::setResizable(bool resizable) {
        resizable_ = resizable;
        fields_->setVisible(resizable);
        setMouseTracking(resizable);
        // Never above a height it was given (the fusion dialog keeps it low).
        setMinimumHeight(std::min(resizable ? 220 : 140, maximumHeight()));
        updateGeometry();
        scale_ = 0.0;
        update();
    }

    void NodePreview::paintEvent(QPaintEvent*) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        // Dotted "canvas" card.
        const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath card_path;
        card_path.addRoundedRect(card, 14, 14);
        p.fillPath(card_path, QColor("#FBFBFE"));
        p.save();
        p.setClipPath(card_path);
        p.setPen(QPen(QColor("#DCDFEA"), 1.6, Qt::SolidLine, Qt::RoundCap));
        for (double x = 10; x < card.width(); x += 16)
            for (double y = 10; y < card.height(); y += 16)
                p.drawPoint(QPointF(x, y));
        p.restore();
        p.setPen(QPen(QColor("#E3E6EF"), 1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(card_path);

        const bool own_size = attributes_.width || attributes_.height;
        if (resizable_) {
            QFont small = font();
            small.setPointSizeF(8.0);
            p.setFont(small);
            p.setPen(MUTED);
            p.drawText(card.adjusted(14, 7, -14, 0), Qt::AlignLeft | Qt::AlignTop, attributes_.hasAshes()
                ? Tr::tr("Arrastra los bordes o la línea de la banda negra")
                : Tr::tr("Arrastra los bordes de la caja para cambiar su tamaño"));

            if (own_size) {
                // Legend of the shadow, level with the size fields.
                const double y = fields_->geometry().center().y();
                const QRectF swatch(card.left() + 14.0, y - 5.0, 16.0, 10.0);
                QColor fill = ACCENT;
                fill.setAlpha(28);
                p.setBrush(fill);
                QColor dash = ACCENT;
                dash.setAlpha(170);
                p.setPen(QPen(dash, 1.0, Qt::DashLine));
                p.drawRoundedRect(swatch, 2, 2);
                p.setPen(MUTED);
                p.drawText(QRectF(swatch.right() + 6.0, y - 10.0, 160.0, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                    Tr::tr("Tamaño de la forma"));
            }
        }

        // The node, scaled to fit (up to 1.6x so small nodes read well).
        const double scale = scale_ > 0.0 ? scale_ : fitScale();
        const QSizeF box = nv::boxSize(attributes_, &box_sizes_);
        const QRectF node_box(-box.width() / 2.0, -box.height() / 2.0, box.width(), box.height());
        const QPointF ghost_size(NodeAttributes::defaultWidth(attributes_.shape, &box_sizes_),
            NodeAttributes::defaultHeight(attributes_.shape, &box_sizes_));
        const QPainterPath ghost = nv::shapePath(attributes_.shape, QRectF(-ghost_size / 2.0, QSizeF(ghost_size.x(), ghost_size.y())));
        const bool show_ghost = resizable_ && own_size;

        p.save();
        p.setClipPath(card_path);
        p.translate(stage().center());
        p.scale(scale, scale);

        // The shape's default size, as a shadow behind the box...
        if (show_ghost) {
            QColor fill = ACCENT;
            fill.setAlpha(26);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawPath(ghost);
        }

        // Soft drop shadow.
        p.save();
        p.translate(2.5, 3.5);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(31, 35, 48, 28));
        p.drawPath(nv::shapePath(attributes_.shape, node_box));
        p.restore();

        nv::PaintOptions opts;
        opts.sizes = &box_sizes_;
        nv::paintNode(&p, attributes_, node_box, opts);

        // ...whose outline still shows where the box covers it.
        if (show_ghost) {
            QColor dash = ACCENT;
            dash.setAlpha(150);
            p.setPen(QPen(dash, 1.2 / scale, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawPath(ghost);
        }

        if (resizable_)
            nv::paintResizeFrame(&p, node_box, drag_edges_ ? drag_edges_ : hover_edges_, 1.0 / scale);
        // A Hogar's ashes: the line between the two parts can be dragged too.
        if (resizable_ && attributes_.hasAshes()) {
            const double share = attributes_.ashesShare(&box_sizes_);
            const bool active = drag_ashes_ || hover_ashes_;
            nv::paintAshesHandle(&p, attributes_.shape, node_box, share, active, 1.0 / scale);
            if (active) nv::paintAshesChip(&p, node_box, share, 1.0 / scale);
        }
        p.restore();
    }

    void NodePreview::resizeEvent(QResizeEvent* event) {
        QWidget::resizeEvent(event);
        fields_->adjustSize();
        fields_->move(width() - fields_->width() - 12, height() - fields_->height() - 10);
        if (zoom_) zoom_->stop();
        scale_ = fitScale();
    }

    // ── Geometry ──────────────────────────────────────────────────────────────────

    QRectF NodePreview::stage() const {
        const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (!resizable_) return card;
        return card.adjusted(0.0, 24.0, 0.0, -(fields_->height() + 14.0)); // under the hint, over the fields
    }

    double NodePreview::fitScale() const {
        const QRectF s = stage();
        QSizeF box = nv::boxSize(attributes_, &box_sizes_);
        if (resizable_) // its shadow must fit too
            box = box.expandedTo(QSizeF(NodeAttributes::defaultWidth(attributes_.shape, &box_sizes_),
                NodeAttributes::defaultHeight(attributes_.shape, &box_sizes_)));
        const double room_y = resizable_ ? 26.0 : 36.0; // the stage already leaves room above and below
        return std::max(0.05, std::min({ 1.6, (s.width() - 40.0) / box.width(), (s.height() - room_y) / box.height() }));
    }

    QRectF NodePreview::boxRect() const {
        const QSizeF box = nv::boxSize(attributes_, &box_sizes_) * (scale_ > 0.0 ? scale_ : fitScale());
        return QRectF(stage().center() - QPointF(box.width(), box.height()) / 2.0, box);
    }

    void NodePreview::zoomToFit() {
        const double target = fitScale();
        if (scale_ <= 0.0 || !isVisible()) {
            if (zoom_) zoom_->stop();
            scale_ = target;
            return;
        }
        if (std::abs(target - scale_) < 1e-3) return;
        if (zoom_) zoom_->stop();
        zoom_ = new QVariantAnimation(this);
        zoom_->setDuration(240);
        zoom_->setStartValue(scale_);
        zoom_->setEndValue(target);
        zoom_->setEasingCurve(QEasingCurve::OutCubic);
        connect(zoom_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            scale_ = v.toDouble();
            update();
        });
        zoom_->start(QAbstractAnimation::DeleteWhenStopped);
    }

    void NodePreview::syncFields() {
        syncing_ = true;
        width_->setValue(qRound(attributes_.boxWidth(&box_sizes_)));
        height_->setValue(qRound(attributes_.boxHeight(&box_sizes_)));
        // A side the box does not have shows, greyed, the shape's default it follows.
        for (auto [spin, inherited] : { std::pair{ width_, !attributes_.width }, std::pair{ height_, !attributes_.height } }) {
            if (spin->property("inherited").toBool() != inherited) {
                spin->setProperty("inherited", inherited);
                dialog_theme::repolish(spin);
            }
        }
        reset_->setEnabled(attributes_.width || attributes_.height);

        // The ashes' row, only for a Hogar; greyed while it follows its shape's.
        ashes_->setValue(qRound(attributes_.ashesShare(&box_sizes_) * 100.0));
        if (ashes_->property("inherited").toBool() != !attributes_.ashes) {
            ashes_->setProperty("inherited", !attributes_.ashes);
            dialog_theme::repolish(ashes_);
        }
        ashes_reset_->setEnabled(attributes_.ashes.has_value());
        if (ashes_row_->isVisibleTo(fields_) != attributes_.hasAshes()) {
            ashes_row_->setVisible(attributes_.hasAshes());
            // The fields grow or shrink in their corner, and the stage with them.
            fields_->adjustSize();
            fields_->move(width() - fields_->width() - 12, height() - fields_->height() - 10);
            if (!drag_edges_) zoomToFit();
        }
        syncing_ = false;
    }

    // ── Dragging the edges ────────────────────────────────────────────────────────

    namespace {
        constexpr double PREVIEW_HANDLE_REACH = 7.0;
    }

    void NodePreview::mousePressEvent(QMouseEvent* event) {
        if (resizable_ && event->button() == Qt::LeftButton) {
            const int edges = nv::resizeEdgesAt(boxRect(), event->position(), PREVIEW_HANDLE_REACH);
            if (edges) {
                if (zoom_) zoom_->stop(); // the box stays under the mouse while it is dragged
                drag_edges_ = edges;
                press_pos_ = event->position();
                press_size_ = nv::boxSize(attributes_, &box_sizes_);
                update();
                return;
            }
            if (onAshesLine(event->position())) {
                drag_ashes_ = true;
                update();
                return;
            }
        }
        QWidget::mousePressEvent(event);
    }

    bool NodePreview::onAshesLine(const QPointF& pos) const {
        return resizable_ && attributes_.hasAshes()
            && nv::onAshesLine(boxRect(), attributes_.ashesShare(&box_sizes_), pos, PREVIEW_HANDLE_REACH);
    }

    void NodePreview::mouseMoveEvent(QMouseEvent* event) {
        if (drag_edges_) {
            const QSizeF size = nv::resizedBox(press_size_, drag_edges_, (event->position() - press_pos_) / scale_);
            // Only what is dragged becomes the box's own: the other side keeps following its shape.
            std::optional<double> w = attributes_.width;
            std::optional<double> h = attributes_.height;
            if (drag_edges_ & (nv::ResizeLeft | nv::ResizeRight)) w = size.width();
            if (drag_edges_ & (nv::ResizeTop | nv::ResizeBottom)) h = size.height();
            if (w != attributes_.width || h != attributes_.height) emit sizeEdited(w, h);
            return;
        }
        if (drag_ashes_) {
            // The ashes become the box's own as soon as the line moves.
            const double share = nv::ashesShareAt(boxRect(), event->position().y());
            if (share != attributes_.ashesShare(&box_sizes_) || !attributes_.ashes) emit ashesEdited(share);
            return;
        }
        if (!resizable_) return;
        const int edges = nv::resizeEdgesAt(boxRect(), event->position(), PREVIEW_HANDLE_REACH);
        const bool ashes = !edges && onAshesLine(event->position());
        if (edges == hover_edges_ && ashes == hover_ashes_) return;
        hover_edges_ = edges;
        hover_ashes_ = ashes;
        if (edges)       setCursor(nv::resizeCursor(edges));
        else if (ashes)  setCursor(Qt::SizeVerCursor);
        else             unsetCursor();
        update();
    }

    void NodePreview::mouseReleaseEvent(QMouseEvent* event) {
        if (drag_edges_ && event->button() == Qt::LeftButton) {
            drag_edges_ = 0;
            hover_edges_ = nv::resizeEdgesAt(boxRect(), event->position(), PREVIEW_HANDLE_REACH);
            zoomToFit(); // the box and its shadow back in sight
            update();
            return;
        }
        if (drag_ashes_ && event->button() == Qt::LeftButton) {
            drag_ashes_ = false;
            hover_ashes_ = onAshesLine(event->position());
            update();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void NodePreview::leaveEvent(QEvent* event) {
        if (!drag_edges_ && !drag_ashes_ && (hover_edges_ || hover_ashes_)) {
            hover_edges_ = 0;
            hover_ashes_ = false;
            unsetCursor();
            update();
        }
        QWidget::leaveEvent(event);
    }

    // ============================================================================
    // NodeAttributesForm
    // ============================================================================

    NodeAttributesForm::NodeAttributesForm(const NodeAttributes& initial,
        const QList<QColor>& recent_colours, QWidget* parent)
        : QWidget(parent)
    {
        build(recent_colours);
        setAttributes(initial);
    }

    NodeAttributesForm::NodeAttributesForm(const NodeAttributes& initial,
        const QList<QColor>& recent_colours,
        const NodeAttributes& left, const QString& left_title,
        const NodeAttributes& right, const QString& right_title,
        QWidget* parent)
        : QWidget(parent)
        , left_(left)
        , right_(right)
        , left_title_(left_title)
        , right_title_(right_title)
    {
        build(recent_colours);
        setAttributes(initial);
    }

    NodeAttributes NodeAttributesForm::attributes() const {
        NodeAttributes a = current_;
        a.name = name_->text().trimmed().toStdString();
        return a;
    }

    void NodeAttributesForm::setAttributes(const NodeAttributes& attributes) {
        current_ = attributes;
        if (current_.isFire()) {
            current_.applyFireColours(); // boxes saved when a Capa negra was white
            // Colours before the fire are unknown: fall back to the defaults.
            const NodeAttributes defaults;
            pre_fire_colour_ = defaults.colour;
            pre_fire_font_colour_ = defaults.font_colour;
            pre_fire_font_auto_ = true;
            font_auto_ = true;
        }
        else {
            font_auto_ = nv::toQColor(current_.font_colour).rgb()
                == nv::contrastingTextColour(nv::toQColor(current_.colour)).rgb();
        }
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::setBoxSize(std::optional<double> width, std::optional<double> height) {
        if (current_.width == width && current_.height == height) return;
        current_.width = width;
        current_.height = height;
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::setAshes(std::optional<double> share) {
        if (current_.ashes == share) return;
        current_.ashes = share;
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::setProject(const app_logic::ProjectSettings* project) {
        if (project) project_ = *project;
        else         project_.reset();
        // The sizes shown on each side when merging are the project's.
        if (left_ && right_ && merge_rows_[Size].left_chip) {
            const BoxSizes* sizes = project_ ? &project_->layout.box_sizes : nullptr;
            if (auto* l = merge_rows_[Size].left_chip->findChild<QLabel*>("chipText")) setChipText(l, sizeText(*left_, sizes));
            if (auto* r = merge_rows_[Size].right_chip->findChild<QLabel*>("chipText")) setChipText(r, sizeText(*right_, sizes));
        }
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::focusName() {
        name_->setFocus();
        name_->selectAll();
    }

    void NodeAttributesForm::setFontSizeForAllAvailable(bool available) {
        font_size_all_->setVisible(available);
        if (!available) font_size_all_->setChecked(false);
    }

    bool NodeAttributesForm::fontSizeForAll() const {
        return !font_size_all_->isHidden() && font_size_all_->isChecked();
    }

    void NodeAttributesForm::setDiagramDefaultsAvailable(bool available) {
        for (TickBox* box : { colour_default_, font_colour_default_, font_size_default_ }) {
            box->setVisible(available);
            if (!available) box->setChecked(false);
        }
    }

    bool NodeAttributesForm::colourAsDefault() const {
        return !colour_default_->isHidden() && colour_default_->isEnabled() && colour_default_->isChecked();
    }

    bool NodeAttributesForm::fontColourAsDefault() const {
        return !font_colour_default_->isHidden() && font_colour_default_->isEnabled()
            && font_colour_default_->isChecked();
    }

    bool NodeAttributesForm::fontSizeAsDefault() const {
        return !font_size_default_->isHidden() && font_size_default_->isChecked();
    }

    // ── Building ──────────────────────────────────────────────────────────────────

    void NodeAttributesForm::build(const QList<QColor>& recent_colours) {
        const bool merge = left_.has_value();

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);

        auto* card = new QFrame(this);
        card->setObjectName("card");
        outer->addWidget(card);

        auto* grid = new QGridLayout(card);
        grid->setContentsMargins(20, 14, 20, 18);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(8);

        // Column layout: normal = [label][editor]; merge = [left value][label][editor][right value].
        const int label_col = merge ? 1 : 0;
        const int editor_col = merge ? 2 : 1;
        const int columns = merge ? 4 : 2;
        grid->setColumnStretch(editor_col, 1);
        if (merge) {
            // Compact, so every row fits on a laptop's screen without scrolling.
            grid->setHorizontalSpacing(16);
            grid->setVerticalSpacing(6);
        }

        int row = 0;
        if (merge) {
            // The two boxes on either side of the result, whose preview the dialog
            // places in between (placeResultPreview).
            grid->addWidget(createSideHeader(*left_, left_title_, true), row, 0, Qt::AlignVCenter);
            result_slot_ = new QVBoxLayout;
            result_slot_->setContentsMargins(0, 0, 0, 6);
            grid->addLayout(result_slot_, row, 1, 1, 2);
            grid->addWidget(createSideHeader(*right_, right_title_, false), row, 3, Qt::AlignVCenter);
            ++row;
        }

        // Merging, each row's label already names it: no section titles, to save room.
        auto addSection = [&](const QString& title) {
            if (!merge) grid->addWidget(sectionTitle(title), row++, 0, 1, columns);
        };

        auto addField = [&](Field field, const QString& label) {
            if (!label.isEmpty())
                grid->addWidget(fieldLabel(label), row, label_col, Qt::AlignRight | Qt::AlignVCenter);
            grid->addWidget(createEditor(field, recent_colours), row, editor_col);
            if (merge) {
                MergeRow& mr = merge_rows_[field];
                mr.left_chip = createChip(field, *left_, true);
                mr.right_chip = createChip(field, *right_, false);
                grid->addWidget(mr.left_chip, row, 0, Qt::AlignVCenter);
                grid->addWidget(mr.right_chip, row, 3, Qt::AlignVCenter);
            }
            ++row;
        };

        addSection(Tr::tr("Identidad"));
        addField(Name, Tr::tr("Nombre"));
        addField(Shape, Tr::tr("Forma"));
        if (merge) addField(Size, Tr::tr("Tamaño"));
        addSection(Tr::tr("Apariencia"));
        addField(Colour, Tr::tr("Color de fondo"));
        addField(FontColour, Tr::tr("Color del texto"));
        addField(FontSize, Tr::tr("Tamaño de fuente"));
        addSection(Tr::tr("Estado"));
        // The tick boxes already say it all, under their section; merging, there is none.
        addField(Fire, merge ? Tr::tr("Estado") : QString());
    }

    void NodeAttributesForm::placeResultPreview(QWidget* preview) {
        if (!result_slot_) return;
        result_slot_->addWidget(preview, 0, Qt::AlignHCenter);
        // The name's field ends where the preview does, wherever the layout puts it.
        result_preview_ = preview;
        preview->installEventFilter(this);
    }

    bool NodeAttributesForm::eventFilter(QObject* watched, QEvent* event) {
        if (watched == result_preview_ && (event->type() == QEvent::Move || event->type() == QEvent::Resize))
            QTimer::singleShot(0, this, [this] { alignNameWithPreview(); }); // once the row is laid out too
        return QWidget::eventFilter(watched, event);
    }

    void NodeAttributesForm::alignNameWithPreview() {
        if (!result_preview_ || !name_ || name_->parentWidget() != result_preview_->parentWidget()) return;
        const int width = result_preview_->geometry().right() - name_->geometry().left() + 1;
        if (width >= name_->minimumSizeHint().width() && width != name_->maximumWidth())
            name_->setMaximumWidth(width);
    }

    QWidget* NodeAttributesForm::createEditor(Field field, const QList<QColor>& recent_colours) {
        const qreal dpr = devicePixelRatioF();
        // The editor with its tick boxes stacked on its right, in one column across the rows.
        auto withTicks = [](QWidget* editor, std::initializer_list<TickBox*> ticks) {
            auto* wrap = new QWidget;
            auto* h = new QHBoxLayout(wrap);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(14);
            editor->setFixedWidth(EDITOR_WIDTH);
            h->addWidget(editor, 0, Qt::AlignVCenter); // level with its label, in the middle of its ticks
            auto* column = new QVBoxLayout;
            column->setSpacing(6);
            for (TickBox* tick : ticks) column->addWidget(tick, 0, Qt::AlignLeft);
            h->addLayout(column);
            h->addStretch();
            return wrap;
        };
        switch (field) {
        case Name: {
            name_ = new QLineEdit;
            name_->setPlaceholderText(Tr::tr("Nombre de la caja"));
            name_->setClearButtonEnabled(true);
            name_->setMinimumWidth(220);
            connect(name_, &QLineEdit::textEdited, this, [this](const QString& text) {
                current_.name = text.toStdString();
                sync();
                emit attributesChanged();
            });
            return name_;
        }
        case Shape: {
            auto* shapes = new ShapeList;
            for (NodeShape s : { NodeShape::Rectangle, NodeShape::RoundedRectangle,
                                 NodeShape::Circle, NodeShape::Rhombus })
                shapes->addShape(s, renderNodeIcon(iconAttributes(s), ShapeList::PICTURE, dpr),
                    shapeTileName(s), shapeName(s));
            shape_ = shapes;
            connect(shape_, &QListWidget::currentRowChanged, this, [this](int r) {
                if (syncing_ || r < 0) return;
                current_.shape = static_cast<NodeShape>(shape_->item(r)->data(Qt::UserRole).toInt());
                sync();
                emit attributesChanged();
            });
            return shape_;
        }
        case Size: {
            // Only shown: the size is changed in the preview.
            size_ = new QLabel;
            size_->setToolTip(Tr::tr("Cambia el tamaño en la vista previa, arrastrando los bordes de la caja"));
            return size_;
        }
        case Colour: {
            colour_ = new ColorPickerButton;
            colour_->setRecentColours(recent_colours);
            connect(colour_, &ColorPickerButton::colourPicked, this, [this](const QColor& c) {
                rememberPicked(c);
                setBackground(c);
            });
            colour_default_ = new TickBox(Tr::tr("Establecer por defecto en el esquema"));
            colour_default_->setToolTip(Tr::tr("Las cajas nuevas de este esquema tendrán este color de fondo"));
            colour_default_->setVisible(false);
            return withTicks(colour_, { colour_default_ });
        }
        case FontColour: {
            font_colour_ = new ColorPickerButton;
            font_colour_->setRecentColours(recent_colours);
            font_colour_->setAutomaticAvailable(true);
            connect(font_colour_, &ColorPickerButton::colourPicked, this, [this](const QColor& c) {
                rememberPicked(c);
                setFontColourManual(c);
            });
            connect(font_colour_, &ColorPickerButton::automaticPicked, this, [this] { setFontColourAutomatic(); });
            font_colour_default_ = new TickBox(Tr::tr("Establecer por defecto en el esquema"));
            font_colour_default_->setToolTip(Tr::tr("Las cajas nuevas de este esquema tendrán este color de texto"));
            font_colour_default_->setVisible(false);
            return withTicks(font_colour_, { font_colour_default_ });
        }
        case FontSize: {
            font_size_ = new FontSizeSelector;
            connect(font_size_, &FontSizeSelector::valueChanged, this, [this](int v) {
                if (syncing_) return;
                current_.font_size = v;
                sync();
                emit attributesChanged();
            });
            font_size_all_ = new TickBox(Tr::tr("Aplicar a todas las cajas del esquema"));
            font_size_all_->setToolTip(Tr::tr("Las demás cajas del esquema tomarán también este tamaño de fuente"));
            font_size_all_->setVisible(false);
            font_size_default_ = new TickBox(Tr::tr("Establecer por defecto en el esquema"));
            font_size_default_->setToolTip(Tr::tr("Las cajas nuevas de este esquema tendrán este tamaño de fuente"));
            font_size_default_->setVisible(false);
            // Stacked as before: giving the size to every box, then making it the default.
            QWidget* wrap = withTicks(font_size_, { font_size_all_, font_size_default_ });
            return wrap;
        }
        case Fire: {
            auto* wrap = new QWidget;
            auto* v = new QVBoxLayout(wrap);
            v->setContentsMargins(0, 0, 0, 0);
            v->setSpacing(4);
            auto* h = new QHBoxLayout;
            h->setSpacing(18);

            fire_ = new TickBox(fireName(FireState::Fire),
                QIcon(renderNodeIcon(iconAttributes(NodeShape::Rectangle, FireState::Fire), QSize(30, 18), dpr)));
            ashes_ = new TickBox(fireName(FireState::FireWithAshes),
                QIcon(renderNodeIcon(iconAttributes(NodeShape::Rectangle, FireState::FireWithAshes), QSize(30, 18), dpr)));

            // Mutually exclusive, but both may be unticked.
            connect(fire_, &TickBox::toggled, this, [this](bool on) {
                if (syncing_) return;
                setFireState(on ? FireState::Fire
                    : (ashes_->isChecked() ? FireState::FireWithAshes : FireState::None));
            });
            connect(ashes_, &TickBox::toggled, this, [this](bool on) {
                if (syncing_) return;
                setFireState(on ? FireState::FireWithAshes
                    : (fire_->isChecked() ? FireState::Fire : FireState::None));
            });

            h->addWidget(fire_);
            h->addWidget(ashes_);
            h->addStretch();
            v->addLayout(h);
            return wrap;
        }
        default:
            return new QWidget;
        }
    }

    QPushButton* NodeAttributesForm::createChip(Field field, const NodeAttributes& side, bool left) {
        // A card with the side's value; clicking it takes that value. Its labels let
        // the clicks through to it.
        auto* chip = new QPushButton;
        chip->setObjectName("chip");
        chip->setCursor(Qt::PointingHandCursor);
        chip->setAutoDefault(false);
        chip->setFixedWidth(CHIP_WIDTH);
        chip->setToolTip(style::plainTip(Tr::tr("Quedarse con el valor de %1").arg(left ? left_title_ : right_title_)));
        auto* h = new QHBoxLayout(chip);
        h->setContentsMargins(8, 6, 8, 6);
        h->setSpacing(6);
        const qreal dpr = devicePixelRatioF();

        // The arrow towards the result, filled on the side its value comes from.
        auto* arrow = new QLabel(left ? QStringLiteral("→") : QStringLiteral("←"));
        arrow->setObjectName("chipArrow");
        arrow->setAlignment(Qt::AlignCenter);
        arrow->setFixedSize(22, 22);
        if (!left) h->addWidget(arrow);

        bool has_picture = false;
        auto addIcon = [&](const QPixmap& pm) {
            has_picture = true;
            auto* icon = new QLabel;
            icon->setPixmap(pm);
            h->addWidget(icon);
        };
        auto addText = [&](const QString& text) {
            auto* label = new QLabel;
            label->setObjectName("chipText");
            label->setTextFormat(Qt::PlainText); // the field as typed, never as HTML
            setChipText(label, text, has_picture);
            h->addWidget(label, 1);
        };
        connect(chip, &QPushButton::clicked, this, [this, field, left] { takeField(field, left ? *left_ : *right_); });

        switch (field) {
        case Name:
            addText(QString::fromStdString(side.name));
            break;
        case Shape:
            addIcon(renderNodeIcon(iconAttributes(side.shape), QSize(26, 18), dpr));
            addText(shapeName(side.shape));
            break;
        case Size:
            addText(sizeText(side, project_ ? &project_->layout.box_sizes : nullptr));
            break;
        case Colour:
            addIcon(swatchPixmap(nv::toQColor(side.colour), QSize(22, 16), dpr));
            addText(hexOf(nv::toQColor(side.colour)));
            break;
        case FontColour:
            addIcon(swatchPixmap(nv::toQColor(side.font_colour), QSize(22, 16), dpr));
            addText(hexOf(nv::toQColor(side.font_colour)));
            break;
        case FontSize:
            addText(QStringLiteral("%1 pt").arg(side.font_size));
            break;
        case Fire:
            if (side.isFire())
                addIcon(renderNodeIcon(iconAttributes(NodeShape::Rectangle, side.fire), QSize(26, 16), dpr));
            addText(fireName(side.fire));
            break;
        default:
            break;
        }
        if (left) {
            h->addStretch();
            h->addWidget(arrow);
        }
        chip->setMinimumHeight(h->sizeHint().height()); // a button sizes itself by its text, not its layout
        return chip;
    }

    QWidget* NodeAttributesForm::createSideHeader(const NodeAttributes& side, const QString& title, bool left) {
        auto* frame = new QFrame;
        frame->setObjectName("sideHeader");
        frame->setFixedWidth(CHIP_WIDTH); // over its column of values
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(10, 8, 10, 10);
        v->setSpacing(6);

        // No title: the node's name is already visible inside its preview.
        auto* preview = new QLabel;
        preview->setPixmap(renderNodeIcon(side, QSize(150, 70), devicePixelRatioF()));
        preview->setAlignment(Qt::AlignCenter);
        v->addWidget(preview);

        auto* take_all = new QPushButton(left ? Tr::tr("Conservar todo  →") : Tr::tr("←  Conservar todo"));
        take_all->setObjectName("ghost");
        take_all->setCursor(Qt::PointingHandCursor);
        take_all->setToolTip(style::plainTip(Tr::tr("Usar todos los valores de %1").arg(title)));
        connect(take_all, &QPushButton::clicked, this, [this, left] { takeAll(left ? *left_ : *right_); });
        v->addWidget(take_all, 0, Qt::AlignCenter);
        return frame;
    }

    // ── Mutations ─────────────────────────────────────────────────────────────────

    void NodeAttributesForm::rememberPicked(const QColor& colour) {
        picked_colours_.removeAll(colour);
        picked_colours_.prepend(colour);
    }

    void NodeAttributesForm::setBackground(const QColor& colour) {
        if (current_.isFire()) return; // locked by the fire state
        current_.colour = nv::fromQColor(colour);
        if (font_auto_)
            current_.font_colour = nv::fromQColor(nv::contrastingTextColour(colour));
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::setFontColourManual(const QColor& colour) {
        if (current_.isFire()) return;
        font_auto_ = false;
        current_.font_colour = nv::fromQColor(colour);
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::setFontColourAutomatic() {
        if (current_.isFire()) return;
        font_auto_ = true;
        current_.font_colour = nv::fromQColor(nv::contrastingTextColour(nv::toQColor(current_.colour)));
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::setFireState(FireState fire) {
        if (current_.fire == fire) {
            sync();
            return;
        }
        if (!current_.isFire() && fire != FireState::None) {
            // Entering a fire state: remember the colours the state is about to impose on.
            pre_fire_colour_ = current_.colour;
            pre_fire_font_colour_ = current_.font_colour;
            pre_fire_font_auto_ = font_auto_;
        }
        else if (current_.isFire() && fire == FireState::None) {
            // Leaving the fire state: give the user back their colours.
            current_.colour = pre_fire_colour_;
            current_.font_colour = pre_fire_font_colour_;
            font_auto_ = pre_fire_font_auto_;
        }
        current_.fire = fire;
        current_.applyFireColours(); // also when switching between the two states
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::takeField(Field field, const NodeAttributes& side) {
        switch (field) {
        case Name:
            current_.name = side.name;
            break;
        case Shape:
            current_.shape = side.shape;
            break;
        case Size:
            current_.width = side.width;
            current_.height = side.height;
            break;
        case Colour:
            setBackground(nv::toQColor(side.colour));
            return;
        case FontColour: {
            if (current_.isFire()) return;
            const QColor c = nv::toQColor(side.font_colour);
            font_auto_ = c.rgb() == nv::contrastingTextColour(nv::toQColor(current_.colour)).rgb();
            current_.font_colour = side.font_colour;
            break;
        }
        case FontSize:
            current_.font_size = side.font_size;
            break;
        case Fire:
            current_.ashes = side.ashes; // a Hogar comes with its ashes
            setFireState(side.fire);
            return;
        default:
            break;
        }
        sync();
        emit attributesChanged();
    }

    void NodeAttributesForm::takeAll(const NodeAttributes& side) {
        setAttributes(side);
    }

    // ── Sync ──────────────────────────────────────────────────────────────────────

    bool NodeAttributesForm::sameField(Field field, const NodeAttributes& a, const NodeAttributes& b) {
        switch (field) {
        case Name:       return a.name == b.name;
        case Shape:      return a.shape == b.shape;
        case Size:       return a.width == b.width && a.height == b.height;
        case Colour:     return a.colour == b.colour;
        case FontColour: return a.font_colour == b.font_colour;
        case FontSize:   return a.font_size == b.font_size;
        case Fire:       return a.fire == b.fire && (!a.hasAshes() || a.ashes == b.ashes);
        default:         return true;
        }
    }

    void NodeAttributesForm::sync() {
        syncing_ = true;

        const QString name = QString::fromStdString(current_.name);
        // A name longer than the field's usual limit (only a file can bring
        // one) is shown whole: cut, it would be saved cut.
        if (name.size() > name_->maxLength()) name_->setMaxLength(static_cast<int>(name.size()));
        if (name_->text() != name) name_->setText(name);

        for (int r = 0; r < shape_->count(); ++r) {
            if (shape_->item(r)->data(Qt::UserRole).toInt() == static_cast<int>(current_.shape)) {
                shape_->setCurrentRow(r);
                break;
            }
        }

        if (size_) size_->setText(sizeText(current_, project_ ? &project_->layout.box_sizes : nullptr));

        const bool fire = current_.isFire();
        colour_->setColour(nv::toQColor(current_.colour), false);
        font_colour_->setColour(nv::toQColor(current_.font_colour), font_auto_ && !fire);
        colour_->setEnabled(!fire);
        font_colour_->setEnabled(!fire);
        // The colours a Capa negra or a Hogar imposes are not the project's choice.
        colour_default_->setEnabled(!fire);
        font_colour_default_->setEnabled(!fire);
        const QString locked = Tr::tr("Bloqueado mientras la caja sea capa negra u hogar");
        if (fire) {
            colour_->setToolTip(locked);
            font_colour_->setToolTip(locked);
        }

        font_size_->setValue(current_.font_size);
        fire_->setChecked(current_.fire == FireState::Fire);
        ashes_->setChecked(current_.fire == FireState::FireWithAshes);

        if (left_ && right_) {
            for (int f = 0; f < FieldCount; ++f) {
                MergeRow& mr = merge_rows_[f];
                if (!mr.left_chip) continue;
                const Field field = static_cast<Field>(f);
                const bool colour_locked = fire && (field == Colour || field == FontColour);
                // The card the result's value comes from is marked (both, where they agree).
                for (auto [chip, side] : { std::pair{ mr.left_chip, &*left_ }, std::pair{ mr.right_chip, &*right_ } }) {
                    const bool chosen = sameField(field, current_, *side);
                    chip->setProperty("chosen", chosen && !colour_locked);
                    chip->setEnabled(!colour_locked);
                    if (auto* arrow = chip->findChild<QLabel*>("chipArrow")) {
                        arrow->setProperty("active", chosen && !colour_locked);
                        dialog_theme::repolish(arrow);
                    }
                    dialog_theme::repolish(chip);
                }
            }
        }

        syncing_ = false;
    }

} // namespace ui
