#include "AppDialogs.h"
#include "Translation.h"
#include "UiStyle.h"

#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QFrame>
#include <QScreen>
#include <QScrollArea>
#include <QGuiApplication>
#include <QVBoxLayout>

#include <algorithm>

namespace ui {

    namespace {

        // A title or message as the dialog shows it. An error can quote what a
        // damaged file holds (the reader's last token: thousands of characters).
        // Shown whole it wrapped into hundreds of lines, and the dialog grew past
        // the screen with its buttons out of reach; a long word without spaces
        // was cut off at the label's edge instead. The text is cut to
        // MAX_MESSAGE characters and "…", and a word longer than LONGEST_WORD
        // may break (a zero-width space every LONGEST_WORD characters).
        constexpr qsizetype MAX_MESSAGE = 800;
        constexpr qsizetype MAX_TITLE = 160; // a title is one sentence, in a larger font
        constexpr int LONGEST_WORD = 30;

        QString readableMessage(const QString& text, qsizetype max = MAX_MESSAGE) {
            QString cut = text;
            if (cut.size() > max) {
                qsizetype at = max - 1;
                if (cut.at(at - 1).isHighSurrogate()) --at; // never half a character
                cut = cut.left(at) + QChar(0x2026);
            }
            QString out;
            out.reserve(cut.size() + cut.size() / LONGEST_WORD);
            int run = 0;
            for (const QChar c : cut) {
                if (c.isSpace()) run = 0;
                else if (++run > LONGEST_WORD && !c.isLowSurrogate()) {
                    out += QChar(0x200B);
                    run = 1;
                }
                out += c;
            }
            return out;
        }

        // Round (or, for the app itself, rounded-square) emblem on the left.
        class BadgeWidget : public QWidget {
        public:
            BadgeWidget(StyledDialog::Badge badge, QWidget* parent)
                : QWidget(parent), badge_(badge)
            {
                setFixedSize(48, 48);
            }

        protected:
            void paintEvent(QPaintEvent*) override {
                using Badge = StyledDialog::Badge;
                QPainter p(this);
                p.setRenderHint(QPainter::Antialiasing);
                const QPointF c(24, 24);

                QColor halo, core;
                switch (badge_) {
                case Badge::Error:   halo = QColor(0xFD, 0xEC, 0xEC); core = style::palette::danger; break;
                case Badge::Warning: halo = QColor(0xFE, 0xF3, 0xC7); core = style::palette::amber; break;
                case Badge::Success: halo = QColor(0xDC, 0xF5, 0xEA); core = style::palette::green; break;
                default:             halo = style::palette::accent_soft; core = style::palette::accent; break;
                }

                if (badge_ == Badge::App) {
                    // The application's icon, at the size closest to the screen's scale.
                    static const QIcon app_icon(QStringLiteral(":/app/app.ico"));
                    p.drawPixmap(QRect(0, 0, 48, 48), app_icon.pixmap(QSize(48, 48), devicePixelRatioF()));
                    return;
                }

                p.setPen(Qt::NoPen);
                p.setBrush(halo);
                p.drawEllipse(c, 24, 24);

                if (badge_ == Badge::Joint) {
                    style::icon(style::Icon::Joint).paint(&p, QRect(11, 11, 26, 26));
                    return;
                }

                QLinearGradient g(c - QPointF(15, 15), c + QPointF(15, 15));
                g.setColorAt(0, core.lighter(112));
                g.setColorAt(1, core);
                p.setBrush(g);
                p.drawEllipse(c, 15, 15);

                QPen white(Qt::white, 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
                p.setPen(white);
                p.setBrush(Qt::NoBrush);
                switch (badge_) {
                case Badge::Error:
                    p.drawLine(c + QPointF(-5, -5), c + QPointF(5, 5));
                    p.drawLine(c + QPointF(5, -5), c + QPointF(-5, 5));
                    break;
                case Badge::Warning:
                    p.drawLine(c + QPointF(0, -7), c + QPointF(0, 2));
                    p.setBrush(Qt::white);
                    p.setPen(Qt::NoPen);
                    p.drawEllipse(c + QPointF(0, 6.5), 1.7, 1.7);
                    break;
                case Badge::Success: {
                    QPainterPath tick;
                    tick.moveTo(c + QPointF(-6, 0.5));
                    tick.lineTo(c + QPointF(-1.5, 5));
                    tick.lineTo(c + QPointF(6.5, -4.5));
                    p.drawPath(tick);
                    break;
                }
                case Badge::Info:
                    p.drawLine(c + QPointF(0, -1), c + QPointF(0, 7));
                    p.setBrush(Qt::white);
                    p.setPen(Qt::NoPen);
                    p.drawEllipse(c + QPointF(0, -6), 1.7, 1.7);
                    break;
                case Badge::Question: {
                    QFont f = font();
                    f.setPixelSize(19);
                    f.setBold(true);
                    p.setFont(f);
                    p.drawText(QRectF(c.x() - 15, c.y() - 15, 30, 30), Qt::AlignCenter, QStringLiteral("?"));
                    break;
                }
                default:
                    break;
                }
            }

        private:
            StyledDialog::Badge badge_;
        };

