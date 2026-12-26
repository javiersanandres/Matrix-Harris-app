#include "MinimizingProgressDialog.h"
#include "Translation.h"
#include "BusySpinner.h"
#include "UiStyle.h"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QElapsedTimer>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

using namespace hypergraph_logic;

namespace ui {

    // ============================================================================
    // ProgressTrack
    //
    // A slim rounded bar. With a fraction in [0, 1] it fills from the left in
    // the brand gradient; without one (indeterminate) a short segment glides
    // back and forth along it.
    // ============================================================================
    class ProgressTrack : public QWidget {
    public:
        explicit ProgressTrack(QWidget* parent) : QWidget(parent) {
            setFixedHeight(6);
            setMinimumWidth(300);
        }

        void setFraction(double fraction) { fraction_ = std::clamp(fraction, 0.0, 1.0); update(); }
        void setIndeterminate(double seconds) { fraction_ = -1.0; seconds_ = seconds; update(); }

    protected:
        void paintEvent(QPaintEvent*) override {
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

    private:
        double fraction_ = 0.0; // < 0: indeterminate
        double seconds_ = 0.0;
    };

    namespace {

        // "⚡ Modo rápido" / "🐢 Modo lento" pill, in the colours the floating
        // minimise panel uses for each mode.
        QWidget* modeChip(bool fast, QWidget* parent) {
            const QColor colour = fast ? style::palette::amber : style::palette::green;
            auto* chip = new QFrame(parent);
            chip->setObjectName("modeChip");
            chip->setStyleSheet(QStringLiteral(
                "QFrame#modeChip { background: rgba(%1, %2, %3, 28); border-radius: 10px; }"
                "QFrame#modeChip QLabel { color: %4; font-size: 9pt; font-weight: 600; background: transparent; }")
                .arg(colour.red()).arg(colour.green()).arg(colour.blue())
                .arg(colour.darker(125).name()));
            auto* row = new QHBoxLayout(chip);
            row->setContentsMargins(7, 2, 9, 2);
            row->setSpacing(4);
            auto* icon = new QLabel(chip);
            icon->setPixmap(style::icon(fast ? style::Icon::Fast : style::Icon::Slow)
                .pixmap(QSize(14, 14), chip->devicePixelRatioF()));
            row->addWidget(icon);
            row->addWidget(new QLabel(fast ? Tr::tr("Modo rápido") : Tr::tr("Modo lento"), chip));
            return chip;
        }

        QString clock(int seconds) {
            return QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
        }

    } // namespace

    // ============================================================================
    // Job
    //
    // The task on its worker thread. It belongs to run(), not to the dialog:
    // with Options::show_after_ms the task may finish before any dialog is made.
    // ============================================================================
    struct MinimizingProgressDialog::Job {
        MIPCancellationToken token;
        // The layout step running (a LayoutStage), -1 while the crossings are
        // still being minimised. Written by the worker, read by onFrame.
        std::atomic<int> stage{ -1 };
        std::atomic<bool> done{ false };
        int crossings = 0;
        std::exception_ptr error;
        QElapsedTimer clock; // since the worker started
        std::thread thread;

        std::mutex mutex;
        std::condition_variable finished;

        void start(Task task) {
            clock.start();
            thread = std::thread([this, task = std::move(task)]() {
                try {
                    const StageReporter report = [this](hypergraph_logic::LayoutStage s) {
                        stage.store(static_cast<int>(s));
                    };
                    crossings = task(token, report);
                }
                catch (...) {
                    error = std::current_exception();
                }
                {
                    std::lock_guard lock(mutex);
                    done.store(true);
                }
                finished.notify_all();
            });
        }

        // Waits up to ms for the task; true if it is done.
        bool waitFor(int ms) {
            std::unique_lock lock(mutex);
            return finished.wait_for(lock, std::chrono::milliseconds(ms), [this] { return done.load(); });
        }

        ~Job() { if (thread.joinable()) thread.join(); }
    };

    // ============================================================================
    // MinimizingProgressDialog
    // ============================================================================

