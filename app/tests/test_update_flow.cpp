#include <gtest/gtest.h>

#include "AppDialogs.h"
#include "DiagramScene.h"
#include "DiagramView.h"
#include "MainWindow.h"
#include "MinimizingProgressDialog.h"
#include "NodeItem.h"
#include "Translation.h"
#include "UpdateFlow.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QGraphicsSceneContextMenuEvent>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <chrono>
#include <functional>
#include <memory>
#include <thread>

// The windows of an update, with an engine that only writes down what it is
// asked. The real one has its own tests (third_party/winsparkle/tests).

using app_logic::Project;
using ui::StyledDialog;
using ui::UpdateFlow;

namespace {

    void ensureApplication() {
        if (QCoreApplication::instance()) return;
        static int argc = 1;
        static char name[] = "app_logic_tests";
        static char* argv[] = { name, nullptr };
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static QApplication app(argc, argv);
    }

    bool waitFor(const std::function<bool()>& done, int ms = 3000) {
        QElapsedTimer clock;
        clock.start();
        while (!done() && clock.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return done();
    }
    void settle(int ms) {
        waitFor([] { return false; }, ms);
    }

    class UpdateWindows : public ::testing::Test {
    protected:
        void SetUp() override {
            ensureApplication();
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
            ui::i18n::apply(ui::i18n::Language::Spanish);
            openWindow();

            makeFlow();
        }
        void makeFlow() {
            UpdateFlow::Engine engine;
            engine.check = [this] { ++checks; };
            engine.download = [this](const QString& version) { ++downloads; asked_version = version; return can_download; };
            engine.cancel = [this] { ++cancels; };
            engine.skip = [this](const QString& version) { skipped = version; };
            engine.install = [this] { ++installs; return can_install; };
            engine.quit = [this] { ++quits; };
            flow = std::make_unique<UpdateFlow>(engine);
            flow->setWindow(window.get());
            flow->allowOffers();
        }
        void TearDown() override {
            flow.reset();
            window.reset();
            QSettings::setDefaultFormat(QSettings::NativeFormat);
        }

        void openWindow() {
            Project project("P");
            window = std::make_unique<ui::MainWindow>(std::move(project));
            window->resize(1000, 700);
            window->show();
            QCoreApplication::processEvents();
        }

        void withUnsavedChanges() {
            flow.reset();
            window.reset(); // one project at a time
            Project project("P");
            project.getEditor(0).setName("Mio");
            window = std::make_unique<ui::MainWindow>(std::move(project));
            window->show();
            makeFlow();
        }

        QString title() const { return flow->dialog() ? flow->dialog()->windowTitle() : QString(); }
        QPushButton* button(const QString& text) const {
            if (!flow->dialog()) return nullptr;
            for (auto* b : flow->dialog()->findChildren<QPushButton*>())
                if (b->text() == text) return b;
            return nullptr;
        }
        // Presses it and lets its answer be dealt with.
        void press(const QString& text) {
            auto* b = button(text);
            ASSERT_NE(b, nullptr) << text.toStdString() << " in " << title().toStdString();
            b->click();
            for (int i = 0; i < 3; ++i) QCoreApplication::processEvents();
        }
        bool shows(const QString& text) const {
            if (!flow->dialog()) return false;
            for (const auto* label : flow->dialog()->findChildren<QLabel*>())
                if (label->text().contains(text)) return true;
            return false;
        }
        static UpdateFlow::Offer offer(const QString& version = "9.0.0") { return { version, "<ul><li>Algo</li></ul>", "", false }; }

        // Up to the installer being ready, everything asked by the user.
        void reachReady() {
            flow->checkNow();
            flow->found(offer());
            press("Actualizar");
            flow->downloaded();
            ASSERT_EQ(title(), "La versión 9.0.0 está lista para instalarse");
        }

        QTemporaryDir dir;
        std::unique_ptr<ui::MainWindow> window;
        std::unique_ptr<UpdateFlow> flow;
        int checks = 0, downloads = 0, cancels = 0, installs = 0, quits = 0;
        bool can_download = true, can_install = true;
        QString asked_version, skipped;
    };

    TEST_F(UpdateWindows, FromTheCheckToTheInstaller) {
        flow->checkNow();
        EXPECT_EQ(checks, 1);
        EXPECT_EQ(title(), "Buscando actualizaciones");
        flow->found(offer());
        EXPECT_EQ(title(), "Hay una versión nueva");
        EXPECT_TRUE(shows("9.0.0"));
        press("Actualizar");
        EXPECT_EQ(asked_version, "9.0.0");
        EXPECT_EQ(title(), "Descargando la versión 9.0.0");
        flow->progress(12'300'000, 45'600'000);
        EXPECT_TRUE(waitFor([&] { return shows("12,3 MB de 45,6 MB"); }));
        flow->downloaded();
        EXPECT_EQ(title(), "La versión 9.0.0 está lista para instalarse");
        EXPECT_EQ(installs, 0); // only when the user says so
        press("Instalar ahora");
        EXPECT_EQ(installs, 1);
        EXPECT_EQ(quits, 1);
        EXPECT_EQ(flow->dialog(), nullptr);
    }

    TEST_F(UpdateWindows, NothingNewerAndNoConnection) {
        flow->checkNow();
        flow->upToDate();
        EXPECT_EQ(title(), "Tienes la última versión");
        press("Cerrar");
        EXPECT_EQ(flow->dialog(), nullptr);
        flow->checkNow();
        flow->failed(false, false);
        EXPECT_EQ(title(), "No se han podido buscar actualizaciones");
        press("Entendido");
        EXPECT_EQ(checks, 2);
    }

    TEST_F(UpdateWindows, TheDailyCheckOnlySpeaksOfSomethingNew) {
        flow->upToDate();
        flow->failed(false, false);
        settle(600);
        EXPECT_EQ(flow->dialog(), nullptr);
        flow->found(offer());
        EXPECT_EQ(flow->dialog(), nullptr); // not at once
        EXPECT_TRUE(waitFor([&] { return title() == "Hay una versión nueva"; }));
        // An Enter meant for something else accepts nothing.
        EXPECT_TRUE(button("Más tarde")->isDefault());
        press("Omitir esta versión");
        EXPECT_EQ(skipped, "9.0.0");
        EXPECT_EQ(downloads, 0);
    }

    TEST_F(UpdateWindows, ACancelledCheckSaysNothingLater) {
        flow->checkNow();
        press("Cancelar");
        flow->found(offer());
        settle(600);
        EXPECT_EQ(flow->dialog(), nullptr);
        // Cancelled and asked again: the first answer is not the second's.
        flow->checkNow();
        press("Cancelar");
        flow->checkNow();
        flow->failed(false, false);
        EXPECT_EQ(title(), "Buscando actualizaciones");
        flow->upToDate();
        EXPECT_EQ(title(), "Tienes la última versión");
    }

    TEST_F(UpdateWindows, AnOfferWaitsForWhatTheUserIsDoing) {
        auto other = std::make_unique<StyledDialog>(StyledDialog::Badge::Info, "Otra", window.get());
        other->show();
        flow->found(offer());
        settle(900);
        EXPECT_EQ(flow->dialog(), nullptr);
        other.reset();

        window->activateWindow();
        QLineEdit writing(window.get());
        writing.show();
        writing.setFocus();
        ASSERT_TRUE(waitFor([&] { return QApplication::focusWidget() == &writing; }));
        settle(900);
        EXPECT_EQ(flow->dialog(), nullptr);
        writing.clearFocus();
        EXPECT_TRUE(waitFor([&] { return title() == "Hay una versión nueva"; }));
    }

    // "Mover bloque" (the block follows the mouse with no button held down) and
    // the choices that wait for a second box.
    TEST_F(UpdateWindows, AnOfferWaitsForTheClickThatEndsAnAction) {
        for (const char* entry : { "Mover bloque", "Fusionar" }) {
            flow.reset();
            window.reset();
            Project project("P");
            const auto box = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
            project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 0, -1, nullptr);
            window = std::make_unique<ui::MainWindow>(std::move(project));
            window->resize(1000, 700);
            window->show();
            makeFlow();
            QCoreApplication::processEvents();
            ui::DiagramView* view = nullptr;
            for (auto* v : window->findChildren<ui::DiagramView*>())
                if (!view || v->width() > view->width()) view = v;
            auto* scene = qobject_cast<ui::DiagramScene*>(view->scene());
            ASSERT_NE(scene, nullptr);
            QPointF centre;
            for (QGraphicsItem* i : scene->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == box.get()) centre = n->sceneBoundingRect().center();
            QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
            right_click.setScenePos(centre);
            QCoreApplication::sendEvent(scene, &right_click);
            QAction* chosen = nullptr;
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
                    for (QAction* a : menu->actions())
                        if (a->text() == QString::fromUtf8(entry)) chosen = a;
            ASSERT_NE(chosen, nullptr) << entry;
            chosen->trigger();
            while (QWidget* menu = QApplication::activePopupWidget()) menu->close();
            QCoreApplication::processEvents();
            ASSERT_TRUE(window->midOperation()) << entry;
            flow->found(offer());
            settle(900);
            EXPECT_EQ(flow->dialog(), nullptr) << entry;
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QCoreApplication::sendEvent(scene, &escape);
            EXPECT_FALSE(window->midOperation()) << entry;
            EXPECT_TRUE(waitFor([&] { return title() == "Hay una versión nueva"; })) << entry;
        }
    }

