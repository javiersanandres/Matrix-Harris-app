#include <gtest/gtest.h>

#include "AppDialogs.h"
#include "DiagramScene.h"
#include "DiagramTabBar.h"
#include "DiagramTabWidget.h"
#include "DiagramView.h"
#include "FocusRing.h"
#include "MainWindow.h"
#include "NodeDialogs.h"
#include "NodeItem.h"
#include "PieceClipboard.h"
#include "Project.h"
#include "ProjectSettingsDialog.h"
#include "Translation.h"
#include "Tutorial.h"
#include "UiStyle.h"
#include "ViewOverlays.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPalette>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

// ============================================================================
// Details of the main window and its dialogs: what is being typed when another
// action comes, texts shown as they are, and room for larger system text.
// ============================================================================

using app_logic::Project;
using hypergraph_logic::NodeAttributes;

namespace {

    // The application, with settings of its own (never the user's), in Spanish.
    class WindowDetails : public ::testing::Test {
    protected:
        void SetUp() override {
            if (!QApplication::instance()) {
                static int argc = 1;
                static char name[] = "app_logic_tests";
                static char* argv[] = { name, nullptr };
                new QApplication(argc, argv);
            }
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
            ui::i18n::apply(ui::i18n::Language::Spanish);
        }
        void TearDown() override {
            for (QWidget* w : QApplication::topLevelWidgets())
                if (qobject_cast<QMenu*>(w)) w->close();
            delete window;
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QCoreApplication::processEvents();
            QSettings::setDefaultFormat(QSettings::NativeFormat);
        }

        static void wait(int ms) {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }

        void open(Project&& project) {
            window = new ui::MainWindow(std::move(project));
            window->resize(1200, 800);
            window->show();
            window->activateWindow();
            wait(50);
            bar = window->findChild<ui::DiagramTabBar*>();
        }

        QAction* action(const QString& text) const {
            for (QAction* a : window->findChildren<QAction*>())
                if (a->text() == text) return a;
            return nullptr;
        }

        // The first diagram's name, being typed: the field open, not finished.
        QLineEdit* typeName(const QString& name) {
            bar->startRename(0);
            wait(30);
            auto* field = bar->tabAt(0)->findChild<QLineEdit*>();
            field->selectAll();
            field->insert(name);
            return field;
        }

        QTemporaryDir dir;
        ui::MainWindow* window = nullptr;
        ui::DiagramTabBar* bar = nullptr;
    };

    std::filesystem::path pathIn(const QTemporaryDir& dir, const char* name) {
        return std::filesystem::path(dir.filePath(QString::fromLatin1(name)).toStdWString());
    }
}

// Ctrl+S with a diagram's name still being typed (a new diagram opens naming
// its tab) saved the project with the old name: the field had not finished.
TEST_F(WindowDetails, SavingTakesTheNameBeingTyped) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
        project.save(file);
        open(std::move(project));
    }
    typeName(QStringLiteral("Corte 5"));
    action(QStringLiteral("Guardar"))->trigger();
    delete window; // only one project may exist at a time
    window = nullptr;
    EXPECT_EQ(Project::load(file)->getDiagramName(0), "Corte 5");
}

// The window closed with a name being typed, and nothing else changed: it
// closed without asking, and the name was lost.
TEST_F(WindowDetails, ClosingAsksAboutTheNameBeingTyped) {
    {
        Project project("proyecto");
        project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
        project.save(pathIn(dir, "proyecto.json"));
        open(std::move(project));
    }
    typeName(QStringLiteral("Corte 5"));
    bool asked = false;
    QTimer::singleShot(100, [&asked] {
        if (QWidget* w = QApplication::activeModalWidget()) { asked = true; w->close(); } // "Cancelar"
    });
    const bool closed = window->close();
    wait(150);
    EXPECT_TRUE(asked);
    EXPECT_FALSE(closed) << "cancelled: the window stays";
}

// "TallerMatrixHarris proyecto.json" in a console gives a path relative to its
// folder. Kept like that, "Guardar" wrote in whatever folder was current later
// (the system's file dialogs can change it).
TEST_F(WindowDetails, AProjectOpenedByARelativePathIsSavedWhereItWas) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
        project.save(file);
    }
    QTemporaryDir elsewhere;
    const QString before = QDir::currentPath();
    open(Project("otro"));
    QDir::setCurrent(dir.path());
    window->openProject(QStringLiteral("proyecto.json"));
    QDir::setCurrent(elsewhere.path());
    typeName(QStringLiteral("Corte 5"));
    action(QStringLiteral("Guardar"))->trigger();
    QDir::setCurrent(before);
    EXPECT_FALSE(QFileInfo::exists(elsewhere.filePath(QStringLiteral("proyecto.json"))));
    delete window; // only one project may exist at a time
    window = nullptr;
    EXPECT_EQ(Project::load(file)->getDiagramName(0), "Corte 5");
}