        // A dialog's title or message: wrapped, and no wider than MAX_TEXT_WIDTH.
        // The layout asks how tall it is at the width of its column, which the
        // dialog's contents or buttons may make wider than that: the answer is
        // for the width it will really have, or the dialog came out too short.
        class DialogText : public QLabel {
        public:
            DialogText(const QString& text, QWidget* parent) : QLabel(text, parent) {
                setTextFormat(Qt::PlainText); // titles and messages can quote names typed by the user
                setWordWrap(true);
                setMaximumWidth(MAX_TEXT_WIDTH);
            }
            int heightForWidth(int width) const override {
                return QLabel::heightForWidth(std::min(width, maximumWidth()));
            }

        private:
            static constexpr int MAX_TEXT_WIDTH = 440;
        };

        QString dialogStyleSheet() {
            return QStringLiteral(R"(
QFrame#dialogCard { background: white; border: 1px solid #E3E6EF; border-radius: 16px; }
QLabel#dialogTitle { color: #1F2330; font-size: 12pt; font-weight: 700; }
QLabel#dialogMessage { color: #4B5068; font-size: 10pt; }
QPushButton { outline: none; }
QPushButton#primary {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #6366F1, stop:1 #8B5CF6);
    color: white; border: none; border-radius: 9px; padding: 8px 22px; font-weight: 700; min-width: 70px;
}
QPushButton#primary:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #575AE8, stop:1 #7E4FEF);
}
QPushButton#primary:pressed { background: #4F46E5; }
QPushButton#danger {
    background: #E5484D; color: white; border: none; border-radius: 9px; padding: 8px 22px;
    font-weight: 700; min-width: 70px;
}
QPushButton#danger:hover { background: #D93D42; }
QPushButton#danger:pressed { background: #C4353A; }
QPushButton#secondary {
    background: white; color: #3A4050; border: 1px solid #D6DAE4; border-radius: 9px;
    padding: 8px 18px; font-weight: 600; min-width: 70px;
}
QPushButton#secondary:hover { background: #F1F2F7; }
)");
        }

    } // namespace

    // ============================================================================
    // StyledDialog
    // ============================================================================

    StyledDialog::StyledDialog(Badge badge, const QString& title, QWidget* parent)
        : QDialog(parent)
    {
        setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
        setWindowTitle(title);
        setModal(true);
        setStyleSheet(dialogStyleSheet());

        // Room around the card for its shadow. The layout fixes the dialog's
        // size from the start (it is never resized by hand), so the window is
        // created at its real size instead of a provisional one that Windows
        // would then have to enlarge to the minimum.
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(22, 18, 22, 26);
        outer->setSizeConstraint(QLayout::SetFixedSize);

        auto* card = new QFrame(this);
        card->setObjectName("dialogCard");
        auto* shadow = new QGraphicsDropShadowEffect(card);
        shadow->setBlurRadius(34);
        shadow->setOffset(0, 8);
        shadow->setColor(QColor(31, 35, 48, 70));
        card->setGraphicsEffect(shadow);
        outer->addWidget(card);

        auto* column = new QVBoxLayout(card);
        column->setContentsMargins(24, 22, 22, 18);
        column->setSpacing(18);

        auto* top = new QHBoxLayout;
        top_ = top;
        top->setSpacing(16);
        emblem_ = new BadgeWidget(badge, card);
        top->addWidget(emblem_, 0, Qt::AlignTop);

        text_column_ = new QVBoxLayout;
        text_column_->setSpacing(6);
        auto* t = new DialogText(readableMessage(title, MAX_TITLE), card);
        t->setObjectName("dialogTitle");
        t->setMinimumWidth(280);
        text_column_->addWidget(t);
        top->addLayout(text_column_, 1);
        column->addLayout(top);

        // In a widget of its own, hidden until a button is added, so a dialog
        // without buttons does not keep an empty row (and its spacing).
        buttons_host_ = new QWidget(card);
        buttons_ = new QHBoxLayout(buttons_host_);
        buttons_->setContentsMargins(0, 0, 0, 0);
        buttons_->setSpacing(8);
        buttons_->addStretch();
        buttons_host_->hide();
        column->addWidget(buttons_host_);
    }

    void StyledDialog::setEmblem(QWidget* emblem) {
        emblem->setParent(emblem_->parentWidget());
        top_->replaceWidget(emblem_, emblem);
        delete emblem_;
        emblem_ = emblem;
    }

    QPushButton* StyledDialog::makeButton(const QString& text, ButtonStyle style) {
        auto* b = new QPushButton(text, buttons_host_);
        b->setObjectName(style == ButtonStyle::Primary ? "primary"
            : style == ButtonStyle::Danger ? "danger" : "secondary");
        b->setCursor(Qt::PointingHandCursor);
        b->setAutoDefault(false);
        buttons_->addWidget(b);
        buttons_host_->show();
        return b;
    }

    QPushButton* StyledDialog::addActionButton(const QString& text, ButtonStyle style) {
        return makeButton(text, style);
    }

    void StyledDialog::setMessage(const QString& text) {
        if (!message_) {
            message_ = new DialogText(QString(), this);
            message_->setObjectName("dialogMessage");
            message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
            text_column_->addWidget(message_);
        }
        message_->setText(readableMessage(text));
    }

    void StyledDialog::setBody(QWidget* body) {
        body->setParent(this);
        text_column_->addSpacing(4);
        text_column_->addWidget(body);
    }

    QPushButton* StyledDialog::addButton(const QString& text, int result, ButtonStyle style,
        bool is_default, bool is_escape)
    {
        auto* b = makeButton(text, style);
        if (is_default) {
            b->setDefault(true);
            b->setFocus();
        }
        if (is_escape) escape_result_ = result;
        connect(b, &QPushButton::clicked, this, [this, result] {
            choice_ = result;
            accept();
        });
        return b;
    }

    void StyledDialog::setVisible(bool visible) {
        if (visible && !isVisible()) {
            // Settle the final size and position *before* the native window is
            // shown. Otherwise Windows first gets a provisional size smaller
            // than the dialog's fixed one (and later a centring move whose
            // rounding at fractional screen scales asks for 1px more), and Qt
            // logs "Unable to set geometry" as Windows corrects it.
            if (layout()) layout()->activate();
            resize(sizeHint());
            move(dialogs::placeOnScreen(size(), parentWidget()));
        }
        QDialog::setVisible(visible);
    }

    void StyledDialog::keyPressEvent(QKeyEvent* event) {
        if (event->key() == Qt::Key_Escape) {
            choice_ = escape_result_;
            reject();
            return;
        }
        // Enter is for the button the keyboard is on; only elsewhere for the
        // default one. (They are no "auto default" buttons, which would do it
        // but also change which one looks like the default.)
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            if (auto* button = qobject_cast<QPushButton*>(focusWidget()); button && button->isEnabled()) {
                button->click();
                return;
            }
        QDialog::keyPressEvent(event);
    }

    void StyledDialog::mousePressEvent(QMouseEvent* event) {
        if (event->button() == Qt::LeftButton) {
            dragging_ = true;
            drag_offset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        }
        QDialog::mousePressEvent(event);
    }

    void StyledDialog::mouseMoveEvent(QMouseEvent* event) {
        if (dragging_) move(event->globalPosition().toPoint() - drag_offset_);
        QDialog::mouseMoveEvent(event);
    }

    void StyledDialog::mouseReleaseEvent(QMouseEvent* event) {
        dragging_ = false;
        QDialog::mouseReleaseEvent(event);
    }

    // ============================================================================
    // Ready-made dialogs
    // ============================================================================

    namespace dialogs {

        QPoint placeOnScreen(const QSize& size, const QWidget* host) {
            const QWidget* window = host ? host->window() : nullptr;
            QScreen* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
            const QRect avail = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 800);
            const QPoint centre = window ? window->geometry().center() : avail.center();
            QPoint at(centre.x() - size.width() / 2, centre.y() - size.height() / 2);
            // The right and bottom edges in, then the left and top: those win
            // when it is larger than the screen (its title and close button).
            at.setX(std::max(std::min(at.x(), avail.right() + 1 - size.width()), avail.left()));
            at.setY(std::max(std::min(at.y(), avail.bottom() + 1 - size.height()), avail.top()));
            return at;
        }

        QString styleSheet() {
            return dialogStyleSheet();
        }

        QScrollArea* scrollingBody(QWidget* body) {
            auto* holder = new QScrollArea;
            holder->setFrameShape(QFrame::NoFrame);
            holder->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            holder->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            holder->setWidgetResizable(true);
            holder->setStyleSheet(QStringLiteral(R"(
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #D6DAE4; border-radius: 4px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: #B8BDCB; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)"));
            holder->setWidget(body);
            return holder;
        }

        void fitScrollingBody(StyledDialog& dialog, QScrollArea* holder) {
            QWidget* body = holder->widget();
            if (!body) return;
            body->adjustSize();
            const QSize whole = body->sizeHint();
            holder->setFixedSize(whole);
            if (dialog.layout()) dialog.layout()->activate();
            const QWidget* window = dialog.parentWidget() ? dialog.parentWidget()->window() : nullptr;
            QScreen* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
            if (!screen) return;
            const int room = screen->availableGeometry().height() - (dialog.sizeHint().height() - holder->height());
            if (whole.height() <= room) return;
            const int bar = 14; // the slim bar, and a little room
            holder->setFixedSize(whole.width() + bar, std::max(160, room));
            holder->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        }

        namespace {
            void showSimple(QWidget* parent, StyledDialog::Badge badge, const QString& title, const QString& text) {
                StyledDialog dlg(badge, title, parent);
                dlg.setMessage(text);
                dlg.addButton(Tr::tr("Entendido"), 0, StyledDialog::ButtonStyle::Primary, true, true);
                dlg.exec();
            }
        }

        void showError(QWidget* parent, const QString& title, const QString& text) {
            showSimple(parent, StyledDialog::Badge::Error, title, text);
        }

        void showWarning(QWidget* parent, const QString& title, const QString& text) {
            showSimple(parent, StyledDialog::Badge::Warning, title, text);
        }

        void showInfo(QWidget* parent, const QString& title, const QString& text) {
            showSimple(parent, StyledDialog::Badge::Info, title, text);
        }

        bool confirm(QWidget* parent, const QString& title, const QString& text,
            const QString& accept_text, bool destructive)
        {
            StyledDialog dlg(destructive ? StyledDialog::Badge::Warning : StyledDialog::Badge::Question,
                title, parent);
            dlg.setMessage(text);
            dlg.addButton(Tr::tr("Cancelar"), 0, StyledDialog::ButtonStyle::Secondary, false, true);
            dlg.addButton(accept_text, 1, destructive ? StyledDialog::ButtonStyle::Danger
                                                      : StyledDialog::ButtonStyle::Primary, true);
            dlg.exec();
            return dlg.choice() == 1;
        }

        SaveChoice askToSave(QWidget* parent, const QString& text) {
            StyledDialog dlg(StyledDialog::Badge::Question, Tr::tr("¿Guardar los cambios?"), parent);
            dlg.setMessage(text);
            dlg.addButton(Tr::tr("No guardar"), 1, StyledDialog::ButtonStyle::Secondary);
            dlg.addButton(Tr::tr("Cancelar"), 2, StyledDialog::ButtonStyle::Secondary, false, true);
            dlg.addButton(Tr::tr("Guardar"), 0, StyledDialog::ButtonStyle::Primary, true);
            dlg.exec();
            switch (dlg.choice()) {
            case 0:  return SaveChoice::Save;
            case 1:  return SaveChoice::Discard;
            default: return SaveChoice::Cancel;
            }
        }

        ReplaceChoice askToReplaceChangedFile(QWidget* parent, const QString& file_name) {
            StyledDialog dlg(StyledDialog::Badge::Warning, Tr::tr("El archivo ha cambiado"), parent);
            dlg.setMessage(Tr::tr("«%1» se ha modificado desde que lo abriste o lo guardaste aquí por última vez: "
                                  "quizá en otra ventana o en otro equipo. Si lo sustituyes, esos cambios se perderán.")
                .arg(style::shownName(file_name)));
            dlg.addButton(Tr::tr("Sustituirlo"), 1, StyledDialog::ButtonStyle::Danger);
            dlg.addButton(Tr::tr("Cancelar"), 2, StyledDialog::ButtonStyle::Secondary, false, true);
            dlg.addButton(Tr::tr("Guardar como…"), 0, StyledDialog::ButtonStyle::Primary, true);
            dlg.exec();
            switch (dlg.choice()) {
            case 0:  return ReplaceChoice::SaveAs;
            case 1:  return ReplaceChoice::Replace;
            default: return ReplaceChoice::Cancel;
            }
        }

    } // namespace dialogs

} // namespace ui