    TEST_F(UpdateWindows, AnOfferWaitsForATask) {
        flow->found(offer());
        bool during = false;
        ui::MinimizingProgressDialog::Options options;
        options.show_after_ms = 1;
        options.layout_update_seconds = 1.0;
        options.show_pausar = false;
        QTimer spy;
        QObject::connect(&spy, &QTimer::timeout, [&] { during |= flow->dialog() != nullptr; });
        spy.start(5);
        ui::MinimizingProgressDialog::run(window.get(), [](auto&, const auto&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            return 0;
        }, options);
        spy.stop();
        EXPECT_FALSE(during);
        EXPECT_TRUE(waitFor([&] { return title() == "Hay una versión nueva"; }));
    }

    TEST_F(UpdateWindows, NothingComesBeforeTheStartupWindows) {
        UpdateFlow early({});
        early.setWindow(window.get());
        early.found(offer());
        settle(900);
        EXPECT_EQ(early.dialog(), nullptr);
        early.allowOffers();
        EXPECT_TRUE(waitFor([&] { return early.dialog() != nullptr; }));
    }

    TEST_F(UpdateWindows, TheDownloadGoesOnHidden) {
        flow->checkNow();
        flow->found(offer());
        press("Actualizar");
        press("Seguir trabajando");
        EXPECT_EQ(flow->dialog(), nullptr);
        EXPECT_EQ(cancels, 0);
        flow->progress(10'000'000, 20'000'000);
        flow->checkNow(); // the menu shows it again
        EXPECT_EQ(checks, 1);
        EXPECT_TRUE(shows("10,0 MB de 20,0 MB"));
        press("Seguir trabajando");
        flow->downloaded();
        EXPECT_EQ(flow->dialog(), nullptr);
        EXPECT_TRUE(waitFor([&] { return title() == "La versión 9.0.0 está lista para instalarse"; }));
        EXPECT_TRUE(button("Más tarde")->isDefault());
        press("Más tarde");
        EXPECT_EQ(installs, 0);
        flow->checkNow();
        press("Instalar ahora");
        EXPECT_EQ(installs, 1);
        EXPECT_EQ(downloads, 1);
    }