// A block taken out fades for a moment. Ctrl+C meanwhile copied it with the rest.
TEST_F(WindowDetails, ACopyDuringAFadeLeavesOutTheBlockGoing) {
    Project project("proyecto");
    project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
    const auto top = project.getEditor(0).createNode(NodeAttributes("2"), 0, -1, nullptr);
    project.getEditor(0).createNode(NodeAttributes("3"), 1, -1, top);
    open(std::move(project));
    ui::DiagramScene* scene = nullptr;
    ui::NodeItem* box = nullptr;
    for (auto* s : window->findChildren<ui::DiagramScene*>())
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node()->getName() == "2") { scene = s; box = n; }
    ASSERT_TRUE(box);
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(box->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* take_out = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == QStringLiteral("Quitar bloque") || a->text() == QStringLiteral("Eliminar bloque")) take_out = a;
    ASSERT_TRUE(take_out);
    // The confirmation, accepted with its default button's text.
    QTimer accept;
    QObject::connect(&accept, &QTimer::timeout, [] {
        if (QWidget* dlg = QApplication::activeModalWidget())
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == QStringLiteral("Quitar") || b->text() == QStringLiteral("Eliminar")) { b->click(); return; }
    });
    accept.start(10);
    take_out->trigger();
    accept.stop();
    ASSERT_EQ(window->findChildren<ui::DiagramScene*>().size(), 2);
    scene->copyAt(QPointF(-1e6, -1e6)); // away from any box: the whole diagram
    const auto piece = ui::clipboard::piece();
    ASSERT_TRUE(piece);
    ASSERT_EQ(piece->getAllNodes().size(), 1u);
    EXPECT_EQ(piece->getAllNodes().front()->getName(), "1");
}

// A copy of a diagram made while its name is typed starts from that name.
TEST_F(WindowDetails, ADuplicateTakesTheNameBeingTyped) {
    open(Project("proyecto"));
    typeName(QStringLiteral("Corte 5"));
    action(QStringLiteral("Duplicar esquema"))->trigger();
    wait(30);
    ASSERT_EQ(bar->tabCount(), 2);
    for (int i : { 0, 1 }) {
        const auto* field = bar->tabAt(i)->findChild<QLineEdit*>();
        EXPECT_TRUE(field->text().startsWith(QStringLiteral("Corte 5"))) << i << ": " << field->text().toStdString();
    }
}

// Proyecto › Deshacer makes the tabs again: a name being typed went with them.
TEST_F(WindowDetails, AProjectUndoKeepsTheNameBeingTyped) {
    Project project("proyecto");
    project.addDiagram();
    project.addDiagram();
    project.getEditor(1).setName("Norte");
    project.getEditor(2).setName("Sur");
    project.removeDiagram(1); // what the undo will bring back, before "Sur"
    project.setActive(1);
    open(std::move(project));
    bar->startRename(1);
    wait(30);
    auto* field = bar->tabAt(1)->findChild<QLineEdit*>();
    field->selectAll();
    field->insert(QStringLiteral("Corte 5"));
    for (QAction* a : window->findChildren<QAction*>())
        if (a->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Z)) a->trigger();
    wait(30);
    ASSERT_EQ(bar->tabCount(), 3);
    EXPECT_EQ(bar->tabAt(1)->displayName(), QStringLiteral("Norte"));
    EXPECT_EQ(bar->tabAt(2)->displayName(), QStringLiteral("Corte 5"));
}

// A change in a diagram refreshes the names on the tabs. Coming while a name was
// typed (a box still fading out as the rename began), it put the old one back.
TEST_F(WindowDetails, AChangeInTheDiagramLeavesTheNameBeingTyped) {
    Project project("proyecto");
    project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
    open(std::move(project));
    QLineEdit* field = typeName(QStringLiteral("Corte 5"));
    action(QStringLiteral("Deshacer"))->trigger(); // Editar › Deshacer: the box goes
    wait(30);
    EXPECT_EQ(field->text().toStdString(), "Corte 5");
    ASSERT_TRUE(QMetaObject::invokeMethod(field, "editingFinished"));
    EXPECT_EQ(bar->tabAt(0)->displayName().toStdString(), "Corte 5");
}

