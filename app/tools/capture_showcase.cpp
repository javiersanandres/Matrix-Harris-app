// ============================================================================
// capture_showcase
//
// Takes the pictures of the README and of the download page (gh-pages): the
// app's window with an invented excavation of two areas, its joint diagram,
// and the frames of an animation of one of them being built.
//
//   capture_showcase <output folder> [--lang=en]       (Spanish by default)
//
// Writes into the output folder:
//   window.png        the window on the joint diagram, without its title bar
//   area.png          the window on the first area
//   frames/0000.png   the window while the first area is built, FPS a second
// The windows show on screen while they are taken, at its device pixel ratio.
// ============================================================================

#include "DiagramScene.h"
#include "DiagramView.h"
#include "HypergraphEditor.h"
#include "MainWindow.h"
#include "Project.h"
#include "Translation.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace app_logic;
using namespace hypergraph_logic;
using namespace ui;

namespace {

    constexpr int FPS = 20;
    constexpr double HOLD = 0.35; // seconds each step stays on screen
    constexpr QSize WINDOW(1180, 760);
    constexpr double MARGIN = 45.0;
    constexpr int FONT = 15;      // legible with the window shrunk to a README's width

    QDir out;
    bool english = false;

    std::string t(const char* en, const char* es) { return english ? en : es; }

    void settle(int ms) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    // ── The units ─────────────────────────────────────────────────────────────

    NodeAttributes unit(const std::string& name, NodeShape shape, Color colour) {
        NodeAttributes a(name);
        a.shape = shape;
        a.colour = colour;
        a.font_size = FONT;
        return a;
    }
    NodeAttributes soil(const std::string& n) { return unit(n, NodeShape::Rectangle, { 196, 164, 132, 255 }); }
    NodeAttributes layer(const std::string& n) { return unit(n, NodeShape::Rectangle, { 255, 236, 179, 255 }); }
    NodeAttributes fill(const std::string& n) { return unit(n, NodeShape::Rectangle, { 255, 209, 150, 255 }); }
    NodeAttributes wall(const std::string& n) { return unit(n, NodeShape::Rectangle, { 205, 211, 222, 255 }); }
    NodeAttributes ground(const std::string& n) { return unit(n, NodeShape::RoundedRectangle, { 178, 205, 240, 255 }); }
    NodeAttributes sized(NodeAttributes a, double side) { a.width = a.height = side; return a; }
    NodeAttributes pit(const std::string& n) { return sized(unit(n, NodeShape::Circle, { 200, 230, 201, 255 }), 92); }
    NodeAttributes find(const std::string& n) { return sized(unit(n, NodeShape::Rhombus, { 244, 184, 212, 255 }), 124); }
    NodeAttributes hearth(const std::string& n) {
        NodeAttributes a(n);
        a.font_size = FONT;
        a.fire = FireState::FireWithAshes;
        a.applyFireColours();
        return a;
    }
    NodeAttributes burnt(const std::string& n) {
        NodeAttributes a(n);
        a.font_size = FONT;
        a.fire = FireState::Fire;
        a.applyFireColours();
        return a;
    }

    template <typename Editor>
    NodePtr box(const Editor& ed, const std::string& name) {
        for (const auto& n : ed.getAllNodes())
            if (!n->isDummy() && n->getName() == name) return n;
        throw std::runtime_error("No box " + name);
    }
    HyperedgePtr edge(const HypergraphEditor& ed, const std::string& source, const std::string& target) {
        const NodePtr s = box(ed, source), e = box(ed, target);
        for (const auto& h : ed.getAllHyperedges())
            if (!h->isSegment() && h->containsSource(s) && h->containsTarget(e)) return h;
        throw std::runtime_error("No connection " + source + " - " + target);
    }

    using Step = std::function<void(HypergraphEditor&)>;

    Step first(NodeAttributes a) {
        return [a](HypergraphEditor& ed) { ed.createNode(a, 0, -1, nullptr); };
    }
    Step below(NodeAttributes a, std::string parent) {
        return [a, parent](HypergraphEditor& ed) {
            const NodePtr p = box(ed, parent);
            ed.createNode(a, p->getLayer() + 1, -1, p);
        };
    }
    // One more box under the connection source - target, or over it.
    Step fork(NodeAttributes a, std::string source, std::string target) {
        return [a, source, target](HypergraphEditor& ed) { ed.createTarget(a, -1, edge(ed, source, target)); };
    }
    Step join(std::string extra, std::string source, std::string target) {
        return [extra, source, target](HypergraphEditor& ed) { ed.addSourceToEdge(edge(ed, source, target), box(ed, extra)); };
    }

