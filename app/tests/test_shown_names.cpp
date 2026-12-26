#include <gtest/gtest.h>

#include "AppDialogs.h"
#include "DiagramExport.h"
#include "DiagramScene.h"
#include "DiagramTabBar.h"
#include "DiagramTabWidget.h"
#include "DiagramView.h"
#include "GraphicalHypergraph.h"
#include "JointGraphicalHypergraph.h"
#include "MainWindow.h"
#include "NodeDialogs.h"
#include "NodeEditorWidgets.h"
#include "NodeItem.h"
#include "NodeVisuals.h"
#include "OptionsHelp.h"
#include "Project.h"
#include "Text.h"
#include "Translation.h"
#include "UiStyle.h"

#include <QAction>
#include <QApplication>
#include <QScreen>
#include <QStyle>
#include <QWheelEvent>
#include <QAbstractButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QElapsedTimer>
#include <QGraphicsSceneContextMenuEvent>
#include <QEnterEvent>
#include <QGraphicsScene>
#include <QComboBox>
#include <QFocusEvent>
#include <QFrame>
#include <QLabel>
#include <QVBoxLayout>
#include <QLineEdit>
#include <QToolButton>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include <functional>
#include <map>
#include <set>
#include <stdexcept>

// ============================================================================
// Names shown in dialogs, menus and messages
//
// Nothing limits a name's length (a file can bring one of thousands of
// characters). Shown whole, a long name stretched a dialog or a menu past the
// screen. Wherever a name is shown it is cut to its first characters and "…";
// it stays whole where it is edited.
// ============================================================================

using app_logic::Project;
using hypergraph_logic::NodeAttributes;

namespace {

    void ensureApplication() {
        if (QCoreApplication::instance()) return;
        static int argc = 1;
        static char name[] = "app_logic_tests";
        static char* argv[] = { name, nullptr };
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static QApplication app(argc, argv);
    }

    // Well above what is shown (60 characters and the words around them), far
    // below the thousands of a long name.
    constexpr qsizetype SHORT_TEXT = 200;

    std::string longName(char letter = 'W') { return std::string(5000, letter); }

    // The longest text of the dialog's labels.
    qsizetype longestLabel(QWidget& dialog) {
        qsizetype longest = 0;
        for (QLabel* l : dialog.findChildren<QLabel*>()) longest = std::max(longest, l->text().size());
        return longest;
    }