// The joint diagram's menu says why a diagram cannot be taken out, naming it.
// A name with "<b>" was read as markup there.
TEST_F(WindowDetails, TheJointMenuShowsADiagramsNameAsItIs) {
    Project project("P");
    project.getEditor(0).setName("<b>Norte</b>");
    project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
    project.addDiagram();
    project.getEditor(1).createNode(NodeAttributes("2"), 0, -1, nullptr);
    auto& joint = project.getJointEditor();
    for (int i : { 0, 1 })
        joint.addHypergraph(const_cast<hypergraph_logic::GraphicalHypergraph&>(project.getEditor(i).getGraph()), i * 500.0);
    const auto boxes = joint.getGraph().getAllNodes();
    ASSERT_EQ(boxes.size(), 2u);
    joint.addConnection(boxes[0], boxes[1]);
    open(std::move(project));
    action(QStringLiteral("Ir al esquema conjunto"))->trigger();
    wait(50);

    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
    press.setButton(Qt::RightButton);
    press.setButtons(Qt::RightButton);
    press.setScenePos(view->scene()->sceneRect().topLeft() + QPointF(1, 1));
    press.setWidget(view->viewport());
    QCoreApplication::sendEvent(view->scene(), &press);
    wait(30);

    int with_name = 0;
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (!qobject_cast<QMenu*>(w)) continue;
        for (auto* b : w->findChildren<QToolButton*>()) {
            if (!b->toolTip().contains(QStringLiteral("Norte"))) continue;
            ++with_name;
            EXPECT_FALSE(b->toolTip().contains(QStringLiteral("<b>"))
                && Qt::mightBeRichText(b->toolTip())) << b->toolTip().toStdString();
        }
    }
    EXPECT_GT(with_name, 0);
}

