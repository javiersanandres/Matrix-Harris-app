#include "Updates.h"
#include "MainWindow.h"
#include "MinimizingProgressDialog.h"
#include "UpdateFlow.h"

#include <QApplication>
#include <QMetaObject>

#include <string>

#include <winsparkle-ui.h>

namespace updates {

    namespace {

        // Always the update file of the latest release: GitHub redirects this
        // address to the asset of whichever release is the newest.
        constexpr const char* APPCAST_URL =
            "https://github.com/javiersanandres/Matrix-Harris-app/releases/latest/download/appcast.xml";

        // Public half of the publisher's signing key (winsparkle-tool generate-key).
        // Not secret; the private half never leaves the publisher's machine.
        constexpr const char* PUBLIC_KEY = "r4Ps1qG6S0ESQi3o9qr9jJAP4XlwOpCrSOXeDR8WCG4=";

        // Set before WinSparkle starts and deleted once it tells nobody any more.
        ui::UpdateFlow* g_flow = nullptr;

        // ── What WinSparkle tells ─────────────────────────────────────────────
        // From its threads: handed over to the main one.
        template <typename F>
        void tell(F f) {
            QMetaObject::invokeMethod(g_flow, std::move(f), Qt::QueuedConnection);
        }

        void __cdecl noUpdate() {
            tell([] { g_flow->upToDate(); });
        }

        void __cdecl updateFound(const char* version, const char* notes, const char* web_page, int critical) {
            tell([offer = ui::UpdateFlow::Offer{ QString::fromUtf8(version), QString::fromUtf8(notes),
                      QString::fromUtf8(web_page), critical != 0 }] { g_flow->found(offer); });
        }

        void __cdecl failed(int in_download, int bad_signature) {
            tell([=] { g_flow->failed(in_download != 0, bad_signature != 0); });
        }

        void __cdecl progress(size_t downloaded, size_t total) {
            tell([=] { g_flow->progress(downloaded, total); });
        }

        void __cdecl downloaded() {
            tell([] { g_flow->downloaded(); });
        }

        ui::UpdateFlow::Engine winSparkle() {
            ui::UpdateFlow::Engine engine;
            engine.check = [] { win_sparkle_check_update_with_ui(); };
            engine.download = [](const QString& version) {
                return win_sparkle_download(version.toUtf8().constData()) != 0;
            };
            engine.cancel = [] { win_sparkle_cancel_download(); };
            engine.skip = [](const QString& version) { win_sparkle_skip_version(version.toUtf8().constData()); };
            engine.install = [] { return win_sparkle_run_installer() != 0; };
            engine.quit = [] {
                ui::MinimizingProgressDialog::whenIdle(qApp, [] { QApplication::quit(); });
            };
            return engine;
        }

    } // namespace

    void start(ui::MainWindow& window, const QString& appcast_url) {
        // Without the key nothing could be checked: no updates at all.
        if (win_sparkle_set_eddsa_public_key(PUBLIC_KEY) != 1) return;

        g_flow = new ui::UpdateFlow(winSparkle());
        g_flow->setWindow(&window);
        const win_sparkle_ui_t told{ noUpdate, updateFound, failed, progress, downloaded };
        win_sparkle_set_ui(&told);

        const std::string appcast = appcast_url.isEmpty() ? std::string(APPCAST_URL) : appcast_url.toStdString();
        win_sparkle_set_appcast_url(appcast.c_str());
        // Also where it keeps its settings (next to the app's own).
        win_sparkle_set_app_details(
            QCoreApplication::organizationName().toStdWString().c_str(),
            QCoreApplication::applicationName().toStdWString().c_str(),
            QCoreApplication::applicationVersion().toStdWString().c_str());
        // Checking needs no permission prompt: it is on from the start.
        win_sparkle_set_automatic_check_for_updates(1);
        win_sparkle_init();
        window.setUpdateChecker([] { if (g_flow) g_flow->checkNow(); });
    }

    void allowOffers() {
        if (g_flow) g_flow->allowOffers();
    }

    void follow(ui::MainWindow& window) {
        if (g_flow) g_flow->setWindow(&window);
    }

    void stop() {
        if (!g_flow) return;
        win_sparkle_set_ui(nullptr); // nobody is told from here on
        win_sparkle_cleanup();
        delete g_flow;
        g_flow = nullptr;
    }

} // namespace updates