    void closeWindows() {
        QList<QPointer<ui::MainWindow>> windows;
        for (QWidget* w : QApplication::topLevelWidgets())
            if (auto* window = qobject_cast<ui::MainWindow*>(w)) windows << window;
        for (const auto& window : windows) delete window.data(); // closing would ask to save
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

} // namespace

// The first characters and "…", counting characters and not bytes, never
// splitting one, on one line.
TEST(ShownNames, ALongNameIsCutToItsFirstCharacters) {
    using hypergraph_logic::shownName;
    EXPECT_EQ(shownName("Pozo 3"), "Pozo 3");
    EXPECT_EQ(shownName(std::string(60, 'a')), std::string(60, 'a'));
    EXPECT_EQ(shownName(std::string(61, 'a')), std::string(59, 'a') + "…");
    EXPECT_EQ(shownName("Muro\nnorte\tbajo"), "Muro norte bajo");
    EXPECT_EQ(shownName("abcd efgh", 6), "abcd…"); // no space before "…"

    // "ñ" is two bytes in UTF-8, an emoji four (two UTF-16 units in Qt).
    std::string spanish;
    for (int i = 0; i < 100; ++i) spanish += "ñ";
    const QString cut = QString::fromStdString(shownName(spanish));
    EXPECT_EQ(cut.size(), 60);
    EXPECT_TRUE(cut.endsWith(QChar(0x2026)));

    QString emoji;
    for (int i = 0; i < 100; ++i) emoji += QString::fromUtf8("\xF0\x9F\x8F\xBA"); // 🏺
    const QString shown = ui::style::shownName(emoji);
    EXPECT_EQ(shown.toUcs4().size(), 60);
    for (qsizetype i = 0; i + 1 < shown.size(); ++i)
        if (shown[i].isHighSurrogate()) EXPECT_TRUE(shown[i + 1].isLowSurrogate()) << i;
    EXPECT_FALSE(shown[shown.size() - 2].isHighSurrogate());
}

// A path keeps its start and its end, the file's own name; a list says how
// many it leaves out.
TEST(ShownNames, PathsAndListsAreShortToo) {
    ensureApplication();
    const QString path = QStringLiteral("C:\\") + QString(300, 'd') + QStringLiteral("\\Excavación 2024.json");
    const QString shown = ui::style::shownPath(path);
    EXPECT_EQ(shown.size(), 100);
    EXPECT_TRUE(shown.startsWith(QStringLiteral("C:\\ddd")));
    EXPECT_TRUE(shown.endsWith(QStringLiteral("\\Excavación 2024.json")));
    EXPECT_EQ(ui::style::shownPath(QStringLiteral("C:\\a.json")), QStringLiteral("C:\\a.json"));

    QStringList names;
    for (int i = 1; i <= 11; ++i) names << QStringLiteral("E%1").arg(i);
    EXPECT_EQ(ui::style::shownList(names.mid(0, 2)), QStringLiteral("E1, E2"));
    EXPECT_EQ(ui::style::shownList(names.mid(0, 2), true), QStringLiteral("«E1», «E2»"));
    EXPECT_EQ(ui::style::shownList(names), QStringLiteral("E1, E2, E3, E4, E5, E6, E7, E8 y 3 más"));
    EXPECT_LE(ui::style::shownList({ QString::fromStdString(longName()) }).size(), 60);
}

// The box's dialog names the box in its banner; fusing, each column is
// headed by its box's name. The field keeps the whole name.
TEST(ShownNames, TheBoxDialogsShowAShortName) {
    ensureApplication();
    const NodeAttributes box(longName());
    ui::NodeDialog edit(ui::NodeDialog::Mode::Edit, box, {}, nullptr, nullptr);
    EXPECT_LE(longestLabel(edit), SHORT_TEXT);
    EXPECT_LT(edit.sizeHint().width(), 1600);
    EXPECT_EQ(edit.attributes().name, box.name);

    ui::FuseNodesDialog fuse(box, NodeAttributes(longName('M')), {});
    EXPECT_LE(longestLabel(fuse), SHORT_TEXT);
    for (QWidget* w : fuse.findChildren<QWidget*>()) EXPECT_LE(w->toolTip().size(), 400);
    EXPECT_LT(fuse.sizeHint().width(), 1600);
    EXPECT_EQ(fuse.attributes().name, box.name);
}

// "Deshacer: eliminar «…»" and the joint diagram's messages name a diagram.
TEST(ShownNames, UndoLabelsAndMessagesShowAShortName) {
    {
        Project p("P");
        p.addDiagram();
        p.getEditor(1).setName(longName());
        p.removeDiagram(1);
        EXPECT_LE(p.projectUndoLabel().size(), static_cast<std::size_t>(SHORT_TEXT));
        EXPECT_EQ(p.projectUndoLabel().rfind("eliminar «WWW", 0), 0u);
    } // only one joint diagram at a time: the project's goes first

    hypergraph_logic::GraphicalHypergraph g(longName());
    auto joint = hypergraph_logic::JointGraphicalHypergraph::create("j");
    joint->addHypergraph(g, 0.0);
    try {
        joint->addHypergraph(g, 0.0);
        ADD_FAILURE() << "adding the same diagram twice";
    }
    catch (const std::exception& e) {
        EXPECT_LE(std::string(e.what()).size(), static_cast<std::size_t>(SHORT_TEXT));
    }
}

// The window's title names the project; a box's menu names the box, and the
// hint after one of its entries too.
TEST(ShownNames, TheWindowAndTheBoxMenuShowAShortName) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(ui::i18n::Language::Spanish);

    Project project(longName('P'));
    const auto top = project.getEditor(0).createNode(NodeAttributes(longName()), 0, -1, nullptr);
    project.getEditor(0).createNode(NodeAttributes("2"), 1, -1, top);
    project.getEditor(0).createNode(NodeAttributes("3"), 0, -1, nullptr); // can go above box 1
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    EXPECT_LE(window->windowTitle().size(), SHORT_TEXT);
    EXPECT_TRUE(window->windowTitle().startsWith(QStringLiteral("PPP")));