// A name can hold a tab or a line break (pasted from a spreadsheet, or from a
// file). In a menu a tab starts the column of the shortcuts: the entry was cut
// in two there. And the entries of Proyecto lost the "&" of a name.
TEST_F(WindowDetails, MenuEntriesShowANameOnOneLineAsItIs) {
    Project project("P");
    auto& editor = project.getEditor(0);
    editor.setName("S & B\tn");
    editor.createNode(NodeAttributes("P\t1"), 0, -1, nullptr);
    editor.createNode(NodeAttributes("M\n2"), 0, -1, nullptr);
    const auto boxes = editor.getGraph().getAllNodes();
    editor.addEquivalence(boxes[0], boxes[1]);
    project.addDiagram();
    project.duplicateDiagram(0); // "Deshacer: duplicar esquema «S & B…»"
    project.getJointEditor().addHypergraph(
        const_cast<hypergraph_logic::GraphicalHypergraph&>(editor.getGraph()), 0.0);
    project.setActive(0);
    open(std::move(project));

    int with_ampersand = 0;
    for (QAction* a : window->findChildren<QAction*>()) {
        if (!a->text().contains(QStringLiteral("«S"))) continue;
        ++with_ampersand;
        EXPECT_TRUE(a->text().contains(QStringLiteral("S && B"))) << a->text().toStdString();
    }
    EXPECT_GT(with_ampersand, 0);
    EXPECT_FALSE(bar->tabAt(0)->findChild<QLabel*>(QStringLiteral("tabName"))->text().contains(QLatin1Char('\t')));

    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    int equivalence = 0, diagram = 0;
    for (const char* tab : { "regular", "joint" }) {
        if (tab == std::string("joint")) action(QStringLiteral("Ir al esquema conjunto"))->trigger();
        wait(50);
        ui::NodeItem* box = nullptr;
        for (QGraphicsItem* item : view->scene()->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(item)) box = n;
        ASSERT_TRUE(box);
        QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
        right_click.setScenePos(box->sceneBoundingRect().center());
        QCoreApplication::sendEvent(view->scene(), &right_click);
        wait(30);
        for (QWidget* w : QApplication::topLevelWidgets()) {
            auto* menu = qobject_cast<QMenu*>(w);
            if (!menu) continue;
            for (QAction* a : menu->findChildren<QAction*>()) {
                if (a->text().contains(QStringLiteral("quivalencia"))) ++equivalence;
                if (a->text().contains(QStringLiteral("«S"))) ++diagram;
                EXPECT_FALSE(a->text().contains(QLatin1Char('\t')) || a->text().contains(QLatin1Char('\n')))
                    << tab << ": " << a->text().toStdString();
            }
            menu->close();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    EXPECT_GE(equivalence, 2);
    EXPECT_GE(diagram, 2);
}

// A dialog opening in the middle of a drag (the Gurobi notice comes by itself)
// takes the release: the panel, or the drawing, then followed the mouse with no
// button held.
TEST_F(WindowDetails, ADragEndsWhenItsReleaseIsLost) {
    Project project("proyecto");
    project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
    open(std::move(project));
    auto mouse = [](QWidget* w, QEvent::Type type, const QPoint& at, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent e(type, at, w->mapToGlobal(at), button, held, Qt::NoModifier);
        QCoreApplication::sendEvent(w, &e);
    };
    auto* panel = window->findChild<ui::FloatingPanel*>();
    ASSERT_TRUE(panel);
    mouse(panel, QEvent::MouseButtonPress, { 8, 15 }, Qt::LeftButton, Qt::LeftButton);
    mouse(panel, QEvent::MouseMove, { -92, 55 }, Qt::NoButton, Qt::LeftButton);
    const QPoint dragged = panel->pos();
    mouse(panel, QEvent::MouseMove, { -92, 55 }, Qt::NoButton, Qt::NoButton); // the release went elsewhere
    EXPECT_EQ(panel->pos(), dragged);

    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    for (int i = 0; i < 12; ++i) view->zoomIn(); // there is somewhere to pan to
    view->centerOn(view->scene()->sceneRect().center());
    QPoint empty(-1, -1);
    for (int x = 5; x < view->viewport()->width() && empty.x() < 0; x += 20)
        for (int y = 5; y < view->viewport()->height() && empty.x() < 0; y += 20)
            if (!view->itemAt(x, y)) empty = { x, y };
    ASSERT_GE(empty.x(), 0);
    mouse(view->viewport(), QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
    const QPointF before = view->mapToScene(0, 0);
    mouse(view->viewport(), QEvent::MouseMove, empty + QPoint(15, 10), Qt::NoButton, Qt::NoButton);
    EXPECT_EQ(view->mapToScene(0, 0), before);
}

// Leaving the full screen gives back the window as it was.
TEST_F(WindowDetails, LeavingTheFullScreenGivesTheWindowBack) {
    open(Project("proyecto"));
    const QSize size = window->size();
    QAction* full = action(QStringLiteral("Pantalla completa"));
    ASSERT_TRUE(full);
    full->trigger();
    wait(30);
    EXPECT_TRUE(window->isFullScreen());
    full->trigger();
    wait(30);
    EXPECT_FALSE(window->isFullScreen() || window->isMaximized());
    EXPECT_EQ(window->size(), size);

    window->showMaximized();
    wait(30);
    full->trigger();
    wait(30);
    full->trigger();
    wait(30);
    EXPECT_TRUE(window->isMaximized());
}

// A change of language makes the window again: it keeps what was chosen in the
// menus. The mode of "Minimizar cruces" went back to the fast one, and a hidden
// status bar came back.
TEST_F(WindowDetails, AChangeOfLanguageKeepsTheChoicesOfTheMenus) {
    open(Project("proyecto"));
    action(QStringLiteral("Modo lento"))->trigger();
    action(QStringLiteral("Barra de estado"))->trigger();
    ASSERT_FALSE(window->statusBar()->isVisible());
    window->setAttribute(Qt::WA_DeleteOnClose);
    ui::MainWindow* next = nullptr;
    QObject::connect(window, &ui::MainWindow::replaced, [&next](ui::MainWindow* w) { next = w; });
    window->switchLanguage(ui::i18n::Language::English);
    ASSERT_TRUE(next);
    window = next;
    EXPECT_TRUE(action(Tr::tr("Modo lento"))->isChecked());
    EXPECT_FALSE(action(Tr::tr("Modo rápido"))->isChecked());
    EXPECT_FALSE(action(Tr::tr("Barra de estado"))->isChecked());
    EXPECT_FALSE(window->statusBar()->isVisible());
    window->setAttribute(Qt::WA_DeleteOnClose, false); // TearDown deletes it
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ui::i18n::apply(ui::i18n::Language::Spanish);
}

// With larger system text (Windows' "Tamaño del texto"), the box dialogs cut
// the names of the shapes ("Rectáng…") and, in a fusion, the size in the middle
// of a letter.
TEST_F(WindowDetails, LargerTextFitsInTheBoxDialogs) {
    // (The offscreen platform's own font is much wider than Windows'.)
    const QFont usual = QApplication::font();
    QFont large = usual;
    large.setPointSizeF(usual.pointSizeF() * 1.4);
    QApplication::setFont(large);
    {
        const app_logic::ProjectSettings settings;
        NodeAttributes a("Pozo"), b("Muro");
        b.shape = hypergraph_logic::NodeShape::Circle;
        ui::FuseNodesDialog dialog(a, b, {}, nullptr, &settings);
        dialog.show();
        wait(30);
        int chips = 0;
        for (QLabel* l : dialog.findChildren<QLabel*>(QStringLiteral("chipText"))) {
            ++chips;
            EXPECT_LE(l->fontMetrics().horizontalAdvance(l->text()), l->width() + 1) << l->text().toStdString();
        }
        EXPECT_GE(chips, 14);
        auto* shapes = dialog.findChild<QListWidget*>(QStringLiteral("shapeList"));
        ASSERT_TRUE(shapes);
        for (int i = 0; i < shapes->count(); ++i) {
            const QRect tile = shapes->visualItemRect(shapes->item(i));
            EXPECT_LE(shapes->fontMetrics().horizontalAdvance(shapes->item(i)->text()) + 8, tile.width())
                << shapes->item(i)->text().toStdString();
            EXPECT_TRUE(shapes->viewport()->rect().contains(tile)) << i;
        }
    }
    QApplication::setFont(usual);
}

namespace {
    std::string readAll(const std::filesystem::path& file) {
        std::ifstream in(file, std::ios::binary);
        return { std::istreambuf_iterator<char>(in), {} };
    }
    void writeAll(const std::filesystem::path& file, const std::string& text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    }

    // Presses the button with this text in the next dialog to appear. `asked`
    // tells whether one did.
    void answerNextDialog(const QString& button, bool& asked) {
        asked = false;
        QTimer::singleShot(100, [button, &asked] {
            QWidget* dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            asked = true;
            for (auto* b : dialog->findChildren<QPushButton*>())
                if (b->text() == button) { b->click(); return; }
            ADD_FAILURE() << "no button " << button.toStdString();
            dialog->close();
        });
    }
}

// The project's file changed since it was opened (another window, another
// computer sharing the folder): "Guardar" wrote over it without a word, and
// what the other had saved was lost.
TEST_F(WindowDetails, SavingOverAFileChangedElsewhereAsksFirst) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
        project.save(file);
        open(std::move(project));
    }
    std::string other = readAll(file);
    const auto at = other.find("Esquema nuevo");
    ASSERT_NE(at, std::string::npos);
    other.replace(at, 13, "De otra ventana");
    writeAll(file, other);

    typeName(QStringLiteral("Corte 5"));
    bool asked = false;
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    action(QStringLiteral("Guardar"))->trigger();
    wait(150);
    EXPECT_TRUE(asked);
    EXPECT_TRUE(readAll(file) == other) << "cancelled: the other's work stays";
    EXPECT_TRUE(window->isWindowModified() || window->windowTitle().contains(QLatin1Char('*')));

    answerNextDialog(QStringLiteral("Sustituirlo"), asked);
    action(QStringLiteral("Guardar"))->trigger();
    wait(150);
    EXPECT_TRUE(asked);
    EXPECT_NE(readAll(file).find("Corte 5"), std::string::npos);

    // From then on the file is this window's again.
    typeName(QStringLiteral("Corte 6"));
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    action(QStringLiteral("Guardar"))->trigger();
    wait(150);
    EXPECT_FALSE(asked);
    EXPECT_NE(readAll(file).find("Corte 6"), std::string::npos);
}

// The same when saving on the way out: with "Cancelar" the window stays.
TEST_F(WindowDetails, ClosingOverAFileChangedElsewhereAsksFirst) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.save(file);
    }
    open(std::move(*Project::load(file)));
    const std::string other = readAll(file) + "\n \n";
    writeAll(file, other);
    typeName(QStringLiteral("Corte 5"));

    bool to_save = false, asked = false;
    QTimer::singleShot(250, [&asked] {
        if (QWidget* dialog = QApplication::activeModalWidget()) { asked = true; dialog->close(); } // "Cancelar"
    });
    answerNextDialog(QStringLiteral("Guardar"), to_save);
    const bool closed = window->close();
    wait(300);
    EXPECT_TRUE(to_save);
    EXPECT_TRUE(asked);
    EXPECT_FALSE(closed);
    EXPECT_TRUE(readAll(file) == other);
}