    MinimizingProgressDialog::MinimizingProgressDialog(QWidget* parent, const Options& options,
        std::shared_ptr<Job> job)
        : StyledDialog(Badge::Info, options.layout_update_seconds > 0.0
            ? Tr::tr("Actualizando el dibujo") : Tr::tr("Minimizando cruces"), parent)
        , options_(options)
        , job_(std::move(job))
    {
        setWindowModality(Qt::ApplicationModal);
        setEmblem(new BusySpinner);

        const bool layout_update = options_.layout_update_seconds > 0.0;
        const bool fast = options_.countdown_seconds > 0;
        const int expected = std::max(1, static_cast<int>(std::lround(options_.layout_update_seconds)));
        setMessage(layout_update
            ? (expected == 1
                ? Tr::tr("Colocando de nuevo las cajas y las conexiones tras el cambio. "
                         "En un esquema de este tamaño tarda alrededor de 1 segundo.")
                : Tr::tr("Colocando de nuevo las cajas y las conexiones tras el cambio. "
                         "En un esquema de este tamaño tarda alrededor de %1 segundos.").arg(expected))
            : fast
            ? Tr::tr("Reordenando las cajas para que las conexiones se crucen lo menos "
                             "posible. Tardará %1 segundos como máximo.").arg(options_.countdown_seconds)
            : Tr::tr("Buscando el orden de las cajas con el menor número de cruces, sin "
                             "límite de tiempo. Puedes pausar cuando quieras: se usará el mejor "
                             "dibujo encontrado hasta entonces."));

        auto* body = new QWidget;
        auto* column = new QVBoxLayout(body);
        column->setContentsMargins(0, 4, 0, 0);
        column->setSpacing(8);
        track_ = new ProgressTrack(body);
        column->addWidget(track_);
        auto* captions = new QHBoxLayout;
        captions->setSpacing(8);
        caption_ = new QLabel(body);
        caption_->setStyleSheet(QStringLiteral("color: #8A90A2; font-size: 9pt;"));
        // Its text changes while the dialog is on screen: it must not resize it.
        caption_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        captions->addWidget(caption_, 1);
        if (!layout_update) captions->addWidget(modeChip(fast, body));
        column->addLayout(captions);
        setBody(body);

        if (options_.show_pausar) {
            pausar_btn_ = addActionButton(Tr::tr("Pausar"), ButtonStyle::Secondary);
            pausar_btn_->setIcon(style::icon(style::Icon::Pause));
            pausar_btn_->setToolTip(Tr::tr("Detiene la búsqueda y usa el mejor dibujo encontrado hasta ahora"));
            connect(pausar_btn_, &QPushButton::clicked,
                this, &MinimizingProgressDialog::onPausarClicked);
        }

        frame_timer_ = new QTimer(this);
        frame_timer_->setInterval(16);
        connect(frame_timer_, &QTimer::timeout, this, &MinimizingProgressDialog::onFrame);
        frame_timer_->start();

        onFrame(); // initial caption and bar
    }

    void MinimizingProgressDialog::onFrame() {
        if (job_->done.load()) {
            // The worker finished: close (once; accept() ends run()'s exec()).
            // Not before exec() has shown the dialog (the constructor's call):
            // accept() then would be undone by exec() showing it again.
            if (!closing_ && isVisible()) {
                closing_ = true;
                frame_timer_->stop();
                accept();
            }
            return;
        }
        const double t = job_->clock.elapsed() / 1000.0;
        const int budget = options_.countdown_seconds;
        const int stage = job_->stage.load();

        if (stage >= 0) {
            // The crossings are minimised: the drawing is being made.
            track_->setIndeterminate(t);
            switch (static_cast<hypergraph_logic::LayoutStage>(stage)) {
            case hypergraph_logic::LayoutStage::PlacingBoxes:
                caption_->setText(Tr::tr("Colocando las cajas…"));
                break;
            case hypergraph_logic::LayoutStage::OrderingBars:
                caption_->setText(Tr::tr("Ordenando las conexiones…"));
                break;
            case hypergraph_logic::LayoutStage::DrawingLines:
                caption_->setText(Tr::tr("Dibujando las conexiones…"));
                break;
            }
        }
        else if (options_.layout_update_seconds > 0.0) {
            // The edit itself, before its layout starts (moving a box to
            // another layer first reorders that layer).
            track_->setIndeterminate(t);
            caption_->setText(Tr::tr("Aplicando el cambio…"));
        }
        else if (stopping_) {
            track_->setIndeterminate(t);
            caption_->setText(Tr::tr("Deteniendo la búsqueda…"));
        }
        else if (budget > 0 && t < budget) {
            track_->setFraction(t / budget);
            const int left = static_cast<int>(std::ceil(budget - t));
            caption_->setText(left == 1 ? Tr::tr("Queda 1 segundo")
                                        : Tr::tr("Quedan %1 segundos").arg(left));
        }
        else if (budget > 0) {
            // The budget is only the solver's: applying the result takes a moment more.
            track_->setIndeterminate(t);
            caption_->setText(Tr::tr("Aplicando el resultado…"));
        }
        else {
            track_->setIndeterminate(t);
            caption_->setText(Tr::tr("Tiempo transcurrido: %1").arg(clock(static_cast<int>(t))));
        }
    }

