/*
 *  Not part of WinSparkle: written for Taller Matrix Harris (see ../README.md).
 *
 *  WinSparkle's own windows (src/ui.cpp) are replaced by the app's. What
 *  WinSparkle told its windows is told to the app through these functions, and
 *  what its buttons did is done with the ones below.
 */

#ifndef _winsparkle_ui_h_
#define _winsparkle_ui_h_

#include "winsparkle.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
    What the app is told. Every function is called from a thread of
    WinSparkle's and must return at once: hand it over to the main thread and
    ask nothing back from it. Texts are UTF-8, come from the update file (so
    they are not to be trusted) and are only valid during the call.
 */
typedef struct win_sparkle_ui_tag
{
    /// A check ended: there is nothing newer (or the user skipped it).
    void (__cdecl *no_update)();

    /// A check found version. notes: HTML, may be empty. web_page: where to get
    /// it when there is nothing to download, empty otherwise.
    void (__cdecl *update_found)(const char *version, const char *notes,
                                 const char *web_page, int critical);

    /// A check failed or, with in_download, the download did. bad_signature:
    /// what was downloaded, all of it, is not signed with the publisher's key.
    /// Either way it is not installed.
    void (__cdecl *failed)(int in_download, int bad_signature);

    /// total is 0 when the server does not say.
    void (__cdecl *progress)(size_t downloaded, size_t total);

    /// The installer is downloaded and its signature is good.
    void (__cdecl *downloaded)();
} win_sparkle_ui_t;

/**
    Sets who is told (copied). NULL: nobody from now on; any call under way has
    returned when this does. Main thread.
 */
WIN_SPARKLE_API void __cdecl win_sparkle_set_ui(const win_sparkle_ui_t *ui);

/// Downloads version, the one last found. Returns 0 if it no longer is that one.
WIN_SPARKLE_API int __cdecl win_sparkle_download(const char *version);

/// Stops the download, or forgets the downloaded installer, and deletes it.
WIN_SPARKLE_API void __cdecl win_sparkle_cancel_download();

/// Automatic checks do not mention version any more.
WIN_SPARKLE_API void __cdecl win_sparkle_skip_version(const char *version);

/**
    Runs the downloaded installer. Its signature is checked again, with the file
    locked so that no other program can change it between that and its start.
    Returns 0 if it is not good any more, or if it could not be started.
 */
WIN_SPARKLE_API int __cdecl win_sparkle_run_installer();

#ifdef __cplusplus
}
#endif

#endif // _winsparkle_ui_h_