    ui::DiagramScene* scene = nullptr;
    ui::NodeItem* item = nullptr;
    for (auto* s : window->findChildren<ui::DiagramScene*>())
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == top.get()) { scene = s; item = n; }
    ASSERT_TRUE(item);
    EXPECT_LE(item->toolTip().size(), 400);

    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QMenu* menu = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* m = qobject_cast<QMenu*>(w); m && m->isVisible()) menu = m;
    ASSERT_TRUE(menu);

    // Every entry and every text of the menu, its header and submenus included.
    QAction* below = nullptr;
    std::set<QMenu*> seen;
    std::function<void(QMenu*)> check = [&](QMenu* m) {
        if (!seen.insert(m).second) return;
        for (QAction* a : m->actions()) {
            EXPECT_LE(a->text().size(), SHORT_TEXT) << a->text().left(80).toStdString();
            if (a->text().startsWith(QStringLiteral("Caja «WWW")) && a->text().endsWith(QStringLiteral("por debajo de")))
                below = a;
            if (a->menu()) check(a->menu());
        }
        for (QLabel* l : m->findChildren<QLabel*>()) EXPECT_LE(l->text().size(), SHORT_TEXT);
    };
    check(menu);
    EXPECT_LT(menu->sizeHint().width(), 1600);
    ASSERT_TRUE(below);
    ASSERT_TRUE(below->isEnabled());

    QString hint;
    QObject::connect(scene, &ui::DiagramScene::interactionHintChanged, [&hint](const QString& h) { hint = h; });
    below->trigger();
    EXPECT_FALSE(hint.isEmpty());
    EXPECT_LE(hint.size(), SHORT_TEXT);
    menu->close();

    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A label taller than its box scrolls, with the wheel or with the slim bar
