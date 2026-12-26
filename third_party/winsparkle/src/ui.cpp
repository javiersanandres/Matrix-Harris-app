/*
 *  Not part of WinSparkle: written for Taller Matrix Harris, in the place of
 *  WinSparkle's own src/ui.cpp (see ../README.md).
 *
 *  WinSparkle calls the UI class from its threads; here each call is passed on
 *  to the app, which has its own windows. The rest does what the buttons of
 *  WinSparkle's window did (UpdateDialog, in the original file).
 */

#include "ui.h"

#include "appcontroller.h"
#include "error.h"
#include "settings.h"
#include "signatureverifier.h"
#include "threads.h"
#include "updatedownloader.h"
#include "utils.h"
#include "winsparkle-ui.h"

#include <atomic>
#include <memory>

#include <windows.h>
#include <shellapi.h>

namespace winsparkle
{

namespace
{

// The download's thread, which can tell whether the caller runs in it: errors
// of a check and of the download come through the same function.
class Download : public UpdateDownloader
{
public:
    explicit Download(const Appcast& appcast) : UpdateDownloader(appcast) {}
    unsigned id() const { return m_id; }
};

// Who is told. Also held during each call, so that nobody is told any more
// once win_sparkle_set_ui(NULL) returns.
CriticalSection g_csUI;
win_sparkle_ui_t g_ui = {};

// What was found and what was downloaded.
CriticalSection g_csData;
Appcast g_found;
Appcast g_downloaded;       // of g_file
std::wstring g_file;        // empty: nothing ready to install
// Held from the end of the download: nobody else may write to g_file, rename it
// or delete it. Another copy of the app would, as it starts: WinSparkle clears
// away the last download then.
HANDLE g_lock = INVALID_HANDLE_VALUE;

// Only used on the main thread.
std::unique_ptr<Download> g_download;

std::atomic<unsigned> g_downloadThread{ 0 };
std::atomic<bool> g_cancelling{ false };

// Whether the download stopped before the size the server had announced.
std::atomic<bool> g_cutShort{ false };

bool InDownload()
{
    return GetCurrentThreadId() == g_downloadThread;
}

// Ends the download if there is one, waiting for its thread.
void StopDownload()
{
    if ( !g_download )
        return;

    // Being stopped looks like an error to the thread: not one to tell about.
    g_cancelling = true;
    g_download->TerminateAndJoin();
    g_download.reset();
    g_downloadThread = 0;
    g_cancelling = false;
}

void ForgetInstaller()
{
    CriticalSectionLocker lock(g_csData);
    g_file.clear();
    if ( g_lock != INVALID_HANDLE_VALUE )
        CloseHandle(g_lock);
    g_lock = INVALID_HANDLE_VALUE;
    g_downloaded = Appcast();
}

} // anonymous namespace


HINSTANCE UI::ms_hInstance = NULL;

// There is no UI thread: the app's windows live in its main one.
UI::UI() : Thread("unused") {}
void UI::Run() { SignalReady(); }


/*static*/
void UI::ShutDown()
{
    StopDownload();
}


/*static*/
void UI::NotifyNoUpdates(bool /*installAutomatically*/)
{
    ApplicationController::NotifyUpdateNotFound();

    CriticalSectionLocker lock(g_csUI);
    if ( g_ui.no_update )
        g_ui.no_update();
}


/*static*/
void UI::NotifyUpdateAvailable(const Appcast& info, bool /*installAutomatically*/)
{
    ApplicationController::NotifyUpdateFound();

    {
        CriticalSectionLocker lock(g_csData);
        g_found = info;
    }

    CriticalSectionLocker lock(g_csUI);
    if ( g_ui.update_found )
        g_ui.update_found(info.Version.c_str(), info.Description.c_str(),
                          info.HasDownload() ? "" : info.WebBrowserURL.c_str(),
                          info.CriticalUpdate ? 1 : 0);
}


/*static*/
void UI::NotifyDownloadProgress(size_t downloaded, size_t total)
{
    if ( g_cancelling )
        return;

    // The end of it is always told.
    g_cutShort = total > 0 && downloaded < total;

    CriticalSectionLocker lock(g_csUI);
    if ( g_ui.progress )
        g_ui.progress(downloaded, total);
}


/*static*/
void UI::NotifyUpdateDownloaded(const std::wstring& updateFile, const Appcast &appcast)
{
    if ( g_cancelling )
        return;

    {
        CriticalSectionLocker lock(g_csData);
        g_file = updateFile;
        g_lock = CreateFileW(updateFile.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        g_downloaded = appcast;
    }

    CriticalSectionLocker lock(g_csUI);
    if ( g_ui.downloaded )
        g_ui.downloaded();
}


/*static*/
void UI::NotifyUpdateError(ErrorCode err)
{
    const bool inDownload = InDownload();
    if ( inDownload && g_cancelling )
        return;

    ApplicationController::NotifyUpdateError();

    // A connection that breaks looks like the end of the file: the signature is
    // then wrong because a part is missing, not because someone changed it.
    const bool badSignature = err == Err_BadSignature && !g_cutShort;

    CriticalSectionLocker lock(g_csUI);
    if ( g_ui.failed )
        g_ui.failed(inDownload ? 1 : 0, badSignature ? 1 : 0);
}


/*static*/
void UI::ShowCheckingUpdates()
{
    // The app shows it itself, as it is the one that asks for the check.
}


/*static*/
void UI::AskForPermission()
{
    // The app always turns the automatic checks on: never asked.
}

} // namespace winsparkle


/*--------------------------------------------------------------------------*
                       What the window's buttons did
 *--------------------------------------------------------------------------*/

using namespace winsparkle;

extern "C"
{

WIN_SPARKLE_API void __cdecl win_sparkle_set_ui(const win_sparkle_ui_t *ui)
{
    CriticalSectionLocker lock(g_csUI);
    g_ui = ui ? *ui : win_sparkle_ui_t();
}


WIN_SPARKLE_API int __cdecl win_sparkle_download(const char *version)
{
    try
    {
        Appcast appcast;
        {
            CriticalSectionLocker lock(g_csData);
            appcast = g_found;
        }
        if ( appcast.Version != version || !appcast.HasDownload() )
            return 0;

        win_sparkle_cancel_download(); // an earlier one

        g_cutShort = false;
        g_download.reset(new Download(appcast));
        g_downloadThread = g_download->id();
        g_download->Start();
        return 1;
    }
    CATCH_ALL_EXCEPTIONS

    return 0;
}


WIN_SPARKLE_API void __cdecl win_sparkle_cancel_download()
{
    try
    {
        StopDownload();
        ForgetInstaller();
        UpdateDownloader::CleanLeftovers();
    }
    CATCH_ALL_EXCEPTIONS
}


WIN_SPARKLE_API void __cdecl win_sparkle_skip_version(const char *version)
{
    try
    {
        Settings::WriteConfigValue("SkipThisVersion", std::string(version));
    }
    CATCH_ALL_EXCEPTIONS
}


WIN_SPARKLE_API int __cdecl win_sparkle_run_installer()
{
    bool started = false;
    try
    {
        std::wstring file;
        Appcast appcast;
        {
            CriticalSectionLocker lock(g_csData);
            file = g_file;
            appcast = g_downloaded;
            if ( file.empty() || g_lock == INVALID_HANDLE_VALUE )
                return 0;
        }

        // Checked again: it was in the temporary folder for a moment between the
        // first time and its lock.
        SignatureVerifier::VerifyEdDSASignatureValid(file, appcast.enclosure.EdDsaSignature);

        switch ( ApplicationController::UserRunInstallerCallback(file.c_str()) )
        {
            case 0:
            {
                const std::wstring arguments = AnsiToWide(appcast.enclosure.InstallerArguments);

                SHELLEXECUTEINFOW sei;
                ::ZeroMemory(&sei, sizeof(sei));
                sei.cbSize = sizeof(sei);
                sei.lpFile = file.c_str();
                sei.nShow = SW_SHOWDEFAULT;
                // No message of Windows' own on error, and done when it
                // returns: the app closes right after.
                sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
                if ( !arguments.empty() )
                    sei.lpParameters = arguments.c_str();

                started = ::ShellExecuteExW(&sei) == TRUE;
                break;
            }
            case 1: // the app's callback has run it
                started = true;
                break;
            default:
                break;
        }
    }
    CATCH_ALL_EXCEPTIONS

    return started ? 1 : 0;
}

} // extern "C"