    void MinimizingProgressDialog::onPausarClicked() {
        job_->token.cancel();
        stopping_ = true;
        pausar_btn_->setEnabled(false);
        pausar_btn_->setText(Tr::tr("Deteniendo…"));
        onFrame();
    }

    void MinimizingProgressDialog::reject() {
        if (!job_->done.load()) return; // still running: refuse to close
        StyledDialog::reject();
    }

    // ── What waits for a task ─────────────────────────────────────────────────
    // All of it on the GUI thread: run() and whenIdle() are only called there.
    namespace {
        struct Waiting { QPointer<QObject> context; std::function<void()> action; };
        std::deque<Waiting> waiting;
        int tasks_running = 0;

        // Counts a task from before its thread starts until after it has ended,
        // however run() is left.
        struct TaskRunning {
            TaskRunning() { ++tasks_running; }
            ~TaskRunning() {
                // Queued: the caller first takes in what the task did.
                if (--tasks_running == 0 && !waiting.empty())
                    QMetaObject::invokeMethod(qApp, [] { MinimizingProgressDialog::runPending(); }, Qt::QueuedConnection);
            }
        };
    }

    bool MinimizingProgressDialog::working() { return tasks_running > 0; }

    void MinimizingProgressDialog::whenIdle(QObject* context, std::function<void()> action) {
        // Behind what already waits, unless that has to wait again.
        runPending();
        if (working() || !waiting.empty()) waiting.push_back({ context, std::move(action) });
        else action();
    }

    void MinimizingProgressDialog::runPending() {
        // One may start a task of its own: the rest then waits for that one.
        while (!working() && !waiting.empty()) {
            const Waiting next = std::move(waiting.front());
            waiting.pop_front();
            if (next.context) next.action();
        }
    }

    int MinimizingProgressDialog::run(QWidget* anchor, Task task, Options options) {
        const TaskRunning running; // before job: it goes after the thread has ended
        auto job = std::make_shared<Job>();
        job->start(std::move(task));

        // A quick task never shows the dialog: this thread just waits for it,
        // as it would for a direct call (no events are handled meanwhile).
        if (options.show_after_ms <= 0 || !job->waitFor(options.show_after_ms)) {
            QWidget* window = anchor ? anchor->window() : nullptr;
            MinimizingProgressDialog dlg(window, options, job);
            // StyledDialog sizes the dialog and centres it over the window as it is shown.
            dlg.exec(); // returns once onFrame() sees the worker finished
        }
        job->thread.join();

        if (job->error) std::rethrow_exception(job->error);
        return job->crossings;
    }

    void MinimizingProgressDialog::runLayoutUpdate(QWidget* anchor,
        const std::function<void(const StageReporter&)>& edit, double expected_seconds,
        int show_after_ms) {
        Options options;
        options.show_after_ms = show_after_ms;
        options.show_pausar = false;
        options.layout_update_seconds = std::max(expected_seconds, 0.5);
        run(anchor, [&edit](MIPCancellationToken&, const StageReporter& stage) {
            edit(stage);
            return 0;
        }, options);
    }

} // namespace ui