// Windows logging off or restarting (an update, overnight) ended the app
// without a word, and the unsaved changes were lost.
TEST_F(WindowDetails, TheEndOfTheSessionAsksAboutUnsavedChanges) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.save(file);
    }
    open(std::move(*Project::load(file)));
    bool asked = false;
    EXPECT_TRUE(window->mayEndSession()) << "nothing to lose, nothing to ask";

    typeName(QStringLiteral("Corte 5"));
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    EXPECT_FALSE(window->mayEndSession());
    wait(150);
    EXPECT_TRUE(asked);

    // With a dialog open over the changes the session waits, and nothing is
    // asked on top of it.
    {
        QDialog dialog(window);
        dialog.setModal(true);
        bool may_end = true;
        QTimer::singleShot(0, &dialog, [&] {
            may_end = window->mayEndSession();
            dialog.accept();
        });
        dialog.exec();
        EXPECT_FALSE(may_end);
    }

    answerNextDialog(QStringLiteral("Guardar"), asked);
    EXPECT_TRUE(window->mayEndSession());
    wait(150);
    EXPECT_TRUE(asked);
    EXPECT_NE(readAll(file).find("Corte 5"), std::string::npos);
}

// "No guardar" answers for the close that the end of the session brings, but
// not for changes made after it (the user, or another program, kept it going).
TEST_F(WindowDetails, TheEndOfTheSessionAsksOnlyOnce) {
    open(Project("proyecto"));
    bool asked = false;
    typeName(QStringLiteral("Corte 5"));
    answerNextDialog(QStringLiteral("No guardar"), asked);
    EXPECT_TRUE(window->mayEndSession());
    wait(150);
    ASSERT_TRUE(asked);

    typeName(QStringLiteral("Corte 6"));
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    EXPECT_FALSE(window->close());
    wait(150);
    EXPECT_TRUE(asked);

    answerNextDialog(QStringLiteral("No guardar"), asked);
    EXPECT_TRUE(window->mayEndSession());
    wait(150);
    ASSERT_TRUE(asked);
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    EXPECT_TRUE(window->close());
    wait(150);
    EXPECT_FALSE(asked);
}

