// ============================================================================
// record_construction
//
// Builds the Harris matrix of UE XI (from "UE XI INTEGRADO.drawio") step by
// step with the editor's own operations, the ones the box and connection
// menus run, and records what the diagram looks like after each of them: the
// app lays it out again and its boxes glide into place, as in the app.
//
//   record_construction <output folder> [--size=WxH] [--fps=N] [--hold=SECONDS]
//
// Writes into the output folder:
//   frames/000000.png ...   every frame of the video, WxH (to be encoded)
//   steps/NN.png            the diagram as each step leaves it, full size, 2x
//   steps.txt               what each step did, with the layers and boxes
// ============================================================================

#include "DiagramScene.h"
#include "HypergraphEditor.h"
#include "NodeItem.h"
#include "Translation.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QTextStream>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>

using namespace app_logic;
using namespace hypergraph_logic;
using namespace ui;

namespace {

    int W = 2160, H = 3840;
    int FPS = 30;
    double HOLD = 1.2;                    // seconds each step stays on screen
    int CAPTION = 264;                    // pixels at the top for the caption (scaled with W)
    double U = 2.0;                       // W / 1080: the caption's sizes grow with the canvas
    constexpr double MARGIN = 40.0;       // around the diagram, in scene units
    double MAX_SCALE = 3.2;               // a small diagram is not blown up past this (scaled with W)

    QDir out;
    int frame_no = 0;
    QRectF view;                          // the part of the scene on show
    std::unique_ptr<HypergraphEditor> ed;
    std::unique_ptr<DiagramScene> scene;
    QFile log_file;
    QTextStream log_out;
    int step_no = 0;
    int step_total = 0;
    QString caption;