// along its right edge. That bar lies inside the band that resizes the box: a
// press on it started a resize, so it could not be dragged. Now the bar wins:
// on it the cursor is no resize cursor, dragging its thumb scrolls, a press
// lower on it jumps there, and a double click on it opens no dialog. Just
// outside the box's edge, the box is still resized.
TEST(ShownNames, TheLabelScrollBarCanBeDragged) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(ui::i18n::Language::Spanish);

    Project project("P");
    std::string words;
    for (int i = 0; i < 120; ++i) words += "Estrato ";
    const auto box = project.getEditor(0).createNode(NodeAttributes(words), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();

    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    auto itemOf = [&]() -> ui::NodeItem* {
        for (QGraphicsItem* i : view->scene()->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == box.get()) return n;
        return nullptr;
    };
    auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, QPointF(at), view->viewport()->mapToGlobal(QPointF(at)), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &e);
    };
    auto settle = [] {
        QElapsedTimer w; w.start();
        while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };

    view->resetZoom(); // 100%: the bar is 3 pixels wide
    QCoreApplication::processEvents();
    ui::NodeItem* item = itemOf();
    ASSERT_TRUE(item);
    const QSizeF size = item->rect().size();
    const auto overflow = ui::node_visuals::labelOverflow(box->getAttributes(), item->rect(), box->getBoxSizes());
    ASSERT_GT(overflow.max_scroll, 20.0);
    auto onScreen = [&](QPointF in_item) { return view->mapFromScene(item->mapToScene(in_item)); };

    // Over the thumb: no resize cursor.
    const auto bar = ui::node_visuals::labelScrollBar(overflow, 0.0);
    const QPoint thumb = onScreen(bar.thumb.center());
    send(QEvent::MouseMove, thumb, Qt::NoButton, Qt::NoButton);
    const Qt::CursorShape shape = item->hasCursor() ? item->cursor().shape() : Qt::ArrowCursor;
    EXPECT_NE(shape, Qt::SizeHorCursor);
    EXPECT_NE(shape, Qt::SizeFDiagCursor);
    EXPECT_NE(shape, Qt::SizeBDiagCursor);

    // Dragging the thumb down scrolls the label; the box keeps its size.
    send(QEvent::MouseButtonPress, thumb, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, thumb + QPoint(0, 10), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseMove, thumb + QPoint(0, 20), Qt::NoButton, Qt::LeftButton);
    EXPECT_GT(item->labelScroll(), 0.0);
    EXPECT_EQ(item->rect().size(), size);
    const double dragged = item->labelScroll();
    send(QEvent::MouseMove, thumb + QPoint(-15, 20), Qt::NoButton, Qt::LeftButton); // sideways: nothing more
    EXPECT_DOUBLE_EQ(item->labelScroll(), dragged);
    send(QEvent::MouseButtonRelease, thumb + QPoint(-15, 20), Qt::LeftButton, Qt::NoButton);
    EXPECT_EQ(item->pos(), QPointF()); // not dragged away either
    settle();
    item = itemOf();
    ASSERT_TRUE(item);
    EXPECT_EQ(item->rect().size(), size); // and no resize was sent to the diagram

    // A press at the bottom of the bar jumps there.
    const QPoint bottom = onScreen(QPointF(bar.track.center().x(), bar.track.bottom() - 1.0));
    send(QEvent::MouseMove, bottom, Qt::NoButton, Qt::NoButton);
    send(QEvent::MouseButtonPress, bottom, Qt::LeftButton, Qt::LeftButton);
    EXPECT_GT(item->labelScroll(), overflow.max_scroll * 0.8);
    send(QEvent::MouseButtonRelease, bottom, Qt::LeftButton, Qt::NoButton);

    // A double click on it opens no dialog.
    bool dialog = false;
    QTimer::singleShot(100, [&dialog] {
        if (QWidget* w = QApplication::activeModalWidget()) { dialog = true; w->close(); }
    });
    send(QEvent::MouseButtonPress, thumb, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, thumb, Qt::LeftButton, Qt::NoButton);
    send(QEvent::MouseButtonDblClick, thumb, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, thumb, Qt::LeftButton, Qt::NoButton);
    settle();
    EXPECT_FALSE(dialog);
    item = itemOf();
    ASSERT_TRUE(item);
    EXPECT_EQ(item->rect().size(), size);

    // Zoomed far out the bar is under a pixel wide: a press just inside the
    // box's right edge still takes it (and its middle jumps there).
    for (int k = 0; k < 12; ++k) view->zoomOut();
    QCoreApplication::processEvents();
    ASSERT_LT(view->currentZoom(), 0.3);
    item = itemOf();
    ASSERT_TRUE(item);
    {
        const QPoint inside = onScreen(QPointF(item->rect().right(), item->rect().center().y())) - QPoint(2, 0);
        send(QEvent::MouseMove, inside, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, inside, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, inside + QPoint(0, 3), Qt::NoButton, Qt::LeftButton);
        EXPECT_GT(item->labelScroll(), 0.0);
        EXPECT_EQ(item->rect().size(), size);
        send(QEvent::MouseButtonRelease, inside + QPoint(0, 3), Qt::LeftButton, Qt::NoButton);
        settle();
        item = itemOf();
        ASSERT_TRUE(item);
        EXPECT_EQ(item->rect().size(), size);
    }
    view->resetZoom();
    QCoreApplication::processEvents();
    item = itemOf();
    ASSERT_TRUE(item);

    // Just outside the right edge, the box is still resized.
    const QPoint edge = onScreen(QPointF(item->rect().right() + 2.0, item->rect().center().y()));
    send(QEvent::MouseMove, edge, Qt::NoButton, Qt::NoButton);
    ASSERT_TRUE(item->hasCursor());
    EXPECT_EQ(item->cursor().shape(), Qt::SizeHorCursor);
    send(QEvent::MouseButtonPress, edge, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, edge + QPoint(20, 0), Qt::NoButton, Qt::LeftButton);
    EXPECT_GT(item->rect().width(), size.width());
    send(QEvent::MouseButtonRelease, edge + QPoint(20, 0), Qt::LeftButton, Qt::NoButton);
    settle();

    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A menu taller than the screen was laid out in columns side by side, and
// past about 150 entries (a box with that many connections, in "Conexiones
// hipotéticas") the columns ran off the screen. The app's menus scroll: one
// column, as tall as the screen at most.
TEST(ShownNames, ALongMenuScrollsInsteadOfLeavingTheScreen) {
    ensureApplication();
    QMenu* menu = ui::style::createMenu();
    for (int i = 0; i < 400; ++i) menu->addAction(QStringLiteral("Con «Caja %1» (abajo)").arg(i));
    const QRect screen = QGuiApplication::primaryScreen()->geometry();
    menu->popup(screen.center());
    QCoreApplication::processEvents();
    ASSERT_TRUE(menu->isVisible());
    std::set<int> columns;
    for (QAction* a : menu->actions()) columns.insert(menu->actionGeometry(a).x());
    EXPECT_EQ(columns.size(), 1u);
    EXPECT_LE(menu->height(), screen.height());
    EXPECT_TRUE(screen.contains(menu->geometry())) << menu->geometry().width() << "x" << menu->geometry().height();
    menu->close();
    delete menu;
}