// A file written again with the same content (a shared folder being
// synchronised), with other line endings, or gone: nothing would be lost, so
// nothing is asked.
TEST_F(WindowDetails, SavingAsksNothingWhenNothingWouldBeLost) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.save(file);
        open(std::move(project));
    }
    std::string text = readAll(file);
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    writeAll(file, text);
    typeName(QStringLiteral("Corte 5"));
    bool asked = false;
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    action(QStringLiteral("Guardar"))->trigger();
    wait(150);
    EXPECT_FALSE(asked);

    std::filesystem::remove(file);
    typeName(QStringLiteral("Corte 6"));
    answerNextDialog(QStringLiteral("Cancelar"), asked);
    action(QStringLiteral("Guardar"))->trigger();
    wait(150);
    EXPECT_FALSE(asked);
    EXPECT_NE(readAll(file).find("Corte 6"), std::string::npos);
}

// The tour gives the user's project back from its file. With the file gone by
// then, an empty project came in its place without a word.
TEST_F(WindowDetails, TheTourSaysWhenItCannotGiveTheProjectBack) {
    const auto file = pathIn(dir, "proyecto.json");
    {
        Project project("proyecto");
        project.save(file);
        open(std::move(project));
    }
    for (const bool gone : { false, true }) {
        action(QStringLiteral("Tutorial de introducción"))->trigger();
        wait(50);
        auto* tour = window->findChild<ui::tutorial::TutorialOverlay*>();
        ASSERT_TRUE(tour);
        if (gone) std::filesystem::remove(file);
        QString said;
        QTimer::singleShot(200, [&said] {
            QWidget* dialog = QApplication::activeModalWidget();
            if (!dialog) return;
            for (auto* label : dialog->findChildren<QLabel*>()) said += label->text() + QLatin1Char('\n');
            dialog->close();
        });
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(tour, &escape);
        wait(300);
        EXPECT_EQ(said.contains(QStringLiteral("proyecto.json")), gone) << said.toStdString();
    }
}

// A message is at most 440 px wide. In a dialog made wider by its contents or
// its buttons, its height was counted as if it took the whole width: a line
// short, which came out of whatever the dialog showed (the link of the Gurobi
// notice was cut in half with larger system text, in English).
TEST_F(WindowDetails, AWideDialogKeepsRoomForItsMessage) {
    for (int words = 4; words < 60; words += 3) {
        ui::StyledDialog dialog(ui::StyledDialog::Badge::Info, QStringLiteral("Aviso ").repeated(words / 3));
        dialog.setMessage(QStringLiteral("palabra ").repeated(words));
        auto* link = new QPushButton(QStringLiteral("Ver más"));
        link->setMinimumWidth(640);
        link->setStyleSheet(QStringLiteral("QPushButton { padding: 10px 14px; }"));
        dialog.setBody(link);
        dialog.addButton(QStringLiteral("Entendido"), 0, ui::StyledDialog::ButtonStyle::Primary, true, true);
        dialog.show();
        for (auto* label : dialog.findChildren<QLabel*>())
            EXPECT_GE(label->height(), label->heightForWidth(label->width())) << words << " " << label->objectName().toStdString();
        for (auto* button : dialog.findChildren<QPushButton*>())
            EXPECT_GE(button->height(), button->sizeHint().height()) << words;
    }
}

// The name at the top of a box's menu was shortened with the letters it would
// have had without its style, smaller: a long one was cut with no "…".
TEST_F(WindowDetails, AMenuHeaderShowsWhereItsNameIsCut) {
    for (const QChar letter : { u'W', u'n', u'i' }) {
        QMenu* menu = ui::style::createMenu();
        ui::style::addMenuHeader(menu, QPixmap(), ui::style::shownName(QString(200, letter)), QStringLiteral("Sin conexiones"));
        menu->popup(QPoint(0, 0));
        wait(20);
        auto* title = menu->findChild<QLabel*>(QStringLiteral("menuTitle"));
        ASSERT_TRUE(title);
        EXPECT_LE(title->fontMetrics().horizontalAdvance(title->text()), title->contentsRect().width());
        EXPECT_TRUE(title->text().endsWith(QChar(0x2026)));
        menu->close();
        delete menu;
    }
}