    TEST_F(UpdateWindows, ACancelledDownloadIsOver) {
        flow->checkNow();
        flow->found(offer());
        press("Actualizar");
        press("Cancelar");
        EXPECT_EQ(cancels, 1);
        // What the engine had already sent.
        flow->progress(1, 2);
        flow->downloaded();
        flow->failed(true, false);
        settle(600);
        EXPECT_EQ(flow->dialog(), nullptr);
        flow->checkNow();
        EXPECT_EQ(checks, 2);
    }

    // It ends just as "Cancelar" is pressed, before that is dealt with.
    TEST_F(UpdateWindows, CancellingWinsOverADownloadThatJustEnded) {
        flow->checkNow();
        flow->found(offer());
        press("Actualizar");
        button("Cancelar")->click();
        flow->downloaded();
        settle(900);
        EXPECT_EQ(cancels, 1);
        EXPECT_EQ(flow->dialog(), nullptr);
    }

    TEST_F(UpdateWindows, AFailedDownloadCanBeTriedAgain) {
        flow->checkNow();
        flow->found(offer());
        press("Actualizar");
        flow->failed(true, false);
        EXPECT_EQ(title(), "No se ha podido descargar la versión nueva");
        press("Reintentar");
        EXPECT_EQ(downloads, 2);
        flow->failed(true, true);
        EXPECT_EQ(title(), "El instalador descargado no es de fiar");
        EXPECT_EQ(button("Reintentar"), nullptr);
        EXPECT_EQ(installs, 0);
    }