// An error can quote what a damaged file holds: opening one whose broken
// string is long gave a 20,000-character message. The dialog wrapped it into
// hundreds of lines and grew past the screen, its button out of reach; a long
// word without spaces was cut off at the label's edge. Now a message is cut to
// 800 characters and a long word breaks, so the dialog stays on the screen.
TEST(ShownNames, ALongMessageKeepsTheDialogOnTheScreen) {
    ensureApplication();
    std::string words;
    while (words.size() < 20000) words += "estrato ";
    ui::StyledDialog spaced(ui::StyledDialog::Badge::Error, QStringLiteral("No se ha podido abrir el proyecto"));
    spaced.setMessage(QString::fromStdString(words));
    spaced.addButton(QStringLiteral("Aceptar"), 1, ui::StyledDialog::ButtonStyle::Primary, true);
    EXPECT_LT(spaced.sizeHint().height(), 700);

    ui::StyledDialog solid(ui::StyledDialog::Badge::Error, QString(3000, QLatin1Char('T')));
    solid.setMessage(QString(30000, QLatin1Char('1')));
    EXPECT_LT(solid.sizeHint().height(), 700);
    EXPECT_LT(solid.sizeHint().width(), 800);
    for (QLabel* l : solid.findChildren<QLabel*>()) {
        if (!l->text().startsWith(QStringLiteral("111"))) continue;
        // It breaks into lines instead of being cut at the edge: as tall as its lines.
        EXPECT_GT(l->heightForWidth(440), 3 * l->fontMetrics().height());
        EXPECT_LE(l->text().size(), 900);
    }

    ui::StyledDialog plain(ui::StyledDialog::Badge::Info, QStringLiteral("Proyecto exportado"));
    plain.setMessage(QStringLiteral("La carpeta «Corte A» contiene 3 imágenes."));
    bool found = false;
    for (QLabel* l : plain.findChildren<QLabel*>())
        found = found || l->text() == QStringLiteral("La carpeta «Corte A» contiene 3 imágenes.");
    EXPECT_TRUE(found); // a usual message is shown as it is
}

// The app's dialogs have no title bar to drag them back by. Centred on a main
// window near a corner of the screen, they opened partly off it: the top of a
// message, or the help window's close button, out of reach. Now they open
// centred on the window but whole on its screen.
TEST(ShownNames, ADialogOpensWholeOnTheScreen) {
    ensureApplication();
    const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
    QWidget host;
    host.setGeometry(screen.left(), screen.top(), 300, 200); // in the top left corner
    host.show();
    QCoreApplication::processEvents();

    ui::StyledDialog dialog(ui::StyledDialog::Badge::Error, QStringLiteral("No se ha podido abrir el proyecto"), &host);
    dialog.setMessage(QStringLiteral("«Excavación» no es un proyecto válido del Taller Matrix Harris."));
    dialog.addButton(QStringLiteral("Entendido"), 1, ui::StyledDialog::ButtonStyle::Primary, true);
    dialog.show();
    QCoreApplication::processEvents();
    EXPECT_TRUE(screen.contains(dialog.geometry()))
        << dialog.geometry().x() << "," << dialog.geometry().y() << " " << dialog.width() << "x" << dialog.height();
    dialog.close();

    // The helper itself: centred where there is room, whole on the screen
    // otherwise, its top left corner first when it is larger.
    host.setGeometry(screen.center().x() - 150, screen.center().y() - 100, 300, 200);
    const QPoint centred = ui::dialogs::placeOnScreen(QSize(100, 80), &host);
    EXPECT_EQ(centred + QPoint(50, 40), host.geometry().center() + QPoint(1, 1) - QPoint(1, 1));
    host.setGeometry(screen.right() - 100, screen.bottom() - 50, 100, 50);
    const QPoint corner = ui::dialogs::placeOnScreen(QSize(400, 300), &host);
    EXPECT_TRUE(screen.contains(QRect(corner, QSize(400, 300))));
    const QPoint larger = ui::dialogs::placeOnScreen(screen.size() + QSize(200, 200), &host);
    EXPECT_EQ(larger, screen.topLeft());
}

