<div align="center">

<img src="docs/images/icon.png" alt="" width="110">

# Taller Matrix Harris

**Draw Harris matrices without drawing them.**<br>
You say what lies above what. The app works out the layout, every time.

[![Latest release](https://img.shields.io/github/v/release/javiersanandres/Matrix-Harris-app?color=6366F1&label=release)](https://github.com/javiersanandres/Matrix-Harris-app/releases/latest)
[![License: GPL v3](https://img.shields.io/badge/license-GPL%20v3-8B5CF6)](LICENSE)
![Windows 10 and 11](https://img.shields.io/badge/Windows-10%20%7C%2011-6366F1)
![English and Spanish](https://img.shields.io/badge/languages-English%20%7C%20Espa%C3%B1ol-8B5CF6)

### [⬇ Download for Windows](https://github.com/javiersanandres/Matrix-Harris-app/releases/latest)&nbsp;&nbsp;·&nbsp;&nbsp;[Website (Spanish)](https://javiersanandres.github.io/Matrix-Harris-app/)

Free and open source. No account, no administrator rights.

<img src="docs/images/window.png" alt="The app showing two excavation areas joined in one Harris matrix" width="900">

</div>

## Stop redrawing your matrix

A [Harris matrix](https://en.wikipedia.org/wiki/Harris_matrix) records which layer, wall, pit or hearth of an excavation lies above which other, so that the history of the site can be read from top to bottom. Drawing one by hand is slow, and a single new stratigraphic unit can force you to start again. Joining the matrices of several areas is worse still.

Here you add a unit and everything moves into place by itself:

<div align="center">
<img src="docs/images/building.gif" alt="A Harris matrix laying itself out as units are added" width="820">
</div>

## What you can do

| | |
|---|---|
| ✨ **Automatic drawing** | Boxes and connections rearrange themselves after every change, with straight lines and right angles. One click minimizes the crossings. |
| 🧩 **Join whole areas** | Draw each area in its own diagram, then bring them together in a joint one and connect the units they share. |
| ⛏️ **Made for archaeology** | Hearths with their band of ash, burnt layers, equivalent units, uncertain connections drawn as dashed lines. |
| 🖱️ **Direct editing** | Drag boxes or entire blocks, resize them, merge units, insert one in the middle of a connection. |
| 🎨 **Your style** | Shapes, colours, fonts, sizes and spacing, for one box or for the entire project. |
| ↩️ **Nothing is lost** | Undo and redo any change to a diagram or to the project. |
| 📋 **Copy and paste** | Take blocks or complete diagrams to another project, even between two windows. |
| 📄 **Ready for your report** | Export a diagram as PNG, JPEG or PDF, or the entire project as PDF. |
| 🔄 **Always up to date** | The app tells you when there is a new version, checks its signature and installs it. |

<table>
<tr>
<td width="50%" align="center"><img src="app/ui/resources/en/tutorial/box_menu.png" alt="The menu of a box, with every operation"><br><sub>Everything is one right click away, with illustrated help for each option</sub></td>
<td width="50%" align="center"><img src="app/ui/resources/en/tutorial/properties.png" alt="The dialog with a box's shape, colours and state"><br><sub>Shape, colours, hearths and size, with a live preview</sub></td>
</tr>
</table>

## Get started

1. **[Download the installer](https://github.com/javiersanandres/Matrix-Harris-app/releases/latest)** (the file ending in `-setup.exe`) and open it. If Windows shows "Windows protected your PC", choose *More info* and then *Run anyway*: it appears because the app is still little known.
2. **Follow the short tour** that opens the first time.
3. **Right-click the background** and create your first box.

The button at the top right of the window switches between English and Spanish.

The app needs nothing else. If you have [Gurobi](https://www.gurobi.com/academia/academic-program-and-licenses/), which is free for academic use, the app finds it and uses it to solve large diagrams faster. The *Help* menu explains how to set it up.

## Under the hood

A Harris matrix is a **layered directed hypergraph**: one relationship can join several units above with several units below, so ordinary graph tools fall short. Drawing it well means solving several problems at once, most of them NP-hard:

- **Fewer crossings.** Global sifting finds a good order of the boxes in each layer, and a mixed-integer program improves it.
- **Straight, compact columns.** Coordinates come from an adaptation of the Brandes–Köpf algorithm.
- **Orthogonal routing.** Connections use only horizontal and vertical segments, leave each box through their own ports and never overlap. A heuristic orders the horizontal bars, and a mixed-integer program refines the cases it cannot prove optimal.
- **Stable while you edit.** The diagram is updated from its current state, so your picture of the site doesn't jump around.

The solver is [HiGHS](https://highs.dev), included in the app, or Gurobi if you have it. As far as I know, no other application draws layered hypergraphs with orthogonal routing automatically. If you know of one, please tell me!

### Structure

| Folder | What it holds |
|---|---|
| [`hypergraph_logic/`](hypergraph_logic) | The hypergraph, its rules and the entire layout. It doesn't depend on the interface, so it can be reused elsewhere. |
| [`app/editors/`](app/editors) | Editing operations, undo and redo, and project files (JSON). |
| [`app/ui/`](app/ui) | The Qt interface. |
| [`third_party/winsparkle/`](third_party/winsparkle) | The update engine, a modified copy of WinSparkle. |

### Build it yourself

You need Visual Studio with C++, CMake 3.25 or later, Ninja, Git and Qt 6.12 (MSVC 2022, 64-bit). From an *x64 Native Tools* prompt:

```bat
cmake -S . -B out/build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/msvc2022_64
cmake --build out/build/release --target TallerMatrixHarris app_logic_tests hypergraph_logic_tests
```

The other libraries are downloaded while configuring. To run the app or the tests, add Qt's `bin` folder to the `PATH`.

## Take part

Is something wrong, or missing for the way you work? [Open an issue](https://github.com/javiersanandres/Matrix-Harris-app/issues). Feedback from real excavations is the most useful of all. And if the app saves you time, a ⭐ helps other people find it.

The project began as a Computer Science thesis at the Universidad Autónoma de Madrid and has grown a good deal since then.

## License

Copyright © 2026 Javier San Andrés de Pedro.

Taller Matrix Harris is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License, version 3, as published by the Free Software Foundation. It is distributed without any warranty. See [LICENSE](LICENSE) for the full text.

As an additional permission under section 7 of that license, you may combine the program with the Gurobi Optimizer libraries, and distribute the result, without the license applying to Gurobi itself.

The license does not cover the screenshots of Gurobi's website in `app/ui/resources/gurobi`.

The app uses Qt under the LGPL 3, along with other open-source libraries: see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
