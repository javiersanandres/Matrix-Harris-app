#include "ProgressTrack.h"
#include "UiStyle.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace ui {

    ProgressTrack::ProgressTrack(QWidget* parent) : QWidget(parent) {
        setFixedHeight(6);
        setMinimumWidth(300);
    }

    void ProgressTrack::setFraction(double fraction) {
        fraction_ = std::clamp(fraction, 0.0, 1.0);
        update();
    }

    void ProgressTrack::setIndeterminate(double seconds) {
        fraction_ = -1.0;
        seconds_ = seconds;
        update();
    }

    void ProgressTrack::paintEvent(QPaintEvent*) {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = rect();
        const double radius = r.height() / 2.0;

        QPainterPath track;
        track.addRoundedRect(r, radius, radius);
        p.fillPath(track, QColor(0xEE, 0xF0, 0xF6));
        p.setClipPath(track);

        QRectF fill;
        if (fraction_ >= 0.0) {
            fill = QRectF(r.left(), r.top(), r.width() * fraction_, r.height());
        }
        else {
            // A segment of 35% of the width sweeping to and fro, easing at
            // both ends (one sweep every 1.1 s).
            const double w = r.width() * 0.35;
            constexpr double kPi = 3.14159265358979323846;
            const double s = 0.5 - 0.5 * std::cos(seconds_ * kPi / 1.1);
            fill = QRectF(r.left() + s * (r.width() - w), r.top(), w, r.height());
        }
        if (fill.width() <= 0.0) return;

        QLinearGradient g(r.topLeft(), r.topRight());
        g.setColorAt(0, style::palette::accent);
        g.setColorAt(1, style::palette::violet);
        QPainterPath bar;
        bar.addRoundedRect(fill, radius, radius);
        p.fillPath(bar, g);
    }

} // namespace ui
