#pragma once

#include "AppDialogs.h"
#include "LayoutTypes.h"
#include "MIPCancellationToken.h"

#include <functional>
#include <memory>

class QLabel;
class QPushButton;
class QTimer;

namespace ui {

    class BusySpinner;
    class ProgressTrack;

    // ============================================================================
    // MinimizingProgressDialog
    //
    // Modal dialog shown while a crossing-minimization runs, in the application's
    // own dialog style (StyledDialog: rounded card, soft shadow, draggable):
    //
    //   ┌─────────────────────────────────────────────────────┐
    //   │  (spinner)  Minimizando cruces                      │
    //   │             What is going on, in plain words        │
    //   │             ▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▬▭▭▭▭▭▭▭▭▭▭▭▭▭▭             │
    //   │             Quedan 3 s               ⚡ Modo rápido  │
    //   │                                           [Pausar]  │
    //   └─────────────────────────────────────────────────────┘
    //
    // Two modes (see Options below):
    //   - fast: the bar fills over the solver's time budget with a countdown,
    //     then runs back and forth while the result is applied; no way to
    //     cancel -- there's nothing meaningful to cancel in a ~5s window.
    //   - slow: open-ended, so the bar runs back and forth and the caption shows
    //     the elapsed time; a "Pausar" button is wired to token.cancel().
    //
    // The same dialog also covers an edit whose redraw is predicted to be slow
    // (runLayoutUpdate): "Actualizando el dibujo", with the layout steps only.
    //
    // Once the crossings are minimised, the task reports the steps of the
    // layout that follows (LayoutStage, through the reporter it is given) and
    // the caption says which one is running, whatever the mode.
    //
    // Either way it runs the caller-supplied `task` on a worker thread, so the
    // dialog's own event loop stays responsive while everything else in the
    // application is blocked by its modality -- this is what gives the user
    // feedback that something is happening, and what stops a frozen window from
    // silently queuing up repeat clicks that would otherwise all fire at once
    // when the call finally returns.
    //
    // Usage (see MainWindow::onMinimizeCrossings()):
    //
    //   int crossings = MinimizingProgressDialog::run(this,
    //       [&](hypergraph_logic::MIPCancellationToken& token, const StageReporter& stage) {
    //           return editor.minimizeCrossingsInterruptible(token, stage);
    //       },
    //       { /*show_pausar=*/true, /*countdown_seconds=*/0 });
    //
    // run() blocks the calling (GUI) thread until the worker finishes -- one way
    // or another -- then either returns the achieved crossing count or rethrows
    // whatever exception the worker's task threw, so callers can catch it
    // exactly like a synchronous call.
    // ============================================================================
    class MinimizingProgressDialog : public StyledDialog {
        Q_OBJECT

    public:
        // Called by the task, from its thread, as each step of the layout starts.
        using StageReporter = std::function<void(hypergraph_logic::LayoutStage)>;
        using Task = std::function<int(hypergraph_logic::MIPCancellationToken&, const StageReporter&)>;

        struct Options {
            // Slow mode: true -- shows "Pausar", wired to token.cancel(). Fast
            // mode: false -- the exact solve is already capped internally at
            // kMIPTimeBudgetSeconds, so there's nothing useful to cancel in
            // that short a window. (Task always takes a token regardless, for
            // interface uniformity; a fast-mode task simply ignores it.)
            bool show_pausar = true;

            // > 0: the bar fills over this many seconds with a countdown, then
            // shows that the result is being applied (fast mode:
            // kMIPTimeBudgetSeconds). 0: open-ended, with the elapsed time
            // (slow mode). Purely cosmetic -- the dialog always actually closes
            // on the worker finishing, never when the countdown reaches 0, since
            // the real run can take a little longer than the nominal budget
            // (heuristic fallback + layout recompute on top of the solve
            // itself).
            int countdown_seconds = 0;

            // > 0: the dialog is not about minimising crossings but about an
            // edit whose redraw is expected to take about this many seconds
            // (see runLayoutUpdate). Its own title and message, no mode chip,
            // no countdown; the caption says which step of the layout runs.
            double layout_update_seconds = 0.0;

            // > 0: the task first runs with no dialog, the calling thread waiting
            // for it as a direct call would; only if it is still running after
            // this many milliseconds does the dialog appear (for the edits whose
            // redraw was predicted to be quick but is not).
            int show_after_ms = 0;
        };

        // Runs `task` on a worker thread while showing a modal dialog centered
        // over anchor's top-level window (anchor is also used as this dialog's
        // Qt parent, so it stays on top of and closes with that window). Blocks
        // until the worker finishes; rethrows whatever exception `task` threw,
        // on the calling thread.
        static int run(QWidget* anchor, Task task, Options options = {});

        // Whether a task is running: its thread may be editing the project, so
        // nothing on this one may, nor read what it changes.
        static bool working();

        // For whatever edits the project later than it was asked for (the end of
        // a fade, a box let go, a dropped file): runs action now, or, while a
        // task runs, once it has ended, in the order they came. Forgotten if
        // context goes before. The dialog handles events, so any of those could
        // otherwise come during a task and edit the project from two threads.
        static void whenIdle(QObject* context, std::function<void()> action);
        // Runs now what whenIdle kept, unless a task runs.
        static void runPending();

        // The same dialog for an edit with the full solve budget (moving a box,
        // an equivalence, a block) when its redraw is predicted to take a while
        // (see hypergraph_logic::predictedFullLayoutSeconds): runs edit on a
        // worker thread, giving it the reporter to pass to the editor's
        // reportingLayoutStages, and rethrows whatever edit threw. With
        // show_after_ms > 0 the dialog only appears if the edit is still running
        // by then (see Options::show_after_ms).
        static void runLayoutUpdate(QWidget* anchor,
            const std::function<void(const StageReporter&)>& edit, double expected_seconds,
            int show_after_ms = 0);

    private slots:
        void onPausarClicked();
        void onFrame();

    protected:
        // Escape (and any other route to reject()) is ignored while the worker
        // is still running: the whole point of this dialog is
        // that the only ways out are Pausar (still waits for an actual stop,
        // when shown at all) or the worker finishing on its own.
        void reject() override;

    private:
        // The task on its worker thread, with what it reports; outlives the
        // dialog, which only exists if it is shown (see MinimizingProgressDialog.cpp).
        struct Job;

        MinimizingProgressDialog(QWidget* parent, const Options& options, std::shared_ptr<Job> job);

        Options options_;
        bool stopping_ = false; // "Pausar" pressed; waiting for the solver to stop
        bool closing_ = false;  // the worker finished: accept() called
        std::shared_ptr<Job> job_;

        ProgressTrack* track_;
        QLabel* caption_;
        QPushButton* pausar_btn_ = nullptr; // null when options_.show_pausar is false
        QTimer* frame_timer_;
    };

} // namespace ui
