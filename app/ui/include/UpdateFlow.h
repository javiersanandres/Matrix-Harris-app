#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTextBrowser>

#include <functional>

class QLabel;
class QTimer;

namespace ui {

    class MainWindow;
    class ProgressTrack;
    class StyledDialog;

    // ============================================================================
    // UpdateFlow
    //
    // The windows of an update, from looking for it to installing it, in the
    // app's own style. It only shows and asks: finding, downloading, checking
    // and running the installer is the engine's (WinSparkle, see app/Updates.h),
    // reached through Engine so the tests can put another one in its place.
    //
    //   Idle ─ checkNow ─▶ Checking ─▶ Offered ─▶ Downloading ─▶ Ready ─▶ (closes)
    //     └──── found on its own ────────▲
    //
    // What the user asked for shows at once. What comes on its own (a version
    // the daily check found, a hidden download that ends) waits until nothing is
    // open or being done in the window: it never interrupts.
    //
    // Everything here is on the GUI thread; the engine's answers are queued to it.
    // ============================================================================
    class UpdateFlow : public QObject {
        Q_OBJECT

    public:
        struct Engine {
            std::function<void()> check;
            // The version offered; false if it is not the one the engine has now.
            std::function<bool(const QString& version)> download;
            // Stops the download, or forgets what was downloaded.
            std::function<void()> cancel;
            // No automatic check offers it again.
            std::function<void(const QString& version)> skip;
            // Checks the installer once more and runs it; false if it did not start.
            std::function<bool()> install;
            // The installer is running: closes the app.
            std::function<void()> quit;
        };

        struct Offer {
            QString version;
            QString notes;    // HTML, as published: not to be trusted
            QString web_page; // where to get it, when there is nothing to download
            bool critical = false;
        };

        explicit UpdateFlow(Engine engine, QObject* parent = nullptr);
        ~UpdateFlow() override;

        // The window the dialogs belong to, and whose changes are saved before
        // installing.
        void setWindow(MainWindow* window);

        // What comes on its own is held back until this is called: at startup,
        // the Gurobi notice and the introductory tour go first.
        void allowOffers() { offers_allowed_ = true; }

        // Ayuda › Buscar actualizaciones…: checks, or shows again what is under way.
        void checkNow();

        // The engine's answers.
        void upToDate();
        void found(const Offer& offer);
        void failed(bool in_download, bool bad_signature);
        void progress(qulonglong done, qulonglong total);
        void downloaded();

        // The dialog on screen, if any.
        StyledDialog* dialog() const { return dialog_; }

    private:
        enum class Stage { Idle, Checking, Offered, Downloading, Ready };
        using Show = void (UpdateFlow::*)();

        // Shows it now, or, unless the user is waiting for it (asked), once free.
        void present(Show show, bool asked);
        bool windowIsFree() const;
        void presentPending();

        // Takes the place of the dialog on screen; the answer comes afterwards,
        // once the dialog has gone.
        void open(StyledDialog* dialog, std::function<void(int choice)> answer);
        void closeDialog();

        void showChecking();
        void showUpToDate();
        void showOffer();
        void showDownload();
        void showReady();
        void showCheckError();
        void showDownloadError();
        void showSignatureError();
        void showInstallError();

        void startDownload();
        void install();
        void refreshDownload();

        Engine engine_;
        QPointer<MainWindow> window_;
        Stage stage_ = Stage::Idle;
        Offer offer_;

        QPointer<StyledDialog> dialog_;
        Show pending_ = nullptr;    // waiting for the window to be free
        QTimer* pending_timer_;
        bool asked_ = false;        // the dialog being shown answers something the user did
        bool offers_allowed_ = false;
        int cancelled_checks_ = 0;  // whose answers are still to come

        qulonglong done_ = 0;
        qulonglong total_ = 0;      // 0: not known
        QElapsedTimer download_clock_;
        QTimer* frame_timer_;
        QPointer<ProgressTrack> track_;
        QPointer<QLabel> caption_;
    };

    // ============================================================================
    // ReleaseNotes
    //
    // The notes published with a version. They come from the network before any
    // signature is checked. They are written again with only paragraphs, lists,
    // headings, emphasis and links: some tables inside others were enough for Qt
    // to hang or crash. Nothing they point to is loaded (a picture in
    // "\\server\x" would sign in to that server), and only https links open,
    // in the browser.
    // ============================================================================
    class ReleaseNotes : public QTextBrowser {
        Q_OBJECT

    public:
        explicit ReleaseNotes(const QString& html, QWidget* parent = nullptr);

        static bool mayOpen(const QUrl& link);

        // html with only what is allowed in it, well nested.
        static QString simplified(const QString& html);

    protected:
        QVariant loadResource(int type, const QUrl& name) override;
    };

} // namespace ui
