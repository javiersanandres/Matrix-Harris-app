# Third-party notices

Taller Matrix Harris is © 2026 Javier San Andrés de Pedro and licensed under the
GNU General Public License, version 3 ([LICENSE](LICENSE)). It uses the software
below, each under its own license. The installer puts all the license texts in
the `licenses` folder, next to the app.

## Qt 6.12.1

Copyright (C) The Qt Company Ltd. and other contributors. Used under the GNU
Lesser General Public License, version 3 ([text](licenses/LGPL-3.0.txt)), which
builds on the GPL 3 ([text](LICENSE)). The app uses Qt unmodified, as separate
DLLs that you may replace with your own compatible build of Qt.

Qt's source code, for this exact version:
<https://download.qt.io/archive/qt/6.12/6.12.1/submodules/> (qtbase, qtsvg and
qttranslations).

Qt itself includes code by others: see [their notices](licenses/Qt-third-party.txt).

## Others

| Software | What for | License | Source code |
|---|---|---|---|
| HiGHS 1.16.1 | Optimizing the drawing | MIT. Includes cuPDLP-C (MIT), pdqsort (zlib) and rcm (MIT) | <https://github.com/ERGO-Code/HiGHS> |
| JSON for Modern C++ 3.12.0 | Project files | MIT. Includes a few lines from the Abseil authors (Apache 2.0) | <https://github.com/nlohmann/json> |
| WinSparkle 0.9.4, modified | Updates | MIT | [third_party/winsparkle](third_party/winsparkle), <https://github.com/vslavik/winsparkle> |
| ed25519 | Checking that an update is genuine | zlib | [third_party/winsparkle/ed25519](third_party/winsparkle/ed25519) |
| Expat 2.11.0 | Reading the update file | MIT | <https://github.com/libexpat/libexpat> |

The installer also carries the Microsoft Visual C++ runtime, under Microsoft's
own terms.

Only used to build or test, and not in the installer: GoogleTest (BSD) and
argparse (MIT).

Gurobi is not included. The app can use it if you have installed it with your
own license.