    std::vector<Step> areaA() {
        const std::string topsoil = t("Topsoil", "Superficie"), h = t("Hearth ", "Hogar "), w = t("Wall ", "Muro "),
                          f = t("Floor ", "Suelo "), p = t("Pit ", "Fosa ");
        const std::string ash = t("Ash 1", "Ceniza 1");
        return {
            first(soil(topsoil)),
            below(fill("101"), topsoil),
            fork(wall(w + "1"), topsoil, "101"),
            fork(hearth(h + "1"), topsoil, "101"),
            fork(pit(p + "1"), topsoil, "101"),
            below(ground(f + "1"), "101"),
            join(w + "1", "101", f + "1"),
            join(h + "1", "101", f + "1"),
            join(p + "1", "101", f + "1"),
            below(layer("102"), f + "1"),
            fork(hearth(h + "2"), f + "1", "102"),
            below(find(t("Burial", "Tumba")), f + "1"),
            below(burnt(ash), "102"),
            join(h + "2", "102", ash),
            below(layer("103"), t("Burial", "Tumba")),
        };
    }
    std::vector<Step> areaB() {
        const std::string turf = t("Turf", "Césped"), h = t("Hearth ", "Hogar "), w = t("Wall ", "Muro "),
                          f = t("Floor ", "Suelo "), p = t("Pit ", "Fosa "), ash = t("Ash 2", "Ceniza 2");
        return {
            first(soil(turf)),
            below(wall(w + "2"), turf),
            fork(fill("201"), turf, w + "2"),
            fork(layer("202"), turf, w + "2"),
            below(ground(f + "2"), w + "2"),
            join("201", w + "2", f + "2"),
            join("202", w + "2", f + "2"),
            below(hearth(h + "3"), f + "2"),
            fork(layer("203"), f + "2", h + "3"),
            fork(pit(p + "2"), f + "2", h + "3"),
            below(burnt(ash), h + "3"),
            join("203", h + "3", ash),
            below(layer("204"), p + "2"),
        };
    }

    // ── The window ────────────────────────────────────────────────────────────

    // The large view on the active diagram (the others are the miniatures).
    DiagramView* mainView(MainWindow& window) {
        DiagramView* view = nullptr;
        for (auto* v : window.findChildren<DiagramView*>())
            if (v->isVisible() && (!view || v->width() * v->height() > view->width() * view->height())) view = v;
        if (!view) throw std::runtime_error("No view");
        return view;
    }

    // The diagram once its boxes have glided into place: they glide by their
    // pos, which ends at (0, 0).
    QRectF finalArea(DiagramScene& scene) {
        QRectF area;
        for (QGraphicsItem* item : scene.items())
            if (item->isVisible() && !item->parentItem()) area |= item->sceneBoundingRect().translated(-item->pos());
        return area;
    }

    // Grown to at least `least`, so a diagram of one box is not blown up.
    QRectF atLeast(QRectF area, QSizeF least) {
        const QPointF centre = area.center();
        area.setSize(area.size().expandedTo(least));
        area.moveCenter(centre);
        return area;
    }

    void save(const QPixmap& picture, const QString& name) {
        if (!picture.save(out.filePath(name))) throw std::runtime_error("Cannot write " + name.toStdString());
        std::printf("%s %dx%d\n", qPrintable(name), picture.width(), picture.height());
    }

    void build(HypergraphEditor& ed, const std::vector<Step>& steps) { for (const Step& s : steps) s(ed); }

    std::unique_ptr<Project> newProject() {
        auto project = std::make_unique<Project>(t("Excavation", "Yacimiento"));
        project->getEditor(0).setName(t("Area A", "Zona A"));
        project->addDiagram();
        project->getEditor(1).setName(t("Area B", "Zona B"));
        return project;
    }

