#include "FocusRing.h"

#include <QAbstractButton>
#include <QApplication>
#include <QEvent>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPointer>

#include <algorithm>

namespace ui::style {

    namespace {

        // Lies over its button (a sibling of it, so it scrolls along and is cut
        // where the button is), and lets the mouse through.
        class Ring : public QWidget {
        public:
            explicit Ring(QWidget* button) : QWidget(button->parentWidget()) {
                setObjectName("focusRing");
                setAttribute(Qt::WA_TransparentForMouseEvents);
                setFocusPolicy(Qt::NoFocus);
                follow(button);
                show();
            }
            void follow(const QWidget* button) {
                setGeometry(button->geometry());
                raise();
            }

        protected:
            void paintEvent(QPaintEvent*) override {
                // Dark with a white edge inside: it shows on a white button and
                // on a coloured one.
                QPainter p(this);
                p.setRenderHint(QPainter::Antialiasing);
                p.setBrush(Qt::NoBrush);
                const QRectF r = rect();
                const qreal radius = std::min({ 9.0, r.width() / 2, r.height() / 2 });
                p.setPen(QPen(Qt::white, 1.5));
                p.drawRoundedRect(r.adjusted(2.75, 2.75, -2.75, -2.75), radius - 2.5, radius - 2.5);
                p.setPen(QPen(QColor(0x31, 0x2E, 0x81), 2.0));
                p.drawRoundedRect(r.adjusted(1, 1, -1, -1), radius, radius);
            }
        };

        class FocusWatcher : public QObject {
        public:
            using QObject::QObject;

        protected:
            bool eventFilter(QObject* watched, QEvent* event) override {
                switch (event->type()) {
                case QEvent::KeyPress: {
                    const int key = static_cast<QKeyEvent*>(event)->key();
                    tabbed_ = key == Qt::Key_Tab || key == Qt::Key_Backtab;
                    break;
                }
                case QEvent::FocusIn: {
                    auto* button = qobject_cast<QAbstractButton*>(watched);
                    const auto reason = static_cast<QFocusEvent*>(event)->reason();
                    // The key itself, too: Qt gives a dialog its first focus with
                    // this same reason.
                    if (tabbed_ && button && button->parentWidget()
                        && (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason)) {
                        delete ring_;
                        button_ = button;
                        ring_ = new Ring(button);
                    }
                    break;
                }
                case QEvent::FocusOut: {
                    // Another window in front, or a menu: the focus will be back.
                    const auto reason = static_cast<QFocusEvent*>(event)->reason();
                    if (watched == button_ && reason != Qt::ActiveWindowFocusReason && reason != Qt::PopupFocusReason)
                        clear();
                    break;
                }
                case QEvent::MouseButtonPress:
                    tabbed_ = false;
                    [[fallthrough]];
                case QEvent::Hide:
                    if (watched == button_) clear();
                    break;
                case QEvent::Move:
                case QEvent::Resize:
                    if (watched == button_ && ring_) ring_->follow(button_);
                    break;
                default:
                    break;
                }
                return false;
            }

        private:
            void clear() {
                delete ring_;
                button_ = nullptr;
            }
            bool tabbed_ = false; // the last key pressed was Tab, and no click since
            QPointer<QAbstractButton> button_;
            QPointer<Ring> ring_;
        };

    } // namespace

    void ringKeyboardFocus() {
        static QPointer<FocusWatcher> watcher;
        if (watcher || !qApp) return;
        watcher = new FocusWatcher(qApp);
        qApp->installEventFilter(watcher);
    }

} // namespace ui::style