// Qt let the main window shrink to 310 x 288, where the tab strip and the
// floating "Minimizar cruces" panel took all of it: no diagram could be seen.
// It has a minimum now (800 x 600, or the screen when that is smaller), and
// there the drawing area keeps most of its room.
TEST(ShownNames, TheMainWindowKeepsRoomForTheDrawing) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    Project project("P");
    for (int i = 1; i < 12; ++i) project.addDiagram();
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    window->resize(100, 100);
    QCoreApplication::processEvents();
    const QSize screen = QGuiApplication::primaryScreen()->availableGeometry().size();
    EXPECT_GE(window->width(), std::min(800, screen.width() - 16));
    EXPECT_GE(window->height(), std::min(600, screen.height() - 48));
    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    EXPECT_GT(view->height(), 200);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A diagram's tab shows its delete button while the mouse is over it, and
// hides it while its name is edited. After a rename the button stayed hidden
// until the mouse left the tab and came back.
TEST(ShownNames, ATabGetsItsDeleteButtonBackAfterARename) {
    ensureApplication();
    QGraphicsScene scene;
    ui::DiagramTabWidget tab(&scene, QStringLiteral("Corte A"), false);
    tab.show();
    QEnterEvent enter(QPointF(10, 10), QPointF(10, 10), QPointF(10, 10));
    QCoreApplication::sendEvent(&tab, &enter);
    auto* trash = tab.findChild<QToolButton*>(QStringLiteral("tabTrash"));
    ASSERT_TRUE(trash);
    EXPECT_TRUE(trash->isVisible());
    tab.startRename();
    EXPECT_FALSE(trash->isVisible());
    auto* edit = tab.findChild<QLineEdit*>(QStringLiteral("tabNameEdit"));
    ASSERT_TRUE(edit);
    edit->setText(QStringLiteral("Corte B"));
    emit edit->editingFinished(); // Enter
    EXPECT_TRUE(trash->isVisible());
}

// The font size field takes typed sizes. Left empty (or "0"), it should show
// the size in use again; it kept the empty text, as if no size were set,
// because the field only reports the end of editing for a valid size.
TEST(ShownNames, AnEmptiedFontSizeShowsTheSizeInUseAgain) {
    ensureApplication();
    QWidget host;
    auto* layout = new QVBoxLayout(&host);
    auto* sizes = new ui::FontSizeSelector(&host);
    auto* other = new QLineEdit(&host);
    layout->addWidget(sizes);
    layout->addWidget(other);
    host.show();
    sizes->setValue(12);
    auto* combo = sizes->findChild<QComboBox*>();
    ASSERT_TRUE(combo && combo->lineEdit());
    for (const QString& typed : { QString(), QStringLiteral("0"), QStringLiteral("00") }) {
        combo->lineEdit()->setFocus();
        QCoreApplication::processEvents();
        combo->lineEdit()->selectAll();
        combo->lineEdit()->del();
        if (!typed.isEmpty()) combo->lineEdit()->insert(typed);
        other->setFocus(); // leaves the field
        QCoreApplication::processEvents();
        QFocusEvent out(QEvent::FocusOut, Qt::TabFocusReason);
        QCoreApplication::sendEvent(combo->lineEdit(), &out);
        QCoreApplication::processEvents();
        EXPECT_EQ(combo->currentText(), QStringLiteral("12")) << "typed '" << typed.toStdString() << "'";
        EXPECT_EQ(sizes->value(), 12);
    }
}