    // The window on one of the project's diagrams (-1: the joint).
    void still(int active, const QString& name) {
        auto project = newProject();
        build(project->getEditor(0), areaA());
        build(project->getEditor(1), areaB());
        auto& joint = project->getJointEditor();
        for (int i = 0; i < 2; ++i)
            joint.addHypergraph(const_cast<GraphicalHypergraph&>(project->getEditor(i).getGraph()), false);
        // What both areas share.
        joint.addEquivalence(box(joint, t("Floor 1", "Suelo 1")), box(joint, t("Floor 2", "Suelo 2")));
        joint.addEquivalence(box(joint, t("Ash 1", "Ceniza 1")), box(joint, t("Ash 2", "Ceniza 2")), false);
        joint.minimizeCrossings();
        project->syncJointNames();
        project->setActive(active);
        MainWindow window(std::move(project));
        window.resize(WINDOW);
        window.show();
        settle(900);
        DiagramView* view = mainView(window);
        view->fitWithMargin(finalArea(*static_cast<DiagramScene*>(view->scene())), MARGIN);
        settle(400);
        save(window.grab(), name);
        window.hide();
    }

    void animation() {
        auto owned = newProject();
        Project* project = owned.get(); // the window's from now on
        build(project->getEditor(1), areaB());
        const auto steps = areaA();
        steps.front()(project->getEditor(0));
        project->setActive(0);
        MainWindow window(std::move(owned));
        window.resize(WINDOW);
        window.show();
        settle(900);
        DiagramView* view = mainView(window);
        auto* scene = static_cast<DiagramScene*>(view->scene());
        constexpr QSizeF LEAST(760, 420);
        QRectF camera = atLeast(finalArea(*scene), LEAST);
        view->fitWithMargin(camera, MARGIN);
        settle(200);
        int frame = 0;
        auto shoot = [&] {
            QApplication::processEvents();
            const QString file = out.filePath(QStringLiteral("frames/%1.png").arg(frame++, 4, 10, QLatin1Char('0')));
            if (!window.grab().save(file)) throw std::runtime_error("Cannot write " + file.toStdString());
        };
        auto hold = [&](double seconds) { for (int i = 0; i < int(std::lround(seconds * FPS)); ++i) shoot(); };
        hold(0.6);
        for (std::size_t s = 1; s < steps.size(); ++s) {
            const auto from = scene->nodeCenters();
            steps[s](project->getEditor(0));
            scene->rebuildAnimated(from);
            emit scene->graphChanged(); // the miniature and the counts
            // The scene's glide, driven by hand so every frame of it is taken.
            QVariantAnimation* glide = nullptr;
            for (auto* a : scene->findChildren<QVariantAnimation*>())
                if (a->state() == QAbstractAnimation::Running) glide = a;
            const int duration = glide ? glide->duration() : 0;
            if (glide) glide->pause();
            const QRectF start = camera, target = atLeast(finalArea(*scene), LEAST);
            const int ms = std::max(duration, 400), frames = ms * FPS / 1000;
            for (int i = 1; i <= frames; ++i) {
                const double x = double(i) / frames, ease = x < 0.5 ? 2 * x * x : 1 - 2 * (1 - x) * (1 - x);
                if (glide) {
                    const int now = std::min(duration, i * ms / frames);
                    glide->setCurrentTime(now);
                    if (now == duration) glide = nullptr; // finishes and goes
                }
                camera = QRectF(start.topLeft() + (target.topLeft() - start.topLeft()) * ease,
                                start.bottomRight() + (target.bottomRight() - start.bottomRight()) * ease);
                view->fitWithMargin(camera, MARGIN);
                shoot();
            }
            hold(HOLD);
        }
        hold(2.5);
        std::printf("%d frames\n", frame);
        window.hide();
    }

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "Usage: capture_showcase <output folder> [--lang=en]\n");
        return 1;
    }
    english = argc > 2 && QString::fromLocal8Bit(argv[2]) == QStringLiteral("--lang=en");
    out = QDir(QString::fromLocal8Bit(argv[1]));
    out.mkpath(QStringLiteral("frames"));
    i18n::apply(english ? i18n::Language::English : i18n::Language::Spanish);
    try {
        still(-1, QStringLiteral("window.png"));
        still(0, QStringLiteral("area.png"));
        animation();
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
    return 0;
}