// The same for the names of the tabs (the active one's letters are bolder)
// and of the joint diagram's list of diagrams.
TEST_F(WindowDetails, TabsAndTheListOfDiagramsShowWhereANameIsCut) {
    Project project("P");
    project.addDiagram();
    for (int i : { 0, 1 }) {
        project.getEditor(i).setName(std::string(200, i ? 'n' : 'W'));
        project.getEditor(i).createNode(NodeAttributes("1"), 0, -1, nullptr);
    }
    open(std::move(project));
    auto whole = [](const QLabel* label) {
        EXPECT_LE(label->fontMetrics().horizontalAdvance(label->text()), label->contentsRect().width())
            << label->objectName().toStdString();
        EXPECT_TRUE(label->text().endsWith(QChar(0x2026)));
    };
    for (int round = 0; round < 2; ++round) {
        for (int i : { 0, 1 }) whole(bar->tabAt(i)->findChild<QLabel*>(QStringLiteral("tabName")));
        action(round ? QStringLiteral("Ir al esquema conjunto") : QStringLiteral("Esquema siguiente"))->trigger();
        wait(50);
    }
    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
    press.setButton(Qt::RightButton);
    press.setButtons(Qt::RightButton);
    press.setScenePos(view->scene()->sceneRect().topLeft() + QPointF(1, 1));
    press.setWidget(view->viewport());
    QCoreApplication::sendEvent(view->scene(), &press);
    wait(30);
    int listed = 0;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (qobject_cast<QMenu*>(w))
            for (auto* name : w->findChildren<QLabel*>(QStringLiteral("diagramName"))) { whole(name); ++listed; }
    EXPECT_EQ(listed, 2);
}

// On a Windows in dark mode the drawing area took the system's dark
// background, with the connections' black lines on it.
TEST_F(WindowDetails, TheDrawingAreaIsLightInDarkMode) {
    const QPalette before = QApplication::palette();
    QPalette dark(QColor(0x20, 0x20, 0x20));
    dark.setColor(QPalette::Base, QColor(0x2D, 0x2D, 0x2D));
    dark.setColor(QPalette::Text, Qt::white);
    QApplication::setPalette(dark);
    {
        Project project("P");
        project.getEditor(0).createNode(NodeAttributes("1"), 0, -1, nullptr);
        open(std::move(project));
    }
    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    const QImage shown = view->viewport()->grab().toImage();
    EXPECT_EQ(shown.pixelColor(5, shown.height() - 5), QColor(Qt::white));
    QApplication::setPalette(before);
}

// A path Windows takes (up to 259 characters) is one the project can be saved
// to: the file it is written to first had a longer name, past the limit.
TEST_F(WindowDetails, AProjectIsSavedToTheLongestPath) {
    std::filesystem::path folder = std::filesystem::path(dir.path().toStdWString());
    folder.make_preferred();
    while (folder.wstring().size() < 150) folder /= L"Excavaciones de la ladera norte";
    std::filesystem::create_directories(folder);
    for (const std::size_t length : { 200u, 240u, 255u, 259u }) {
        const std::wstring name(length - folder.wstring().size() - 1 - 5, L'p');
        const auto file = folder / (name + L".json");
        ASSERT_EQ(file.wstring().size(), length);
        Project project("proyecto");
        EXPECT_NO_THROW(project.save(file)) << length;
        EXPECT_TRUE(std::filesystem::exists(file)) << length;
        // Nothing else is left in the folder.
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
        EXPECT_TRUE(std::filesystem::is_empty(folder)) << length;
    }
}

// Two recent projects with the same name, from two folders, looked the same in
// "Abrir reciente"; and one opened with its path typed in other case (a
// console) was listed twice.
TEST_F(WindowDetails, RecentProjectsWithTheSameNameAreToldApart) {
    const std::filesystem::path root(dir.path().toStdWString());
    QStringList paths;
    for (const wchar_t* folder : { L"Corte Norte", L"Corte Sur" }) {
        std::filesystem::create_directories(root / folder);
        Project project("matriz");
        project.save(root / folder / L"matriz.json");
        paths << QString::fromStdWString((root / folder / L"matriz.json").wstring());
    }
    { Project other("otra"); other.save(root / L"otra.json"); }
    paths << QString::fromStdWString((root / L"otra.json").wstring());
    open(Project("P"));
    for (const QString& path : paths) window->openProject(path);
#ifdef Q_OS_WIN
    window->openProject(paths[1].toUpper());
#endif
    QMenu* recent = nullptr;
    for (auto* menu : window->findChildren<QMenu*>())
        if (menu->title() == QStringLiteral("Abrir reciente")) recent = menu;
    ASSERT_TRUE(recent);
    emit recent->aboutToShow();
    QStringList names;
    for (QAction* a : recent->actions())
        if (!a->isSeparator() && !a->toolTip().isEmpty() && a->text().contains(QStringLiteral("   "))) names << a->text().mid(4);
    ASSERT_EQ(names.size(), 3) << names.join('|').toStdString();
    EXPECT_NE(names[0].toLower(), names[2].toLower());
    EXPECT_TRUE(names[2].contains(QStringLiteral("Corte Norte"))) << names[2].toStdString();
    EXPECT_EQ(names[1], QStringLiteral("otra")) << "only where needed";
}

