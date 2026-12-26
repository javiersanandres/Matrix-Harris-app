# WinSparkle, without its windows

The app updates itself with [WinSparkle](https://winsparkle.org) **0.9.4**
(tag `v0.9.4`, commit `a8986ca`). This folder holds its code, built with the
app into `WinSparkle.dll`. Everything that decides whether an update is
installed is WinSparkle's: finding it, comparing versions, downloading it and
checking its signature. Only its windows are the app's
(`app/ui/src/UpdateFlow.cpp`).

## What is here

| Files | Whose |
|---|---|
| `src/` (except `ui.cpp`), `include/winsparkle.h`, `include/winsparkle-version.h`, `tools/`, `COPYING` | WinSparkle's, with the changes below |
| `ed25519/`, `argparse/` | libraries WinSparkle comes with, unchanged |
| expat (reads the update file) | downloaded by `CMakeLists.txt`, unchanged |
| `src/ui.cpp`, `include/winsparkle-ui.h` | ours: what WinSparkle tells its windows goes to the app, and what their buttons did |
| `version.rc`, `CMakeLists.txt`, `tests/`, the scripts | ours |

## What was changed in WinSparkle's files

- **DSA signatures are gone** (`signatureverifier`, `settings`, `dll_api`,
  `winsparkle.h`), and OpenSSL with them. Only EdDSA is left, the one the app
  uses.
- **`updatedownloader.cpp`**
  - With no public key, an update is refused. WinSparkle would install it
    without checking it.
  - Only the last part of the file name the server gives is used. In WinSparkle
    0.9.4, a name such as `..\..\x.exe` is written outside the temporary
    folder, before the signature is checked.
  - It does not include wxWidgets.
- **`download.cpp`**
  - A header that ends in `filename="` no longer writes before the start of a
    buffer.
  - Cancelling a download no longer writes to freed memory. Windows can call
    back after the request is closed; WinSparkle 0.9.4 then uses a variable
    that is gone. Such calls are now recognised and ignored.
- **`download.h`**: an update file larger than 4 MB is an error, so that one
  without end cannot use up the memory.

The last changes are marked `Matrix Harris:` in the code. If WinSparkle fixes
one of these faults itself, keep its version.

## When a new version comes out

`check_new_version.ps1` looks for it every Monday and shows a Windows
notification. It is set up once per computer, and again if the repository moves:

    powershell -ExecutionPolicy Bypass -File third_party\winsparkle\check_new_version.ps1 -Register

`-Print` checks now; `-Ignore "winsparkle 0.9.5"` stops mentioning one version;
`-Unregister` stops checking. `installer/make_release.ps1` checks too.

To bring it:

1. Read its release notes: a security fix is worth a release of the app.
2. `powershell -ExecutionPolicy Bypass -File third_party\winsparkle\update_winsparkle.ps1 -Version 0.9.5`
   puts what is new into the files here and keeps our changes. It says what is
   left to do by hand.
3. Look at it with `git diff`, and change the version at the top of this file.
4. Build and run `winsparkle_tests` (a local server offers good, altered,
   unsigned and cut-off updates) and `app_logic_tests` (the windows).

**expat**: change the version in the address in `CMakeLists.txt` and
`URL_HASH` to the SHA-256 published with the release.
**ed25519, argparse**: copy their files over the ones here.
