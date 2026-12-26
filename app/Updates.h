#pragma once

#include <QString>

namespace ui { class MainWindow; }

namespace updates {

    // ============================================================================
    // Automatic updates (WinSparkle)
    //
    // On startup (at most once a day) the app downloads the update file
    // published with the latest GitHub release (appcast.xml, see
    // installer/make_release.ps1). When it announces a newer version, a dialog
    // of the app offers it with its release notes; if accepted, the new
    // installer is downloaded, its signature checked against the public key in
    // Updates.cpp (only installers signed with the publisher's private key are
    // run), the user is asked to save unsaved changes as when closing, and the
    // app closes while the installer updates it and opens it again.
    //
    // Ayuda › Buscar actualizaciones… checks right away.
    //
    // WinSparkle (third_party/winsparkle) does the work, in its own DLL; the
    // dialogs are ui::UpdateFlow. This is what joins them, and it only lives in
    // the executable: the UI library and its tests never load WinSparkle.
    // ============================================================================

    // Starts checking (call once the main window is shown). appcast_url, when
    // given, replaces the published update file: the --appcast=URL developer
    // option, to try a release before publishing it. Installers must still be
    // signed with the publisher's key.
    void start(ui::MainWindow& window, const QString& appcast_url = {});

    // What the daily check finds is offered from here on: call once what the app
    // shows at startup has been shown.
    void allowOffers();

    // Another window took the place of the one given to start (the language
    // changed, see MainWindow::switchLanguage): the dialogs go with that one, in
    // the new language. Its checker was handed over with the project.
    void follow(ui::MainWindow& window);

    // Stops every pending check or download (call when the app quits).
    void stop();

} // namespace updates