    TEST_F(UpdateWindows, AVersionThatIsNoLongerTheOneOfferedIsLookedForAgain) {
        flow->checkNow();
        flow->found(offer());
        can_download = false;
        press("Actualizar");
        EXPECT_EQ(checks, 2);
        EXPECT_EQ(title(), "Buscando actualizaciones");
    }

    TEST_F(UpdateWindows, OnlySavedOrDiscardedChangesLetItInstall) {
        withUnsavedChanges();
        QString answer = "Cancelar";
        int asked = 0;
        QTimer spy;
        QObject::connect(&spy, &QTimer::timeout, [&] {
            auto* dlg = qobject_cast<StyledDialog*>(QApplication::activeModalWidget());
            if (!dlg || dlg->windowTitle() != "¿Guardar los cambios?") return;
            ++asked;
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == answer) { b->click(); return; }
        });
        spy.start(5);
        reachReady();
        press("Instalar ahora");
        EXPECT_TRUE(waitFor([&] { return asked == 1; }));
        EXPECT_EQ(installs, 0);
        EXPECT_EQ(quits, 0);
        answer = "No guardar";
        flow->checkNow();
        press("Instalar ahora");
        EXPECT_TRUE(waitFor([&] { return quits == 1; }));
        EXPECT_EQ(asked, 2);
        EXPECT_EQ(installs, 1);
    }

    // The user agreed to close and lose the changes, but the installer did not
    // start: the app goes on, and closing it asks again.
    TEST_F(UpdateWindows, AnInstallerThatDoesNotStartLeavesTheAppAsItWas) {
        withUnsavedChanges();
        can_install = false;
        int asked = 0;
        QString answer = "No guardar";
        QTimer spy;
        QObject::connect(&spy, &QTimer::timeout, [&] {
            auto* dlg = qobject_cast<StyledDialog*>(QApplication::activeModalWidget());
            if (!dlg || dlg->windowTitle() != "¿Guardar los cambios?") return;
            ++asked;
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == answer) { b->click(); return; }
        });
        spy.start(5);
        reachReady();
        press("Instalar ahora");
        ASSERT_TRUE(waitFor([&] { return title() == "No se ha podido iniciar la instalación"; }));
        EXPECT_EQ(quits, 0);
        press("Entendido");
        ASSERT_EQ(asked, 1);
        answer = "Cancelar";
        window->close();
        EXPECT_EQ(asked, 2);
        EXPECT_TRUE(window->isVisible());
    }

    TEST_F(UpdateWindows, WhatIsPublishedIsNotTrusted) {
        // A colour nothing else has, in a file of this computer.
        const QString picture = dir.filePath("secret.png");
        QImage red(200, 200, QImage::Format_RGB32);
        red.fill(QColor(255, 0, 0));
        ASSERT_TRUE(red.save(picture));
        UpdateFlow::Offer bad = offer(QString(5000, 'v'));
        bad.notes = QString("<p>Hola</p><img src=\"%1\"><img src=\"%2\"><p>Fin</p>")
            .arg(picture, QUrl::fromLocalFile(picture).toString()) + QString(3'000'000, 'x');
        flow->checkNow();
        flow->found(bad);
        ASSERT_NE(flow->dialog(), nullptr);
        EXPECT_LT(flow->dialog()->height(), 700);
        EXPECT_LT(flow->dialog()->width(), 800);
        auto* notes = flow->dialog()->findChild<ui::ReleaseNotes*>();
        ASSERT_NE(notes, nullptr);
        EXPECT_LE(notes->toPlainText().size(), 20'000);
        const QImage seen = flow->dialog()->grab().toImage();
        int red_points = 0;
        for (int y = 0; y < seen.height(); ++y)
            for (int x = 0; x < seen.width(); ++x)
                if (seen.pixelColor(x, y) == QColor(255, 0, 0)) ++red_points;
        EXPECT_EQ(red_points, 0);

        EXPECT_TRUE(ui::ReleaseNotes::mayOpen(QUrl("https://example.org/x")));
        for (const char* link : { "http://example.org", "file:///C:/Windows/System32/calc.exe", "calc.exe",
                 "//server/x", "ms-settings:", "javascript:alert(1)", "https:///x", "" })
            EXPECT_FALSE(ui::ReleaseNotes::mayOpen(QUrl(link))) << link;
    }

    TEST_F(UpdateWindows, NotesKeepWhatTheySayAndNothingElse) {
        const auto simplified = ui::ReleaseNotes::simplified;
        // As make_release.ps1 writes them.
        EXPECT_EQ(simplified("<div style=\"font-family:'Segoe UI';font-size:10pt;\"><ul><li>Uno &amp; dos</li><li>Tres</li></ul></div>"),
            "<div><ul><li>Uno &amp; dos</li><li>Tres</li></ul></div>");
        EXPECT_EQ(simplified("1 < 2 y <b>listo"), "1 &lt; 2 y <b>listo</b>");
        EXPECT_EQ(simplified("<ul><li>a<li>b</ul>c"), "<ul><li>a</li><li>b</li></ul>c");
        EXPECT_EQ(simplified("a<!-- <b> -->b<STYLE>* { color: red }</STYLE>c<script>x</script>"), "abc");
        EXPECT_EQ(simplified("<table><tr><td>a</td><td>b</td></tr></table>").simplified(), "a b");
        EXPECT_EQ(simplified("<a href='https://x.org/?a=1&amp;b=2' onclick=x>y</a>"), "<a href=\"https://x.org/?a=1&amp;b=2\">y</a>");
        EXPECT_EQ(simplified("<a href=\"file:///c:/x.exe\">y</a>"), "y");
        EXPECT_EQ(simplified("</b></p><b title='>'>x</b>"), "<b>x</b>");
        for (const char* end : { "<", "</", "<!", "<!--", "<a href='", "<style>", "<b" }) (void)simplified(end);

        // Each of these hung or crashed the app, or nearly.
        for (const char* tag : { "<table><tr><td>", "<ul><li>", "<b>", "<div>", "<blockquote>" }) {
            QElapsedTimer clock;
            clock.start();
            ui::ReleaseNotes notes(QString(tag).repeated(5000));
            notes.grab();
            EXPECT_LT(clock.elapsed(), 1500) << tag;
        }
    }

    TEST_F(UpdateWindows, ACriticalOneCannotBeSkippedAndAWebOneIsNotDownloaded) {
        auto critical = offer();
        critical.critical = true;
        flow->checkNow();
        flow->found(critical);
        EXPECT_EQ(button("Omitir esta versión"), nullptr);
        press("Más tarde");
        auto web = offer();
        web.web_page = "file:///C:/Windows/System32/calc.exe"; // not one that opens
        flow->checkNow();
        flow->found(web);
        press("Abrir la página");
        EXPECT_EQ(downloads, 0);
        EXPECT_EQ(flow->dialog(), nullptr);
    }

    // The language changes while a hidden download goes on.
    TEST_F(UpdateWindows, AnotherWindowTakesTheDialogs) {
        flow->checkNow();
        flow->found(offer());
        press("Actualizar");
        press("Seguir trabajando");
        window.reset();
        flow->downloaded();
        settle(600);
        EXPECT_EQ(flow->dialog(), nullptr); // no window to show it in
        ui::i18n::apply(ui::i18n::Language::English);
        openWindow();
        flow->setWindow(window.get());
        EXPECT_TRUE(waitFor([&] { return title() == "Version 9.0.0 is ready to install"; }));
        EXPECT_EQ(flow->dialog()->parentWidget(), window.get());
        ui::i18n::apply(ui::i18n::Language::Spanish);
    }

} // namespace