// Esquema › Renombrar (F2) renames the active diagram in its tab. With the
// strip scrolled away from that tab (the wheel scrolls it), the name field
// opened out of sight, and what was typed went to a field nobody could see.
TEST(ShownNames, RenamingATabOutOfSightBringsItIntoView) {
    ensureApplication();
    std::vector<std::unique_ptr<QGraphicsScene>> scenes;
    ui::DiagramTabBar bar;
    for (int i = 0; i < 30; ++i) {
        scenes.push_back(std::make_unique<QGraphicsScene>());
        bar.addTab(scenes.back().get(), QStringLiteral("Corte %1").arg(i));
    }
    bar.resize(700, 220);
    bar.show();
    bar.setActiveTab(29);
    QElapsedTimer t; t.start();
    while (t.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    auto* strip = qobject_cast<QScrollArea*>(bar.tabStrip());
    ASSERT_TRUE(strip);
    ASSERT_GT(strip->horizontalScrollBar()->maximum(), 0);
    strip->horizontalScrollBar()->setValue(0); // the user scrolled back to the first tabs

    bar.startRename(29);
    t.restart();
    while (t.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    auto* field = bar.tabAt(29)->findChild<QLineEdit*>();
    ASSERT_TRUE(field && field->isVisible());
    const QRect shown(field->mapTo(strip->viewport(), QPoint(0, 0)), field->size());
    EXPECT_TRUE(strip->viewport()->rect().contains(shown))
        << "field at " << shown.x() << ", viewport " << strip->viewport()->width() << " wide";
}

// A box's menu is about 700 pixels tall: on a smaller screen (1920 x 1080 at
// 150%) it scrolls (C38). Its "?" buttons were placed once, when it opened:
// scrolled, they stayed put and pointed at other options, or sat over the
// scroll arrows. Here a menu of options with help, longer than the screen.
TEST(ShownNames, TheHelpButtonsOfAScrolledMenuFollowTheirOptions) {
    ensureApplication();
    ui::i18n::apply(ui::i18n::Language::Spanish);
    QWidget host;
    QMenu* menu = ui::style::createMenu();
    const QString topic = ui::help::allTopics().front().id;
    for (int i = 0; i < 60; ++i)
        menu->addAction(QStringLiteral("Opción %1").arg(i))->setProperty(ui::help::TOPIC_PROPERTY, topic);
    ui::help::addHelpButtons(menu, &host);
    menu->popup(QGuiApplication::primaryScreen()->geometry().topLeft());
    QCoreApplication::processEvents();
    ASSERT_TRUE(menu->isVisible());
    ASSERT_LT(menu->height(), menu->sizeHint().height()) << "the menu does not scroll on this screen";

    // Each "?" and the option it belongs to, as opened.
    std::map<QAbstractButton*, QAction*> owner;
    for (QAbstractButton* b : menu->findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly))
        if (b->isVisible()) owner[b] = menu->actionAt(b->geometry().center());
    ASSERT_GE(owner.size(), 10u);

    const int scroller = menu->style()->pixelMetric(QStyle::PM_MenuScrollerHeight, nullptr, menu);
    auto check = [&](const char* when) {
        int shown = 0;
        for (auto [button, action] : owner) {
            ASSERT_TRUE(action) << when;
            const QRect r = menu->actionGeometry(action);
            const bool in_sight = r.top() >= scroller && r.bottom() <= menu->height() - scroller;
            if (!in_sight) {
                EXPECT_FALSE(button->isVisible()) << when << ": a \"?\" over the arrows, for " << action->text().toStdString();
                continue;
            }
            ++shown;
            EXPECT_TRUE(button->isVisible()) << when << ": " << action->text().toStdString();
            EXPECT_EQ(menu->actionAt(button->geometry().center()), action) << when << ": " << action->text().toStdString();
        }
        EXPECT_GT(shown, 0) << when;
    };
    check("opened");
    for (int i = 0; i < 6; ++i) {
        QWheelEvent down(QPointF(menu->width() / 2.0, menu->height() / 2.0), menu->mapToGlobal(menu->rect().center()).toPointF(),
            QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(menu, &down);
        QCoreApplication::processEvents();
    }
    QElapsedTimer t; t.start();
    while (t.elapsed() < 100) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    check("scrolled down");
    menu->close();
    delete menu;
}

// The tour's first card also has the language button, which its picture's
// room did not count: in any window it came out about 2 pixels taller than
// the window allows, its rounded bottom cut off at the window's edge.
TEST(ShownNames, EveryCardOfTheTourIsWholeInASmallWindow) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(ui::i18n::Language::Spanish);
    auto* window = new ui::MainWindow;
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    window->resize(800, 600);
    auto wait = [](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); };
    wait(100);
    window->startTutorialIfFirstRun(true);
    wait(600);
    auto card = [&]() -> QFrame* {
        for (auto* f : window->findChildren<QFrame*>()) if (f->objectName() == QStringLiteral("tutorialCard")) return f;
        return nullptr;
    };
    ASSERT_TRUE(card());
    for (int step = 1; step <= 3; ++step) {
        QFrame* c = card();
        ASSERT_TRUE(c);
        wait(500); // its move
        const QRect inside = c->parentWidget()->rect().adjusted(8, 8, -8, -8);
        EXPECT_TRUE(inside.contains(c->geometry())) << "step " << step << ": card " << c->geometry().y() << " + "
            << c->geometry().height() << " in " << c->parentWidget()->height();
        for (auto* b : c->findChildren<QPushButton*>())
            if (b->objectName() == QStringLiteral("primary")) { b->click(); break; }
    }
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Ayuda › Atajos y controles was 762 pixels tall whatever the screen: on a
// 1920 x 1080 screen at 160 % (628 usable) or a 1366 x 768 one at 125 %, its
// "Cerrar" and last rows were below the screen. Its body now scrolls when
// the screen is short; the test screen is made short by a tall body.
TEST(ShownNames, ATallDialogBodyScrollsAndKeepsItsButtonsOnTheScreen) {
    ensureApplication();
    QWidget host;
    host.resize(400, 300);
    host.show();
    const QRect avail = host.screen()->availableGeometry();
    auto make = [&](int rows, ui::StyledDialog& dlg) {
        auto* body = new QWidget;
        auto* v = new QVBoxLayout(body);
        for (int i = 0; i < rows; ++i) v->addWidget(new QLabel(QStringLiteral("Fila %1").arg(i)));
        QScrollArea* holder = ui::dialogs::scrollingBody(body);
        dlg.setBody(holder);
        dlg.addButton(QStringLiteral("Cerrar"), 0, ui::StyledDialog::ButtonStyle::Primary, true, true);
        ui::dialogs::fitScrollingBody(dlg, holder);
        return holder;
    };
    {   // room enough: whole, no bar
        ui::StyledDialog dlg(ui::StyledDialog::Badge::Info, QStringLiteral("Atajos"), &host);
        QScrollArea* holder = make(5, dlg);
        dlg.show();
        QCoreApplication::processEvents();
        EXPECT_EQ(holder->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        EXPECT_GE(holder->height(), holder->widget()->sizeHint().height());
        dlg.close();
    }
    {   // taller than the screen: scrolls, and "Cerrar" is on the screen
        ui::StyledDialog dlg(ui::StyledDialog::Badge::Info, QStringLiteral("Atajos"), &host);
        make(avail.height() / 10, dlg);
        dlg.show();
        QCoreApplication::processEvents();
        EXPECT_LE(dlg.height(), avail.height());
        QPushButton* close = nullptr;
        for (auto* b : dlg.findChildren<QPushButton*>()) if (b->text() == QStringLiteral("Cerrar")) close = b;
        ASSERT_TRUE(close);
        EXPECT_TRUE(avail.contains(QRect(close->mapToGlobal(QPoint(0, 0)), close->size())));
        dlg.close();
    }
}

// A box's long text scrolls on screen (wheel, or its bar since C37). An
// export pictured the box as scrolled: the PNG or PDF showed the middle of
// its text, cut at the top, wherever the user had left it.
TEST(ShownNames, AnExportShowsALongTextFromItsStart) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(ui::i18n::Language::Spanish);

    Project project("P");
    std::string words;
    for (int i = 0; i < 120; ++i) words += "Estrato " + std::to_string(i) + " ";
    const auto box = project.getEditor(0).createNode(NodeAttributes(words), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();
    ui::DiagramView* view = nullptr;
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    ui::NodeItem* item = nullptr;
    for (QGraphicsItem* i : view->scene()->items())
        if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == box.get()) item = n;
    ASSERT_TRUE(item);

    const QString before = dir.filePath(QStringLiteral("before.png"));
    const QString after = dir.filePath(QStringLiteral("after.png"));
    ASSERT_TRUE(ui::exporting::writeImage(before, view->scene()));
    QGraphicsSceneWheelEvent wheel(QEvent::GraphicsSceneWheel);
    wheel.setScenePos(item->sceneBoundingRect().center());
    wheel.setDelta(-360);
    wheel.setOrientation(Qt::Vertical);
    for (int i = 0; i < 3; ++i) QCoreApplication::sendEvent(view->scene(), &wheel);
    ASSERT_GT(item->labelScroll(), 0.0) << "the text did not scroll";
    const double scrolled = item->labelScroll();
    ASSERT_TRUE(ui::exporting::writeImage(after, view->scene()));
    EXPECT_EQ(QImage(before), QImage(after));
    EXPECT_EQ(item->labelScroll(), scrolled) << "the box on screen stays as the user left it";

    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}