    void settle(int ms = 30) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 5);
    }

    // ── Boxes, styled as in the drawio ──────────────────────────────────────────

    NodeAttributes rounded(const std::string& name, Color fill, Color text = { 0, 0, 0, 255 }) {
        NodeAttributes a(name);
        a.shape = NodeShape::RoundedRectangle;
        a.colour = fill;
        a.font_colour = text;
        return a;
    }
    // H: hogares, white with the black band.
    NodeAttributes hogar(const std::string& name) {
        NodeAttributes a(name);
        a.fire = FireState::FireWithAshes;
        a.applyFireColours();
        return a;
    }
    NodeAttributes la(const std::string& n) { return rounded(n, { 255, 230, 204, 255 }); }   // peach
    NodeAttributes lm(const std::string& n) { return rounded(n, { 204, 102, 0, 255 }); }     // dark orange
    NodeAttributes lg(const std::string& n) { return rounded(n, { 169, 196, 235, 255 }); }   // light blue
    NodeAttributes circle(const std::string& n) {
        NodeAttributes a(n);
        a.shape = NodeShape::Circle;
        a.colour = { 255, 255, 255, 255 };
        return a;
    }

    NodePtr box(const std::string& name) {
        for (const auto& n : ed->getAllNodes())
            if (!n->isDummy() && n->getName() == name) return n;
        throw std::runtime_error("No box named " + name);
    }

    // The connection (not a segment) that has `source` among its sources and
    // `target` among its targets.
    HyperedgePtr edge(const std::string& source, const std::string& target) {
        const NodePtr s = box(source), t = box(target);
        for (const auto& e : ed->getAllHyperedges())
            if (!e->isSegment() && e->containsSource(s) && e->containsTarget(t)) return e;
        throw std::runtime_error("No connection " + source + " -> " + target);
    }

    // ── Where the diagram is, and what part of it is shown ──────────────────────

    // Everything the scene will show once the boxes have glided into place:
    // they glide by their pos, which ends at (0, 0).
    QRectF finalArea() {
        QRectF area;
        for (QGraphicsItem* item : scene->items()) {
            if (!item->isVisible() || item->parentItem()) continue;
            QRectF r = item->sceneBoundingRect();
            if (dynamic_cast<NodeItem*>(item)) r.translate(-item->pos());
            area |= r;
        }
        return area.adjusted(-MARGIN, -MARGIN, MARGIN, MARGIN);
    }

    // The area, grown to the canvas's proportions (below the caption), at no
    // more than MAX_SCALE.
    QRectF fitted(const QRectF& area) {
        const double cw = W, ch = H - CAPTION;
        const double scale = std::min({ cw / area.width(), ch / area.height(), MAX_SCALE });
        const QSizeF size(cw / scale, ch / scale);
        return QRectF(area.center() - QPointF(size.width() / 2, size.height() / 2), size);
    }

    QRectF lerp(const QRectF& a, const QRectF& b, double t) {
        auto mix = [t](double x, double y) { return x + (y - x) * t; };
        return QRectF(QPointF(mix(a.left(), b.left()), mix(a.top(), b.top())),
                      QPointF(mix(a.right(), b.right()), mix(a.bottom(), b.bottom())));
    }

    double easeInOut(double t) { return t < 0.5 ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2) / 2; }

    // ── Frames ──────────────────────────────────────────────────────────────────

    void drawCaption(QPainter& p) {
        p.fillRect(QRect(0, 0, W, CAPTION), QColor(30, 32, 40));
        p.setPen(QColor(150, 160, 190));
        QFont small(QStringLiteral("Segoe UI"));
        small.setPixelSize(int(22 * U));
        p.setFont(small);
        p.drawText(QRectF(28 * U, 14 * U, W - 56 * U, 34 * U), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("UE XI  ·  step %1 / %2").arg(step_no).arg(step_total));
        p.setPen(Qt::white);
        QFont big(QStringLiteral("Segoe UI"));
        big.setPixelSize(int(30 * U));
        big.setWeight(QFont::DemiBold);
        p.setFont(big);
        p.drawText(QRectF(28 * U, 48 * U, W - 56 * U, CAPTION - 62 * U), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, caption);
        // Progress along the bottom of the caption.
        const double done = step_total ? double(step_no) / step_total : 0.0;
        p.fillRect(QRectF(0, CAPTION - 6 * U, W, 6 * U), QColor(60, 64, 80));
        p.fillRect(QRectF(0, CAPTION - 6 * U, W * done, 6 * U), QColor(99, 102, 241));
    }

    QImage renderFrame() {
        QImage image(W, H, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        scene->render(&p, QRectF(0, CAPTION, W, H - CAPTION), view, Qt::KeepAspectRatio);
        drawCaption(p);
        return image;
    }

    void emitFrame() {
        const QString file = out.filePath(QStringLiteral("frames/%1.png").arg(frame_no++, 6, 10, QLatin1Char('0')));
        if (!renderFrame().save(file)) throw std::runtime_error("Cannot write " + file.toStdString());
    }

    void holdFrames(double seconds) {
        // Encoded once, copied for the rest.
        QString first;
        for (int i = 0, n = int(std::lround(seconds * FPS)); i < n; ++i) {
            const QString file = out.filePath(QStringLiteral("frames/%1.png").arg(frame_no++, 6, 10, QLatin1Char('0')));
            if (first.isEmpty()) { renderFrame().save(file); first = file; }
            else QFile::copy(first, file);
        }
    }

    // The diagram as the step leaves it, at full size (2x), for a close look.
    void saveStepPicture() {
        const QRectF area = finalArea();
        const double scale = 2.0;
        QImage image((area.size() * scale).toSize(), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        scene->render(&p, QRectF(QPointF(0, 0), area.size() * scale), area);
        p.end();
        image.save(out.filePath(QStringLiteral("steps/%1.png").arg(step_no, 2, 10, QLatin1Char('0'))));
    }

    // One step: runs `change` on the editor, lets the scene glide into its new
    // layout (frame by frame, the camera following), and holds the result.
    void step(const QString& what, const std::function<void()>& change) {
        ++step_no;
        caption = what;
        const auto from = scene->nodeCenters();
        change();
        scene->rebuildAnimated(from);

        // The scene's glide, driven by hand so every frame is in it.
        QVariantAnimation* glide = nullptr;
        for (auto* a : scene->findChildren<QVariantAnimation*>())
            if (a->state() == QAbstractAnimation::Running) glide = a;
        const QRectF start = view;
        const QRectF target = fitted(finalArea());
        const int duration = glide ? glide->duration() : 0;
        // The camera takes a little longer than the boxes, so a jump is never abrupt.
        const int camera_ms = std::max(duration, 500);
        if (glide) glide->pause();
        const int frames = std::max(1, int(std::lround(camera_ms / 1000.0 * FPS)));
        for (int i = 1; i <= frames; ++i) {
            const int ms = i * camera_ms / frames;
            if (glide && ms < duration) glide->setCurrentTime(ms);
            else if (glide) { glide->setCurrentTime(duration); glide = nullptr; } // finishes and goes
            view = lerp(start, target, easeInOut(double(ms) / camera_ms));
            emitFrame();
        }
        if (glide) glide->setCurrentTime(duration);
        view = target;
        holdFrames(HOLD);
        saveStepPicture();

        int boxes = 0;
        for (const auto& n : ed->getAllNodes()) boxes += n->isDummy() ? 0 : 1;
        log_out << QStringLiteral("%1. %2   [%3 boxes, %4 layers]\n")
                       .arg(step_no, 2).arg(what).arg(boxes).arg(ed->getLayerCount());
        log_out.flush();
        std::printf("%2d. %s\n", step_no, qPrintable(what));
        std::fflush(stdout);
    }

    QString q(const std::string& s) { return QString::fromStdString(s); }

    // ── The steps ───────────────────────────────────────────────────────────────

    struct Step {
        QString what;
        std::function<void()> change;
    };
    std::vector<Step> steps;

    void add(const QString& what, std::function<void()> change) { steps.push_back({ what, std::move(change) }); }

    // A box below `parent`, through a new connection.
    void below(NodeAttributes a, const std::string& parent) {
        const std::string name = a.name;
        add(QStringLiteral("Create %1 below %2").arg(q(name), q(parent)), [a, parent] {
            const NodePtr p = box(parent);
            ed->createNode(a, p->getLayer() + 1, -1, p);
        });
    }
    // A new box as one more target of the connection source -> target.
    void forkDown(NodeAttributes a, const std::string& source, const std::string& target) {
        const std::string name = a.name;
        add(QStringLiteral("Fork down: %1 joins the connection %2 → %3").arg(q(name), q(source), q(target)), [a, source, target] {
            ed->createTarget(a, -1, edge(source, target));
        });
    }
    // An existing box as one more source of the connection source -> target.
    void addSource(const std::string& extra, const std::string& source, const std::string& target) {
        add(QStringLiteral("Fork up with existing box: %1 → %2").arg(q(extra), q(target)), [extra, source, target] {
            ed->addSourceToEdge(edge(source, target), box(extra));
        });
    }
    void addSources(std::initializer_list<const char*> extras, const std::string& source, const std::string& target) {
        for (const char* e : extras) addSource(e, source, target);
    }
    void forkDowns(std::initializer_list<NodeAttributes> boxes, const std::string& source, const std::string& target) {
        for (const auto& a : boxes) forkDown(a, source, target);
    }
    // A dashed equivalence (the dotted lines of the drawio).
    void equivalent(const std::string& a, const std::string& b) {
        add(QStringLiteral("Equivalence (dashed): %1 ⋯ %2").arg(q(a), q(b)), [a, b] {
            ed->addEquivalence(box(a), box(b), false);
        });
    }

    void script() {
        add(QStringLiteral("Create La 13"), [] { ed->createNode(la("La 13"), 0, -1, nullptr); });

        // Phase XB: La 13 over the hogares and circles, which reach La14/15.
        below(hogar("H98"), "La 13");
        forkDowns({ hogar("H96"), circle("C1"), circle("C2"), circle("C3") }, "La 13", "H98");
        below(la("La14/15"), "H98");
        addSources({ "H96", "C1", "C2", "C3" }, "H98", "La14/15");

        // Under La14/15, everything through one connection.
        below(hogar("H124"), "La14/15");
        forkDowns({ hogar("H123"), hogar("H122"), hogar("H118"), hogar("H119"), hogar("H92"),
                    hogar("H88"), hogar("H85"), hogar("H93"), hogar("H120") }, "La14/15", "H124");

        // Left column.
        below(hogar("H128"), "H124");
        below(hogar("H95"), "H92");
        below(lm("Lm 1-3"), "H95");
        addSources({ "H123", "H122", "H118", "H119" }, "H95", "Lm 1-3");

        // Lm and its sequence.
        below(lm("Lm"), "H85");
        addSources({ "H88", "H93" }, "H85", "Lm");
        below(lg("Lg15"), "H120");
        equivalent("Lm", "Lg15");

        below(hogar("H89-90"), "Lm");
        forkDowns({ hogar("H86"), hogar("H111") }, "Lm", "H89-90");
        below(hogar("H112"), "H111");
        below(lm("Lm 1"), "H86");
        addSources({ "H89-90", "H112" }, "H86", "Lm 1");

        below(hogar("H91"), "Lm 1");
        forkDowns({ hogar("H87"), hogar("H97"), hogar("H94") }, "Lm 1", "H91");
        below(hogar("H113"), "H97");
        below(lm("Lm 2"), "H87");
        addSources({ "H91", "H113", "H94" }, "H87", "Lm 2");

        below(hogar("H106"), "Lm 2");
        forkDown(hogar("H99"), "Lm 2", "H106");
        below(hogar("H104"), "H106");
        addSource("H99", "H106", "H104");
        forkDowns({ hogar("H117"), hogar("H114") }, "H106", "H104");
        below(hogar("H109"), "H104");
        below(hogar("H115-105"), "H109");
        below(lm("Lm 3"), "H115-105");
        addSources({ "H117", "H114" }, "H115-105", "Lm 3");

        // Right column, under Lg15.
        below(hogar("H121"), "Lg15");
        forkDown(la("La 16"), "Lg15", "H121");
        below(hogar("H126"), "H121");
        addSource("La 16", "H121", "H126");
        below(lg("Lg16 1-3"), "H126");
        below(la("La 17"), "Lg16 1-3");

        // The great connection where the four columns meet.
        below(hogar("H102"), "Lm 3");
        addSources({ "H128", "Lm 1-3", "La 17" }, "Lm 3", "H102");
        forkDowns({ hogar("H127"), hogar("H103"), lm("Lm 4-8"), hogar("H131") }, "Lm 3", "H102");
        below(hogar("H101"), "H102");
        below(hogar("H129"), "H103");
        below(hogar("H130"), "H129");
        below(lg("Lg 16 4-8"), "H131");
        equivalent("Lm 4-8", "Lg 16 4-8");

        // Phase XII.
        below(hogar("H107"), "H130");
        addSources({ "H101", "Lm 4-8", "Lg 16 4-8" }, "H130", "H107");
        forkDowns({ hogar("H132"), hogar("H133"), hogar("H135"), hogar("H136"), hogar("H116"), lg("Lg 17") },
                  "H130", "H107");
        below(hogar("H134"), "H133");
        below(lg("Lg 18"), "H134");
        addSources({ "H107", "H132", "H135", "H136", "H116", "Lg 17" }, "H134", "Lg 18");
        below(lm("La 18"), "Lg 18");
        below(hogar("H137"), "La 18");
    }

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "Usage: record_construction <output folder> [--size=WxH] [--fps=N] [--hold=SECONDS]\n");
        return 1;
    }
    for (int i = 2; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.startsWith(QStringLiteral("--size="))) {
            const QStringList wh = arg.mid(7).split(QLatin1Char('x'));
            W = wh.value(0).toInt(); H = wh.value(1).toInt();
        }
        else if (arg.startsWith(QStringLiteral("--fps="))) FPS = arg.mid(6).toInt();
        else if (arg.startsWith(QStringLiteral("--hold="))) HOLD = arg.mid(7).toDouble();
    }
    U = W / 1080.0;
    CAPTION = int(std::lround(132 * U));
    MAX_SCALE = 1.6 * U;
    ui::i18n::apply(ui::i18n::Language::English);

    out = QDir(QString::fromLocal8Bit(argv[1]));
    out.mkpath(QStringLiteral("frames"));
    out.mkpath(QStringLiteral("steps"));
    log_file.setFileName(out.filePath(QStringLiteral("steps.txt")));
    if (!log_file.open(QIODevice::WriteOnly | QIODevice::Text)) return 1;
    log_out.setDevice(&log_file);

    ed = std::make_unique<HypergraphEditor>(GraphicalHypergraph("UE XI"));
    scene = std::make_unique<DiagramScene>(ed.get());
    scene->rebuild();
    settle();
    view = fitted(QRectF(-200, -200, 400, 400));

    script();
    step_total = int(steps.size());
    try {
        for (const Step& s : steps) step(s.what, s.change);
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "Step %d (%s) failed: %s\n", step_no, qPrintable(caption), e.what());
        return 2;
    }

    // The finished diagram stays a little longer.
    caption = QStringLiteral("UE XI finished");
    holdFrames(2.5);
    const QRectF area = finalArea();
    std::printf("Final diagram: %.0f x %.0f scene units, %d frames\n", area.width(), area.height(), frame_no);
    return 0;
}
