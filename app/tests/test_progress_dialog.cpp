#include <gtest/gtest.h>

#include "MinimizingProgressDialog.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace hypergraph_logic;
using ui::MinimizingProgressDialog;

namespace {

    void ensureApplication() {
        if (QCoreApplication::instance()) return;
        static int argc = 1;
        static char name[] = "app_logic_tests";
        static char* argv[] = { name, nullptr };
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static QApplication app(argc, argv);
    }

    // Whether a progress dialog is on screen, checked from the event loop
    // (only the dialog's own exec() runs one while run() blocks).
    struct DialogSpy {
        bool seen = false;
        QTimer timer;
        DialogSpy() {
            timer.setInterval(5);
            QObject::connect(&timer, &QTimer::timeout, [this] {
                for (QWidget* w : QApplication::topLevelWidgets())
                    if (qobject_cast<MinimizingProgressDialog*>(w) && w->isVisible()) seen = true;
            });
            timer.start();
        }
    };

    MinimizingProgressDialog::Task sleeping(int ms, int result) {
        return [ms, result](MIPCancellationToken&, const MinimizingProgressDialog::StageReporter&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            return result;
        };
    }

    MinimizingProgressDialog::Options delayed(int show_after_ms) {
        MinimizingProgressDialog::Options options;
        options.show_pausar = false;
        options.layout_update_seconds = 1.0;
        options.show_after_ms = show_after_ms;
        return options;
    }

} // namespace

// A task done before the delay never shows the dialog, and returns at once.
TEST(ProgressDialog, QuickTaskNeverShowsTheDelayedDialog) {
    ensureApplication();
    DialogSpy spy;
    QElapsedTimer clock;
    clock.start();
    EXPECT_EQ(MinimizingProgressDialog::run(nullptr, sleeping(10, 7), delayed(2000)), 7);
    EXPECT_LT(clock.elapsed(), 1500);
    QApplication::processEvents();
    EXPECT_FALSE(spy.seen);
}

// A task still running after the delay shows it, and run() still waits for it.
TEST(ProgressDialog, SlowTaskShowsTheDialogAfterTheDelay) {
    ensureApplication();
    DialogSpy spy;
    QElapsedTimer clock;
    clock.start();
    EXPECT_EQ(MinimizingProgressDialog::run(nullptr, sleeping(400, 3), delayed(50)), 3);
    EXPECT_GE(clock.elapsed(), 400);
    EXPECT_TRUE(spy.seen);
}

// Shown at once, a task that finishes before the dialog is on screen must not
// leave it open (and run() blocked) for ever.
TEST(ProgressDialog, InstantTaskClosesTheImmediateDialog) {
    ensureApplication();
    for (int i = 0; i < 20; ++i)
        EXPECT_EQ(MinimizingProgressDialog::run(nullptr, sleeping(0, i), delayed(0)), i);
}

// What the task throws reaches the caller, with and without the dialog.
TEST(ProgressDialog, RethrowsWhatTheTaskThrows) {
    ensureApplication();
    const MinimizingProgressDialog::Task failing =
        [](MIPCancellationToken&, const MinimizingProgressDialog::StageReporter&) -> int {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            throw std::runtime_error("boom");
        };
    EXPECT_THROW(MinimizingProgressDialog::run(nullptr, failing, delayed(2000)), std::runtime_error);
    EXPECT_THROW(MinimizingProgressDialog::run(nullptr, failing, delayed(10)), std::runtime_error);
}

// The stages the edit reports go through runLayoutUpdate, in either path.
TEST(ProgressDialog, LayoutUpdateRunsTheEdit) {
    ensureApplication();
    for (int delay : { 0, 2000 }) {
        int stages = 0;
        MinimizingProgressDialog::runLayoutUpdate(nullptr,
            [&](const MinimizingProgressDialog::StageReporter& report) {
                report(LayoutStage::PlacingBoxes);
                report(LayoutStage::DrawingLines);
                stages += 2;
            }, 0.2, delay);
        EXPECT_EQ(stages, 2);
    }
}

// Nothing that would edit the project runs while a task does, whatever asked
// for it: it waits for the task to end, and then runs, in order.
TEST(ProgressDialog, WhatIsPendingWaitsForTheTask) {
    ensureApplication();
    std::atomic<bool> running{ false };
    std::vector<int> ran;
    int while_running = 0;
    QObject context;
    auto* gone = new QObject;
    auto pending = [&](int n) { return [&, n] { while_running += running; ran.push_back(n); }; };

    EXPECT_FALSE(MinimizingProgressDialog::working());
    MinimizingProgressDialog::whenIdle(&context, pending(0));
    EXPECT_EQ(ran, std::vector<int>{ 0 }); // no task: at once

    QTimer::singleShot(60, [&] {
        EXPECT_TRUE(MinimizingProgressDialog::working());
        MinimizingProgressDialog::whenIdle(&context, pending(1));
        MinimizingProgressDialog::whenIdle(gone, pending(9)); // its owner goes first
        MinimizingProgressDialog::whenIdle(&context, [&] {
            pending(2)();
            // One of them starts another task: the next waits for that one too.
            MinimizingProgressDialog::run(nullptr, sleeping(60, 0), delayed(0));
        });
        MinimizingProgressDialog::whenIdle(&context, pending(3));
        delete gone;
    });
    for (const bool fails : { false, true }) {
        const MinimizingProgressDialog::Task task =
            [&](MIPCancellationToken&, const MinimizingProgressDialog::StageReporter&) -> int {
                running = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                running = false;
                if (fails) throw std::runtime_error("boom");
                return 0;
            };
        if (fails) {
            QTimer::singleShot(60, [&] { MinimizingProgressDialog::whenIdle(&context, pending(4)); });
            EXPECT_THROW(MinimizingProgressDialog::run(nullptr, task, delayed(0)), std::runtime_error);
        }
        else MinimizingProgressDialog::run(nullptr, task, delayed(0));
        EXPECT_FALSE(MinimizingProgressDialog::working());
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < 200) QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    EXPECT_EQ(ran, (std::vector<int>{ 0, 1, 2, 3, 4 }));
    EXPECT_EQ(while_running, 0);
}