// With the keyboard: Tab to "Cancelar" and Enter ran the default button, not
// the one with the focus ("Eliminar", in "¿Eliminar este bloque?").
TEST_F(WindowDetails, EnterPressesTheButtonWithTheFocus) {
    auto check = [](const char* name, QDialog& dialog) {
        dialog.show();
        wait(20);
        QStringList order;
        QStringList pressed;
        for (auto* b : dialog.findChildren<QPushButton*>()) {
            if (!b->isVisible() || !b->isEnabled() || b->focusPolicy() == Qt::NoFocus) continue;
            order << b->text();
            QObject::connect(b, &QPushButton::clicked, &dialog, [&pressed, b] { pressed << b->text(); });
        }
        ASSERT_GE(order.size(), 2) << name;
        for (auto* b : dialog.findChildren<QPushButton*>()) {
            if (!order.contains(b->text()) || b->menu() || !b->isVisible()) continue;
            // Only what closes the dialog: the others open menus or pickers.
            if (!QStringList{ "Cancelar", "Eliminar", "Crear", "Aceptar", "Fusionar" }.contains(b->text())) continue;
            pressed.clear();
            b->setFocus(Qt::TabFocusReason);
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
            QCoreApplication::sendEvent(b, &enter);
            wait(5);
            EXPECT_EQ(pressed.join(',').toStdString(), b->text().toStdString()) << name;
            dialog.show();
            wait(5);
        }
        dialog.close();
    };
    {
        ui::StyledDialog dialog(ui::StyledDialog::Badge::Warning, QStringLiteral("¿Eliminar este bloque?"));
        dialog.addButton(QStringLiteral("Cancelar"), 0, ui::StyledDialog::ButtonStyle::Secondary, false, true);
        dialog.addButton(QStringLiteral("Eliminar"), 1, ui::StyledDialog::ButtonStyle::Danger, true);
        check("confirm", dialog);
    }
    app_logic::ProjectSettings settings;
    {
        ui::NodeDialog dialog(ui::NodeDialog::Mode::Create, NodeAttributes("1"), {}, nullptr, &settings);
        check("node", dialog);
    }
    {
        ui::FuseNodesDialog dialog(NodeAttributes("1"), NodeAttributes("2"), {}, nullptr, &settings);
        check("fuse", dialog);
    }
    {
        ui::ProjectSettingsDialog dialog(settings, settings, {}, nullptr);
        check("settings", dialog);
    }
}

// Nothing showed which button Tab had reached.
TEST_F(WindowDetails, TheButtonTheKeyboardIsOnIsRinged) {
    ui::style::ringKeyboardFocus();
    ui::StyledDialog dialog(ui::StyledDialog::Badge::Warning, QStringLiteral("¿Eliminar este bloque?"));
    auto* cancel = dialog.addButton(QStringLiteral("Cancelar"), 0, ui::StyledDialog::ButtonStyle::Secondary, false, true);
    auto* remove = dialog.addButton(QStringLiteral("Eliminar"), 1, ui::StyledDialog::ButtonStyle::Danger, true);
    dialog.show();
    dialog.activateWindow();
    wait(30);
    auto ring = [&dialog] { return dialog.findChild<QWidget*>(QStringLiteral("focusRing")); };
    EXPECT_FALSE(ring()) << "a dialog opens as always";
    auto tab = [&dialog] {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
        QCoreApplication::sendEvent(dialog.focusWidget(), &key);
    };
    ASSERT_EQ(dialog.focusWidget(), remove);
    tab();
    ASSERT_EQ(dialog.focusWidget(), cancel);
    ASSERT_TRUE(ring());
    EXPECT_EQ(ring()->geometry(), cancel->geometry());
    tab();
    ASSERT_TRUE(ring());
    EXPECT_EQ(ring()->geometry(), remove->geometry());
    cancel->setFocus(Qt::MouseFocusReason);
    EXPECT_FALSE(ring());
}
