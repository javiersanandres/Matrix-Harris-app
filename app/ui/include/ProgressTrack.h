#pragma once

#include <QWidget>

namespace ui {

    // ============================================================================
    // ProgressTrack
    //
    // A slim rounded bar. With a fraction in [0, 1] it fills from the left in
    // the brand gradient; without one (indeterminate) a short segment glides
    // back and forth along it, by the seconds its owner gives it in each frame.
    // ============================================================================
    class ProgressTrack : public QWidget {
    public:
        explicit ProgressTrack(QWidget* parent);

        void setFraction(double fraction);
        void setIndeterminate(double seconds);

    protected:
        void paintEvent(QPaintEvent*) override;

    private:
        double fraction_ = 0.0; // < 0: indeterminate
        double seconds_ = 0.0;
    };

} // namespace ui
