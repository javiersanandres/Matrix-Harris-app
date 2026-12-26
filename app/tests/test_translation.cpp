#include <gtest/gtest.h>

#include "DiagramScene.h"
#include "DiagramTabBar.h"
#include "DiagramTabWidget.h"
#include "GurobiNotice.h"
#include "MainWindow.h"
#include "MinimizingProgressDialog.h"
#include "NodeDialogs.h"
#include "NodeItem.h"
#include "OptionsHelp.h"
#include "Project.h"
#include "Text.h"
#include "Translation.h"
#include "Tutorial.h"
#include "ViewOverlays.h"

#include <QAction>
#include <QDialog>
#include <QElapsedTimer>
#include <QGraphicsSceneContextMenuEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <thread>
#include <QApplication>
#include <QFile>
#include <QSet>
#include <QFileInfo>
#include <QDir>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QLocale>
#include <QMenuBar>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QXmlStreamReader>

using app_logic::Project;
using ui::i18n::Language;

namespace {

    void ensureApplication() {
        if (QCoreApplication::instance()) return;
        static int argc = 1;
        static char name[] = "app_logic_tests";
        static char* argv[] = { name, nullptr };
        qputenv("QT_QPA_PLATFORM", "offscreen");
        static QApplication app(argc, argv);
    }

    // English for the test's span, Spanish again afterwards (the other tests
    // expect the texts as written).
    struct InEnglish {
        InEnglish() { ui::i18n::apply(Language::English); }
        ~InEnglish() { ui::i18n::apply(Language::Spanish); }
    };

    struct Message {
        QString source;
        QString translation;
        bool finished = false;
    };

    std::vector<Message> messages() {
        QFile file(QStringLiteral(TRANSLATIONS_TS));
        if (!file.open(QIODevice::ReadOnly)) return {};
        std::vector<Message> out;
        QXmlStreamReader xml(&file);
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement() && xml.name() == QLatin1String("message")) out.emplace_back();
            else if (xml.isStartElement() && xml.name() == QLatin1String("source")) out.back().source = xml.readElementText();
            else if (xml.isStartElement() && xml.name() == QLatin1String("translation")) {
                const QString type = xml.attributes().value(QLatin1String("type")).toString();
                out.back().translation = xml.readElementText();
                out.back().finished = type.isEmpty() && !out.back().translation.isEmpty();
            }
        }
        return out;
    }

    QStringList sorted(QStringList list) { list.sort(); return list; }

    // The windows a test opened, and their projects, gone (there is only
    // one project at a time).
    void closeWindows() {
        // Gathered first: a window takes its menus (top-level widgets too) with it.
        QList<QPointer<ui::MainWindow>> windows;
        for (QWidget* w : QApplication::topLevelWidgets())
            if (auto* window = qobject_cast<ui::MainWindow*>(w)) windows << window;
        for (const auto& window : windows) delete window.data(); // closing would ask to save
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    QStringList matches(const QString& text, const QString& pattern) {
        QStringList out;
        for (const auto& m : QRegularExpression(pattern).globalMatch(text)) out << m.captured(0);
        return sorted(out);
    }

    QAction* menuNamed(QMainWindow& window, const QString& title) {
        for (QAction* a : window.menuBar()->actions())
            if (a->text() == title) return a;
        return nullptr;
    }

} // namespace

// Every text has its English, which keeps the source's %1, %2… and HTML tags
// (after adding texts: update_translations, then fill in the new ones).
TEST(Translation, EveryTextIsTranslated) {
    const std::vector<Message> all = messages();
    ASSERT_GT(all.size(), 500u);
    for (const Message& m : all) {
        EXPECT_TRUE(m.finished) << "Untranslated: " << m.source.toStdString();
        if (!m.finished) continue;
        EXPECT_EQ(matches(m.source, QStringLiteral("%\\d")), matches(m.translation, QStringLiteral("%\\d")))
            << m.source.toStdString();
        EXPECT_EQ(matches(m.source, QStringLiteral("</?\\w+")), matches(m.translation, QStringLiteral("</?\\w+")))
            << m.source.toStdString();
    }
}

// Every text the code asks to translate is in the translation file (a text
// added without running update_translations would show in Spanish).
TEST(Translation, EveryTextInTheCodeIsInTheFile) {
    QSet<QString> known;
    for (const Message& m : messages()) known.insert(m.source);
    ASSERT_GT(known.size(), 500);

    QDir app = QFileInfo(QStringLiteral(TRANSLATIONS_TS)).dir();
    ASSERT_TRUE(app.cdUp());
    QDir root = app;
    ASSERT_TRUE(root.cdUp());
    const QStringList folders = {
        app.filePath(QStringLiteral("ui/src")), app.filePath(QStringLiteral("ui/include")),
        app.filePath(QStringLiteral("editors/src")), app.filePath(QStringLiteral("editors/include")),
        app.path(), root.filePath(QStringLiteral("hypergraph_logic/src")),
        root.filePath(QStringLiteral("hypergraph_logic/include")) };
    const QRegularExpression call(QStringLiteral(
        R"re(\b(?:Tr|LogicText)::tr\(\s*((?:"(?:[^"\\\n]|\\.)*"\s*)+)[,)])re"));
    const QRegularExpression piece(QStringLiteral(R"re("((?:[^"\\\n]|\\.)*)")re"));
    const QRegularExpression comment(QStringLiteral(R"re(^\s*//.*$)re"), QRegularExpression::MultilineOption);
    int found = 0;
    for (const QString& folder : folders) {
        for (const QFileInfo& info : QDir(folder).entryInfoList({ QStringLiteral("*.cpp"), QStringLiteral("*.h") }, QDir::Files)) {
            QFile file(info.filePath());
            ASSERT_TRUE(file.open(QIODevice::ReadOnly)) << info.filePath().toStdString();
            QString code = QString::fromUtf8(file.readAll());
            code.remove(comment);
            for (const auto& m : call.globalMatch(code)) {
                QString text;
                for (const auto& p : piece.globalMatch(m.captured(1))) text += p.captured(1);
                text.replace(QStringLiteral("\\n"), QStringLiteral("\n"))
                    .replace(QStringLiteral("\\\""), QStringLiteral("\""))
                    .replace(QStringLiteral("\\t"), QStringLiteral("\t"))
                    .replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
                ++found;
                EXPECT_TRUE(known.contains(text)) << info.fileName().toStdString() << ": " << text.toStdString();
            }
        }
    }
    EXPECT_GT(found, 500);
}

// A name longer than a text field's usual limit (32,767 characters; only a
// file can bring one) stays whole: the box's dialog gives it back as it was,
// and finishing a diagram's rename without changing it renames nothing.
TEST(Translation, VeryLongNamesAreNotCutByTheirFields) {
    ensureApplication();
    const std::string name(40000, 'W');
    ui::NodeDialog dlg(ui::NodeDialog::Mode::Edit, hypergraph_logic::NodeAttributes(name), {}, nullptr, nullptr);
    EXPECT_EQ(dlg.attributes().name.size(), name.size());

    QGraphicsScene scene;
    ui::DiagramTabWidget tab(&scene, QString::fromStdString(name), false);
    int renames = 0;
    QObject::connect(&tab, &ui::DiagramTabWidget::renamed, [&renames](const QString&) { ++renames; });
    tab.show();
    tab.startRename();
    auto* edit = tab.findChild<QLineEdit*>(QStringLiteral("tabNameEdit"));
    ASSERT_TRUE(edit);
    EXPECT_EQ(edit->text().size(), static_cast<qsizetype>(name.size()));
    emit edit->editingFinished();
    EXPECT_EQ(renames, 0);
}

// Spanish for Spanish and the languages close to it, English for the rest.
TEST(Translation, FirstLanguageFollowsTheSystem) {
    for (auto l : { QLocale::Spanish, QLocale::Catalan, QLocale::Galician, QLocale::Basque,
                    QLocale::Portuguese, QLocale::Italian })
        EXPECT_EQ(ui::i18n::defaultFor(QLocale(l)), Language::Spanish) << QLocale::languageToString(l).toStdString();
    for (auto l : { QLocale::English, QLocale::German, QLocale::French, QLocale::Chinese, QLocale::Japanese })
        EXPECT_EQ(ui::i18n::defaultFor(QLocale(l)), Language::English) << QLocale::languageToString(l).toStdString();
}

// The choice is saved, and read back before the system's default.
TEST(Translation, TheChoiceIsSaved) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings settings(dir.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
    ui::i18n::save(settings, Language::English);
    EXPECT_EQ(ui::i18n::saved(settings), Language::English);
    ui::i18n::save(settings, Language::Spanish);
    EXPECT_EQ(ui::i18n::saved(settings), Language::Spanish);
}

// In English the interface's, the logic's and Qt's texts change; back in
// Spanish they are as written.
TEST(Translation, ApplyingALanguageChangesEveryText) {
    ensureApplication();
    {
        InEnglish english;
        EXPECT_EQ(Tr::tr("Nuevo proyecto"), QStringLiteral("New Project"));
        EXPECT_EQ(hypergraph_logic::text(LogicText::tr("Esquema nuevo")), "New diagram");
        EXPECT_EQ(hypergraph_logic::text(LogicText::tr("eliminar «%1»"), "A"), "delete “A”");
        // The undo labels are built when shown, so they follow the language.
        Project project("P");
        project.addDiagram();
        EXPECT_EQ(project.projectUndoLabel(), "add “New diagram”");
    }
    EXPECT_EQ(Tr::tr("Nuevo proyecto"), QStringLiteral("Nuevo proyecto"));
    EXPECT_EQ(hypergraph_logic::text(LogicText::tr("Esquema nuevo")), "Esquema nuevo");
}

// The help still finds the topic of an entry by its text in English.
TEST(Translation, MenuEntriesFindTheirHelpInEnglish) {
    ensureApplication();
    InEnglish english;
    EXPECT_EQ(ui::help::topicForMenuEntry(QStringLiteral("Merge")), QStringLiteral("fuse"));
    EXPECT_EQ(ui::help::topicForMenuEntry(QStringLiteral("Place “2” Below")), QStringLiteral("addChildConnection"));
    EXPECT_EQ(ui::help::topicForMenuEntry(QStringLiteral("Move Diagram “Diagram 1”")), QStringLiteral("moveDiagram"));
    EXPECT_EQ(ui::help::topicForMenuEntry(QStringLiteral("Set Equivalence Between…")), QStringLiteral("addEquivalence"));
}

// A picture without an English version is the Spanish one.
TEST(Translation, PicturesFallBackToSpanish) {
    ensureApplication();
    const QString path = QStringLiteral("information/fuse/01.png");
    EXPECT_EQ(ui::i18n::picture(path), QStringLiteral(":/es/information/fuse/01.png"));
    InEnglish english;
    const QString shown = ui::i18n::picture(path);
    EXPECT_TRUE(QFile::exists(shown)) << shown.toStdString();
}

// Changing the language hands the project, history included, to a new window
// whose menus are in the new language.
TEST(Translation, SwitchingKeepsTheProject) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

    Project project("P");
    project.getEditor(0).setName("A");
    project.addDiagram();
    project.getEditor(1).setName("B");
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<ui::MainWindow> old = window;
    ui::MainWindow* next = nullptr;
    QObject::connect(window, &ui::MainWindow::replaced, [&next](ui::MainWindow* w) { next = w; });
    ASSERT_TRUE(menuNamed(*window, QStringLiteral("Archivo")));

    window->switchLanguage(Language::English);
    ASSERT_TRUE(next);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(old.isNull()); // closed and gone
    EXPECT_EQ(ui::i18n::language(), Language::English);
    EXPECT_TRUE(menuNamed(*next, QStringLiteral("File")));
    auto* bar = next->findChild<ui::DiagramTabBar*>();
    ASSERT_TRUE(bar);
    EXPECT_EQ(bar->tabCount(), 2);
    // The project's history came along: adding B can be undone.
    bool found = false;
    for (QAction* a : next->findChildren<QAction*>())
        if (a->text() == QStringLiteral("Undo: add “B”")) found = true;
    EXPECT_TRUE(found);
    QSettings saved;
    EXPECT_EQ(ui::i18n::saved(saved), Language::English);

    next->switchLanguage(Language::Spanish);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_EQ(ui::i18n::language(), Language::Spanish);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Switching, a diagram still called by the default name takes the new
// language's, whatever it holds and outside its history; a name the user gave
// stays.
TEST(Translation, DefaultDiagramNamesFollowTheLanguage) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

    Project project("P");
    project.getEditor(0).setName("Esquema nuevo");
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.addDiagram(); // "Esquema nuevo", empty
    project.addDiagram();
    project.getEditor(2).setName("Mi esquema");
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    ui::MainWindow* next = nullptr;
    QObject::connect(window, &ui::MainWindow::replaced, [&next](ui::MainWindow* w) { next = w; });
    window->switchLanguage(Language::English);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_TRUE(next);
    auto* bar = next->findChild<ui::DiagramTabBar*>();
    ASSERT_TRUE(bar);
    EXPECT_EQ(bar->tabAt(0)->displayName(), QStringLiteral("New diagram"));
    EXPECT_EQ(bar->tabAt(1)->displayName(), QStringLiteral("New diagram"));
    EXPECT_EQ(bar->tabAt(2)->displayName(), QStringLiteral("Mi esquema"));

    next->switchLanguage(Language::Spanish);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A click on an empty diagram's miniature selects the tab; on one with
// something to pan, it is the miniature's.
TEST(Translation, ClickingAnEmptyMiniatureSelectsTheTab) {
    ensureApplication();
    QGraphicsScene scene;
    ui::DiagramTabWidget tab(&scene, QStringLiteral("A"), false);
    tab.show();
    int clicks = 0;
    QObject::connect(&tab, &ui::DiagramTabWidget::clicked, [&clicks] { ++clicks; });
    auto* view = qobject_cast<QGraphicsView*>(tab.miniature());
    ASSERT_TRUE(view);
    auto press = [view] {
        const QPointF at(view->viewport()->rect().center());
        QMouseEvent event(QEvent::MouseButtonPress, at, view->viewport()->mapToGlobal(at),
            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &event);
        QMouseEvent release(QEvent::MouseButtonRelease, at, view->viewport()->mapToGlobal(at),
            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &release);
    };
    press();
    EXPECT_EQ(clicks, 1);
    scene.addRect(0, 0, 100, 50);
    press();
    EXPECT_EQ(clicks, 1);
}

// A block taken out fades for a moment before it goes. Switching language in
// that moment, the removal is done before the project changes window: the old
// window must not do it later, behind the new window's back and reporting to
// a window with no project.
TEST(Translation, SwitchingDuringAFadeRemovesTheBlockFirst) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    ui::MainWindow* next = nullptr;
    QObject::connect(window, &ui::MainWindow::replaced, [&next](ui::MainWindow* w) { next = w; });

    // Right click on box 1, "Eliminar bloque", and accept the confirmation.
    ui::DiagramScene* scene = nullptr;
    ui::NodeItem* item = nullptr;
    for (auto* s : window->findChildren<ui::DiagramScene*>())
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == top.get()) { scene = s; item = n; }
    ASSERT_TRUE(item);
    auto boxesIn = [](ui::MainWindow* w) {
        int boxes = 0;
        for (auto* s : w->findChildren<ui::DiagramScene*>())
            for (QGraphicsItem* i : s->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && !n->node()->isDummy()) ++boxes;
        return boxes;
    };
    const int before = boxesIn(window);
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* remove = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    remove->trigger();
    ASSERT_TRUE(confirmed);
    // Most of the fade's 220 ms go by (the user moves to the language button);
    // the rest pass while the new window is built and shown.
    { QElapsedTimer w; w.start(); while (w.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 5); }

    // The language changes.
    window->switchLanguage(Language::English);
    ASSERT_TRUE(next);
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // The removal the user confirmed was done before the project changed
    // window: the new one shows the diagram without the block.
    EXPECT_EQ(boxesIn(next), before - 2);
    closeWindows();
    ui::i18n::apply(Language::Spanish);
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A fade that ends, and a box dropped or resized, while another thread edits a
// diagram wait for that thread, even if whatever started it did not finish them
// first: the removal and the edits are done once it ends, none during it.
TEST(Translation, NothingPendingRunsWhileAnotherThreadEdits) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    const auto other = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();

    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    auto* scene = qobject_cast<ui::DiagramScene*>(view->scene());
    ASSERT_TRUE(scene);
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (QGraphicsItem* i : scene->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) return n;
        return nullptr;
    };
    int edits = 0;
    QObject::connect(scene, &ui::DiagramScene::graphChanged, [&edits] { ++edits; });

    // "Eliminar bloque" on box 1, confirmed: the block starts to fade.
    ASSERT_TRUE(itemOf(top.get()));
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(itemOf(top.get())->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* remove = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    remove->trigger();
    ASSERT_TRUE(confirmed);

    // Another thread works for longer than the fade takes, with the dialog up.
    std::atomic<bool> working{ false };
    int during = 0;
    const auto count = QObject::connect(scene, &ui::DiagramScene::graphChanged, [&] { during += working; });
    auto workElsewhere = [&] {
        ui::MinimizingProgressDialog::run(window, [&](hypergraph_logic::MIPCancellationToken&,
            const ui::MinimizingProgressDialog::StageReporter&) {
            working = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            working = false;
            return 0;
        });
    };
    auto settle = [] {
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 500) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    workElsewhere();
    EXPECT_EQ(edits, 0);
    EXPECT_TRUE(itemOf(top.get()));
    settle();
    EXPECT_EQ(edits, 1);
    EXPECT_FALSE(itemOf(top.get())); // the block is gone

    // Box 3 is resized by its right edge: the edit is queued as it is let go.
    auto* box = itemOf(other.get());
    ASSERT_TRUE(box);
    auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF p = view->mapFromScene(at);
        QMouseEvent e(type, p, view->viewport()->mapToGlobal(p), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &e);
    };
    const QPointF edge = box->mapToScene(QPointF(box->rect().right(), box->rect().center().y()));
    send(QEvent::MouseMove, edge, Qt::NoButton, Qt::NoButton);
    send(QEvent::MouseButtonPress, edge, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, edge + QPointF(20, 0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, edge + QPointF(20, 0), Qt::LeftButton, Qt::NoButton);
    workElsewhere();
    EXPECT_EQ(edits, 1);
    settle();
    EXPECT_EQ(edits, 2);
    EXPECT_GT(other->getWidth(), 110.0); // it has its new size
    EXPECT_EQ(during, 0);
    QObject::disconnect(count);

    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Asked to close while another thread edits a diagram, the window stays until
// that ends, and closes then: the thread never loses the project it works on.
TEST(Translation, TheWindowClosesAfterTheTaskNotDuringIt) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    QPointer<ui::MainWindow> window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    QCoreApplication::processEvents();

    std::atomic<bool> working{ false };
    bool closed_during = false;
    bool asked = false;
    QTimer::singleShot(100, window, [&] {
        asked = working;
        closed_during = window->close() || !window || !window->isVisible();
    });
    ui::MinimizingProgressDialog::run(window, [&](hypergraph_logic::MIPCancellationToken&,
        const ui::MinimizingProgressDialog::StageReporter&) {
        working = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        working = false;
        return 0;
    });
    EXPECT_TRUE(asked);
    EXPECT_FALSE(closed_during);
    QElapsedTimer waited;
    waited.start();
    while (window && waited.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
    EXPECT_FALSE(window); // closed, with nothing to save

    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Undoing while a block taken out still fades, the removal is done first and
// then undone: the block comes back and the edit before it stays. Undoing
// earlier dropped the removal and undid the edit before it instead.
TEST(Translation, UndoingDuringAFadeUndoesTheRemoval) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr); // the edit before
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();

    auto names = [window] {
        QStringList result;
        for (auto* s : window->findChildren<ui::DiagramScene*>())
            for (QGraphicsItem* i : s->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && !n->node()->isDummy())
                    result << QString::fromStdString(n->node()->getAttributes().name);
        result.sort();
        return result;
    };
    const QStringList before = names();
    ASSERT_EQ(before, QStringList({ "1", "2", "3" }));

    ui::DiagramScene* scene = nullptr;
    ui::NodeItem* item = nullptr;
    for (auto* s : window->findChildren<ui::DiagramScene*>())
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == top.get()) { scene = s; item = n; }
    ASSERT_TRUE(item);
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* remove = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    remove->trigger();
    ASSERT_TRUE(confirmed);

    // Ctrl+Z at once, while the block fades.
    QAction* undo = nullptr;
    for (QAction* a : window->findChildren<QAction*>())
        if (a->shortcut() == QKeySequence(QKeySequence::Undo)) undo = a;
    ASSERT_TRUE(undo);
    undo->trigger();
    { QElapsedTimer w; w.start(); while (w.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }

    EXPECT_EQ(names(), before);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Dragging another box while a block taken out still fades, the removal is
// still done: the fade is not cut short by the drag.
TEST(Translation, DraggingDuringAFadeKeepsTheRemoval) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    const auto other = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();

    auto names = [window] {
        QStringList result;
        for (auto* s : window->findChildren<ui::DiagramScene*>())
            for (QGraphicsItem* i : s->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && !n->node()->isDummy())
                    result << QString::fromStdString(n->node()->getAttributes().name);
        result.sort();
        return result;
    };
    ui::DiagramScene* scene = nullptr;
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (auto* s : window->findChildren<ui::DiagramScene*>())
            for (QGraphicsItem* i : s->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) { scene = s; return n; }
        return nullptr;
    };
    ui::NodeItem* item = itemOf(top.get());
    ASSERT_TRUE(item);
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* remove = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    remove->trigger();
    ASSERT_TRUE(confirmed);

    // At once, box 3 is pressed and dragged a little.
    ui::NodeItem* dragged = itemOf(other.get());
    ASSERT_TRUE(dragged);
    const QPointF at = dragged->sceneBoundingRect().center();
    auto mouse = [&](QEvent::Type type, const QPointF& pos, Qt::MouseButtons buttons) {
        QGraphicsSceneMouseEvent event(type);
        event.setScenePos(pos);
        event.setButtonDownScenePos(Qt::LeftButton, at);
        event.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
        event.setButtons(buttons);
        QCoreApplication::sendEvent(scene, &event);
    };
    mouse(QEvent::GraphicsSceneMousePress, at, Qt::LeftButton);
    mouse(QEvent::GraphicsSceneMouseMove, at + QPointF(40, 0), Qt::LeftButton);
    { QElapsedTimer w; w.start(); while (w.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    EXPECT_EQ(names(), QStringList({ "3" }));
    mouse(QEvent::GraphicsSceneMouseRelease, at + QPointF(40, 0), Qt::NoButton);
    { QElapsedTimer w; w.start(); while (w.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    EXPECT_EQ(names(), QStringList({ "3" }));
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Closing the window while a block taken out still fades, the removal counts
// as a change: the user is asked about saving it. Earlier the saved project
// looked unchanged and the window closed without asking, losing the removal.
TEST(Translation, ClosingDuringAFadeAsksToSaveTheRemoval) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr);
    project.save(std::filesystem::path(dir.filePath("p.mhp").toStdWString()));
    ASSERT_FALSE(project.hasUnsavedChanges());
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    QPointer<ui::MainWindow> alive(window);

    ui::DiagramScene* scene = nullptr;
    ui::NodeItem* item = nullptr;
    for (auto* s : window->findChildren<ui::DiagramScene*>())
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == top.get()) { scene = s; item = n; }
    ASSERT_TRUE(item);
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* remove = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    // Answers the confirmation with "Eliminar", then the question about saving
    // (if it comes) with "Cancelar".
    bool confirmed = false, asked = false;
    int tries = 0;
    std::function<void()> answer = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>()) {
                if (!confirmed && b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; break; }
                if (confirmed && b->text() == Tr::tr("Cancelar")) { b->click(); asked = true; return; }
            }
        }
        if (++tries < 300) QTimer::singleShot(10, answer);
    };
    QTimer::singleShot(0, answer);
    remove->trigger();
    ASSERT_TRUE(confirmed);

    window->close(); // at once, while the block fades
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // The answering timer stops before its variables go.
    while (!asked && tries < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    EXPECT_TRUE(asked);
    EXPECT_TRUE(alive); // "Cancelar": the window stays
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A block taken out is not to be opened while it fades: a right click on one
// of its boxes opens no menu (its entries would act on boxes about to go).
TEST(Translation, AFadingBlockOpensNoMenu) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    const auto child = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();

    ui::DiagramScene* scene = nullptr;
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (auto* s : window->findChildren<ui::DiagramScene*>())
            for (QGraphicsItem* i : s->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) { scene = s; return n; }
        return nullptr;
    };
    auto openMenu = [] {
        for (QWidget* w : QApplication::topLevelWidgets())
            if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible()) return menu;
        return static_cast<QMenu*>(nullptr);
    };
    ui::NodeItem* item = itemOf(top.get());
    ASSERT_TRUE(item);
    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QMenu* menu = openMenu();
    ASSERT_TRUE(menu);
    QAction* remove = nullptr;
    for (QAction* a : menu->actions())
        if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    remove->trigger();
    ASSERT_TRUE(confirmed);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // the menu, closed by the dialog
    ASSERT_FALSE(openMenu());

    // At once, a right click on box 2, which is fading out.
    ui::NodeItem* fading = itemOf(child.get());
    ASSERT_TRUE(fading);
    QGraphicsSceneContextMenuEvent again(QEvent::GraphicsSceneContextMenu);
    again.setScenePos(fading->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &again);
    QMenu* opened = openMenu();
    EXPECT_FALSE(opened);
    if (opened) opened->close();
    { QElapsedTimer w; w.start(); while (w.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A menu opened in the joint diagram while a diagram taken out of it still
// fades out is built on the joint without that diagram: an equivalence with
// one of its boxes is not offered. Built before, it offered it, and choosing
// it once the fade had ended failed with «La caja no forma parte de este
// esquema».
TEST(Translation, AMenuOpenedDuringAFadeIsBuiltAfterTheRemoval) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    const int second = project.addDiagram();
    project.getEditor(second).createNode(hypergraph_logic::NodeAttributes("2"), 0, -1, nullptr);
    auto& joint = project.getJointEditor();
    joint.addHypergraph(const_cast<hypergraph_logic::GraphicalHypergraph&>(project.getEditor(0).getGraph()), true);
    joint.addHypergraph(const_cast<hypergraph_logic::GraphicalHypergraph&>(project.getEditor(second).getGraph()), false);
    hypergraph_logic::NodePtr one, two;
    for (const auto& n : joint.getAllNodes()) {
        if (n->getName() == "1") one = n;
        if (n->getName() == "2") two = n;
    }
    ASSERT_TRUE(one && two);
    joint.addEquivalence(one, two);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();

    ui::DiagramScene* scene = nullptr;
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (auto* s : window->findChildren<ui::DiagramScene*>())
            for (QGraphicsItem* i : s->items())
                if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) { scene = s; return n; }
        return nullptr;
    };
    auto openMenu = [] {
        for (QWidget* w : QApplication::topLevelWidgets())
            if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible()) return menu;
        return static_cast<QMenu*>(nullptr);
    };
    auto rightClick = [&](ui::NodeItem* item) {
        QGraphicsSceneContextMenuEvent click(QEvent::GraphicsSceneContextMenu);
        click.setScenePos(item->sceneBoundingRect().center());
        QCoreApplication::sendEvent(scene, &click);
        return openMenu();
    };

    ui::NodeItem* item = itemOf(one.get());
    ASSERT_TRUE(item);
    QMenu* menu = rightClick(item);
    ASSERT_TRUE(menu);
    QAction* take_out = nullptr;
    for (QAction* a : menu->actions())
        if (a->text().startsWith(QStringLiteral("Quitar esquema"))) take_out = a;
    ASSERT_TRUE(take_out);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Quitar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    take_out->trigger();
    ASSERT_TRUE(confirmed);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    ASSERT_FALSE(openMenu());

    // At once, a right click on box 2, in the other diagram.
    ui::NodeItem* other = itemOf(two.get());
    ASSERT_TRUE(other);
    QMenu* opened = rightClick(other);
    ASSERT_TRUE(opened);
    QAction* equivalence = nullptr;
    for (QAction* a : opened->actions())
        if (QMenu* sub = a->menu())
            for (QAction* b : sub->actions())
                if (b->text().contains(QStringLiteral("(equivalencia)"))) equivalence = b;
    EXPECT_FALSE(equivalence);

    // The fade ends while the menu is open; then the entry is chosen.
    { QElapsedTimer w; w.start(); while (w.elapsed() < 400) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    int errors = 0;
    std::function<void()> dismiss = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) { ++errors; dlg->reject(); return; }
    };
    if (equivalence) {
        QTimer::singleShot(0, dismiss);
        equivalence->trigger();
    }
    EXPECT_EQ(errors, 0);
    if (QMenu* still = openMenu()) still->close();
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A box being dragged when Ctrl+Tab shows another diagram: the release goes
// to that diagram, and the box let go of the mouse when its diagram was left.
// It kept it: back on that diagram, dragging another box moved this one.
TEST(Translation, ADragCutByATabSwitchLetsGoOfTheMouse) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto one = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    const auto two = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 0, -1, nullptr);
    const int second = project.addDiagram();
    project.getEditor(second).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();

    QAction* next = nullptr;
    QAction* previous = nullptr;
    for (QAction* a : window->findChildren<QAction*>()) {
        if (a->text() == Tr::tr("Esquema siguiente")) next = a;
        if (a->text() == Tr::tr("Esquema anterior")) previous = a;
    }
    ASSERT_TRUE(next && previous);
    ui::DiagramView* view = nullptr; // the main one, not a tab's
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (QGraphicsItem* i : view->scene()->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) return n;
        return nullptr;
    };
    for (int k = 0; k < 3 && !itemOf(one.get()); ++k) next->trigger();
    auto* scene = view->scene();
    auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, QPointF(at), view->viewport()->mapToGlobal(QPointF(at)), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &e);
    };
    auto drag = [&](QPoint from, QPoint by) {
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, from + by / 2, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseMove, from + by, Qt::NoButton, Qt::LeftButton);
    };

    ui::NodeItem* item = itemOf(one.get());
    ASSERT_TRUE(item);
    const QPoint at = view->mapFromScene(item->sceneBoundingRect().center());
    drag(at, QPoint(60, 0));
    ASSERT_EQ(scene->mouseGrabberItem(), item);
    next->trigger(); // Ctrl+Tab, the button still down
    send(QEvent::MouseButtonRelease, at + QPoint(60, 0), Qt::LeftButton, Qt::NoButton);
    previous->trigger();
    ASSERT_EQ(view->scene(), scene);
    EXPECT_EQ(scene->mouseGrabberItem(), nullptr);

    ui::NodeItem* first = itemOf(one.get());
    ui::NodeItem* other = itemOf(two.get());
    ASSERT_TRUE(first && other);
    EXPECT_EQ(first->pos(), QPointF()); // back in its place
    drag(view->mapFromScene(other->sceneBoundingRect().center()), QPoint(0, 60));
    EXPECT_EQ(scene->mouseGrabberItem(), other);
    EXPECT_NE(other->pos(), QPointF());
    EXPECT_EQ(first->pos(), QPointF());
    send(QEvent::MouseButtonRelease, view->mapFromScene(other->sceneBoundingRect().center()), Qt::LeftButton, Qt::NoButton);
    { QElapsedTimer w; w.start(); while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A drag whose release never reaches the diagram (a dialog opened by a
// shortcut while the button is down takes it): the next press goes to the box
// under the mouse, not to the box of that drag, which goes back to its place.
TEST(Translation, APressAfterALostReleaseGoesToTheBoxUnderTheMouse) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto one = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    const auto two = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();
    ui::DiagramView* view = nullptr;
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (QGraphicsItem* i : view->scene()->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) return n;
        return nullptr;
    };
    auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, QPointF(at), view->viewport()->mapToGlobal(QPointF(at)), button, buttons, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &e);
    };
    auto drag = [&](QPoint from, QPoint by) {
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, from + by / 2, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseMove, from + by, Qt::NoButton, Qt::LeftButton);
    };

    ui::NodeItem* item = itemOf(one.get());
    ASSERT_TRUE(item);
    drag(view->mapFromScene(item->sceneBoundingRect().center()), QPoint(60, 0));
    ASSERT_EQ(view->scene()->mouseGrabberItem(), item);
    // No release: then a new press, on box 2.
    ui::NodeItem* other = itemOf(two.get());
    ASSERT_TRUE(other);
    const QPoint at = view->mapFromScene(other->sceneBoundingRect().center());
    drag(at, QPoint(0, 60));
    other = itemOf(two.get());
    ui::NodeItem* first = itemOf(one.get());
    ASSERT_TRUE(first && other);
    EXPECT_EQ(view->scene()->mouseGrabberItem(), other);
    EXPECT_NE(other->pos(), QPointF());
    EXPECT_EQ(first->pos(), QPointF());
    send(QEvent::MouseButtonRelease, at + QPoint(0, 60), Qt::LeftButton, Qt::NoButton);
    { QElapsedTimer w; w.start(); while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// The banner of a two-click action quotes the first box's name: a long one is
// cut short, so the banner, centred over the diagram, keeps its «Cancelar»
// button in sight. It grew with the name, both ends out of the window.
TEST(Translation, TheHintOfALongNameStaysInTheWindow) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    std::string long_name;
    while (long_name.size() < 400) long_name += "Relleno de la fosa ";
    Project project("P");
    const auto first = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes(long_name), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();

    ui::DiagramScene* scene = nullptr;
    ui::NodeItem* item = nullptr;
    for (auto* s : window->findChildren<ui::DiagramScene*>())
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == first.get()) { scene = s; item = n; }
    ASSERT_TRUE(item);
    QGraphicsSceneContextMenuEvent click(QEvent::GraphicsSceneContextMenu);
    click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &click);
    QMenu* menu = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* m = qobject_cast<QMenu*>(w); m && m->isVisible()) menu = m;
    ASSERT_TRUE(menu);
    QAction* above = nullptr;
    for (QAction* a : menu->actions())
        if (a->text().endsWith(QStringLiteral("por encima de")) && a->isEnabled()) above = a;
    ASSERT_TRUE(above);
    menu->close();
    above->trigger();
    { QElapsedTimer w; w.start(); while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }

    auto* banner = window->findChild<ui::HintBanner*>();
    ASSERT_TRUE(banner);
    ASSERT_TRUE(banner->isVisible());
    EXPECT_TRUE(banner->parentWidget()->rect().contains(banner->geometry()))
        << banner->geometry().width() << " wide in " << banner->parentWidget()->width();
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A diagram's name being typed when the language changes is kept: the rename
// is finished in the old window, which still has the project, and not when its
// name field loses the focus to the new window (which crashed the app).
TEST(Translation, SwitchingWhileRenamingKeepsTheName) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    project.getEditor(0).setName("A");
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    window->activateWindow();
    QCoreApplication::processEvents();
    ui::MainWindow* next = nullptr;
    QObject::connect(window, &ui::MainWindow::replaced, [&next](ui::MainWindow* w) { next = w; });

    auto* bar = window->findChild<ui::DiagramTabBar*>();
    ASSERT_TRUE(bar);
    bar->startRename(0);
    QCoreApplication::processEvents();
    QLineEdit* field = nullptr;
    for (auto* e : bar->findChildren<QLineEdit*>())
        if (e->isVisible()) field = e;
    ASSERT_TRUE(field);
    field->setFocus();
    field->setText(QStringLiteral("Sondeo 3"));
    QCoreApplication::processEvents();

    window->switchLanguage(Language::English);
    ASSERT_TRUE(next);
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    bool renamed = false;
    for (QAction* a : next->findChildren<QAction*>())
        if (a->text().contains(QStringLiteral("Sondeo 3"))) renamed = true; // "Undo: rename …"
    auto* next_bar = next->findChild<ui::DiagramTabBar*>();
    ASSERT_TRUE(next_bar);
    bool shown = false;
    for (auto* l : next_bar->findChildren<QLabel*>())
        if (l->text().contains(QStringLiteral("Sondeo"))) shown = true;
    EXPECT_TRUE(shown || renamed);
    closeWindows();
    ui::i18n::apply(Language::Spanish);
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// The first run's tour swaps the user's project for its example. Its start is
// queued (after the Gurobi check), so it may come while a dialog is open: the
// crossings' progress dialog (its worker edits the project), a box's
// properties... It must wait until that dialog has closed.
TEST(Translation, TheFirstRunTourWaitsForAnOpenDialog) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    project.getEditor(0).setName("Mio");
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    window->activateWindow();
    QCoreApplication::processEvents();

    bool tour_during_dialog = false;
    bool tour_after = false;
    // Any other dialog (the question about unsaved changes the tour asks
    // first) is answered "No guardar", and counted while ours is open.
    QDialog* ours = nullptr;
    int asked_during_dialog = 0;
    QTimer answer;
    answer.setInterval(10);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        auto* other = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!other || other == ours) return;
        if (ours) ++asked_during_dialog;
        for (auto* b : other->findChildren<QPushButton*>())
            if (b->text() == Tr::tr("No guardar")) { b->click(); return; }
        other->reject();
    });
    answer.start();
    {
        QDialog dialog(window);
        dialog.setModal(true);
        ours = &dialog;
        QTimer::singleShot(0, &dialog, [&] {
            window->startTutorialIfFirstRun(true);
            QElapsedTimer w;
            w.start();
            while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            tour_during_dialog = !window->findChildren<ui::tutorial::TutorialOverlay*>().isEmpty();
            dialog.accept();
        });
        dialog.exec();
        ours = nullptr;
    }
    QElapsedTimer w;
    w.start();
    while (w.elapsed() < 1000 && !tour_after) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        tour_after = !window->findChildren<ui::tutorial::TutorialOverlay*>().isEmpty();
    }
    EXPECT_FALSE(tour_during_dialog);
    EXPECT_EQ(asked_during_dialog, 0);
    EXPECT_TRUE(tour_after);
    answer.stop();
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// Likewise the Gurobi notice: the check behind it runs while the user may
// already have opened a dialog; the notice comes once it has closed.
TEST(Translation, TheGurobiNoticeWaitsForAnOpenDialog) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    auto* window = new ui::MainWindow(Project("P"));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    QCoreApplication::processEvents();

    QDialog* ours = nullptr;
    int during = 0;
    int after = 0;
    QTimer answer;
    answer.setInterval(10);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        auto* other = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!other || other == ours) return;
        ++(ours ? during : after);
        other->reject();
    });
    answer.start();
    bool then_called = false;
    {
        QDialog dialog(window);
        dialog.setModal(true);
        ours = &dialog;
        QTimer::singleShot(0, &dialog, [&] {
            ui::gurobi::StartupOptions options;
            options.simulated = hypergraph_logic::GurobiStatus::NotInstalled;
            options.reset_reminders = true;
            ui::gurobi::checkAtStartup(window, options, [&](ui::gurobi::Notice) { then_called = true; });
            QElapsedTimer w;
            w.start();
            while (w.elapsed() < 900) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            dialog.accept();
        });
        dialog.exec();
        ours = nullptr;
    }
    QElapsedTimer w;
    w.start();
    while (w.elapsed() < 2000 && !then_called) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    answer.stop();
    EXPECT_EQ(during, 0);
    EXPECT_EQ(after, 1);
    EXPECT_TRUE(then_called);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// The daily download may end, and its installer be accepted, at any moment:
// with a dialog open (the crossings' progress, while the project is being
// edited on another thread) the project is not asked about, saved or closed.
TEST(Translation, AnUpdateDoesNotCloseOverAnOpenDialog) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    project.getEditor(0).setName("Mio"); // unsaved
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->show();
    QCoreApplication::processEvents();

    QDialog* ours = nullptr;
    int asked = 0;
    QTimer answer;
    answer.setInterval(10);
    QObject::connect(&answer, &QTimer::timeout, [&] {
        auto* other = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!other || other == ours) return;
        ++asked;
        for (auto* b : other->findChildren<QPushButton*>())
            if (b->text() == Tr::tr("No guardar")) { b->click(); return; }
        other->reject();
    });
    answer.start();
    bool may_close = true;
    {
        QDialog dialog(window);
        dialog.setModal(true);
        ours = &dialog;
        QTimer::singleShot(0, &dialog, [&] {
            may_close = window->prepareToCloseForUpdate();
            dialog.accept();
        });
        dialog.exec();
        ours = nullptr;
    }
    EXPECT_FALSE(may_close);
    EXPECT_EQ(asked, 0);
    // With nothing open it asks as when closing.
    EXPECT_TRUE(window->prepareToCloseForUpdate());
    EXPECT_EQ(asked, 1);
    answer.stop();
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// "Mover bloque" makes the block follow the mouse until a click drops it.
// Leaving the diagram (Ctrl+Tab), or exporting it (Ctrl+E: the picture is the
// scene as shown), must not keep the block half moved, with its guides.
TEST(Translation, AMoveBlockCutByATabSwitchPutsTheBlockBack) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto one = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 0, -1, nullptr);
    const int second = project.addDiagram();
    project.getEditor(second).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();

    QAction* next = nullptr;
    QAction* previous = nullptr;
    for (QAction* a : window->findChildren<QAction*>()) {
        if (a->text() == Tr::tr("Esquema siguiente")) next = a;
        if (a->text() == Tr::tr("Esquema anterior")) previous = a;
    }
    ASSERT_TRUE(next && previous);
    ui::DiagramView* view = nullptr;
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    auto itemOf = [&](const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (QGraphicsItem* i : view->scene()->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) return n;
        return nullptr;
    };
    for (int k = 0; k < 3 && !itemOf(one.get()); ++k) next->trigger();
    auto* scene = qobject_cast<ui::DiagramScene*>(view->scene());
    ASSERT_TRUE(scene);
    ui::NodeItem* item = itemOf(one.get());
    ASSERT_TRUE(item);
    const QRectF placed = item->sceneBoundingRect();

    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(placed.center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* move = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Mover bloque")) move = a;
    ASSERT_TRUE(move);
    move->trigger();
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible()) menu->close();
    QCoreApplication::processEvents();
    const QPoint at = view->mapFromScene(placed.center());
    auto hover = [&](QPoint to) {
        QMouseEvent e(QEvent::MouseMove, QPointF(to), view->viewport()->mapToGlobal(QPointF(to)),
            Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(view->viewport(), &e);
        QElapsedTimer w; w.start();
        while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    hover(at + QPoint(30, 40));
    hover(at + QPoint(90, 40));
    ASSERT_NE(item->sceneBoundingRect(), placed); // the block follows the mouse

    next->trigger(); // Ctrl+Tab mid-move
    previous->trigger();
    ASSERT_EQ(view->scene(), scene);
    hover(at + QPoint(150, 80)); // no longer followed
    ui::NodeItem* back = itemOf(one.get());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->sceneBoundingRect(), placed);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A new diagram opens with its name being typed. Proyecto › Deshacer
// (Ctrl+Alt+Z) takes it away, and every tab is made again, while that field
// still has the focus: the name typed must not land on another diagram.
TEST(Translation, UndoingANewDiagramWhileNamingItRenamesNoOther) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    project.getEditor(0).setName("Primero");
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    window->activateWindow();
    QCoreApplication::processEvents();

    QAction* nuevo = nullptr;
    QAction* undo_project = nullptr;
    for (QAction* a : window->findChildren<QAction*>()) {
        if (a->text() == Tr::tr("Nuevo esquema")) nuevo = a;
        if (a->shortcut() == QKeySequence(QStringLiteral("Ctrl+Alt+Z"))) undo_project = a;
    }
    ASSERT_TRUE(nuevo && undo_project);
    nuevo->trigger();
    QCoreApplication::processEvents();
    QLineEdit* field = nullptr;
    for (auto* e : window->findChildren<ui::DiagramTabBar*>().front()->findChildren<QLineEdit*>())
        if (e->isVisible()) field = e;
    ASSERT_TRUE(field);
    field->setFocus();
    field->setText(QStringLiteral("Escrito"));
    QCoreApplication::processEvents();
    ASSERT_TRUE(undo_project->isEnabled());
    undo_project->trigger();
    QElapsedTimer w;
    w.start();
    while (w.elapsed() < 200) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

    bool renamed_other = false;
    auto* bar = window->findChildren<ui::DiagramTabBar*>().front();
    for (auto* l : bar->findChildren<QLabel*>())
        if (l->isVisible() && l->text().contains(QStringLiteral("Escrito"))) renamed_other = true;
    // Only "Rehacer: …" names it: the diagram taken away, with the name typed.
    QAction* redo_project = nullptr;
    for (QAction* a : window->findChildren<QAction*>()) {
        if (!a->text().contains(QStringLiteral("Escrito"))) continue;
        EXPECT_TRUE(a->text().startsWith(Tr::tr("Rehacer"))) << a->text().toStdString();
        redo_project = a;
    }
    EXPECT_FALSE(renamed_other);
    EXPECT_EQ(bar->tabCount(), 1);
    EXPECT_EQ(bar->tabAt(0)->displayName().toStdString(), "Primero");
    ASSERT_TRUE(redo_project);
    redo_project->trigger();
    QCoreApplication::processEvents();
    ASSERT_EQ(bar->tabCount(), 2);
    EXPECT_EQ(bar->tabAt(0)->displayName().toStdString(), "Primero");
    EXPECT_EQ(bar->tabAt(1)->displayName().toStdString(), "Escrito");
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}

// A block removed and still fading out when the user goes to another diagram
// (Ctrl+Tab) is removed as the diagram is left: otherwise the fade ends
// later, in a diagram not on show, e.g. inside the progress dialog of a
// minimisation started on the next one (Ctrl+M), while its worker thread runs.
TEST(Translation, LeavingADiagramFinishesItsRemoval) {
    ensureApplication();
    QTemporaryDir dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    ui::i18n::apply(Language::Spanish);

    Project project("P");
    const auto top = project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("1"), 0, -1, nullptr);
    project.getEditor(0).createNode(hypergraph_logic::NodeAttributes("2"), 1, -1, top);
    const int second = project.addDiagram();
    project.getEditor(second).createNode(hypergraph_logic::NodeAttributes("3"), 0, -1, nullptr);
    auto* window = new ui::MainWindow(std::move(project));
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->resize(1200, 800);
    window->show();
    QCoreApplication::processEvents();

    QAction* next = nullptr;
    for (QAction* a : window->findChildren<QAction*>())
        if (a->text() == Tr::tr("Esquema siguiente")) next = a;
    ASSERT_TRUE(next);
    ui::DiagramView* view = nullptr;
    for (auto* v : window->findChildren<ui::DiagramView*>())
        if (!view || v->width() > view->width()) view = v;
    ASSERT_TRUE(view);
    auto itemIn = [](QGraphicsScene* s, const hypergraph_logic::Node* node) -> ui::NodeItem* {
        for (QGraphicsItem* i : s->items())
            if (auto* n = dynamic_cast<ui::NodeItem*>(i); n && n->node() == node) return n;
        return nullptr;
    };
    for (int k = 0; k < 3 && !itemIn(view->scene(), top.get()); ++k) next->trigger();
    auto* scene = view->scene();
    ui::NodeItem* item = itemIn(scene, top.get());
    ASSERT_TRUE(item);

    QGraphicsSceneContextMenuEvent right_click(QEvent::GraphicsSceneContextMenu);
    right_click.setScenePos(item->sceneBoundingRect().center());
    QCoreApplication::sendEvent(scene, &right_click);
    QAction* remove = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* menu = qobject_cast<QMenu*>(w); menu && menu->isVisible())
            for (QAction* a : menu->actions())
                if (a->text() == Tr::tr("Eliminar bloque")) remove = a;
    ASSERT_TRUE(remove);
    bool confirmed = false;
    int tries = 0;
    std::function<void()> accept = [&] {
        if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            for (auto* b : dlg->findChildren<QPushButton*>())
                if (b->text() == Tr::tr("Eliminar")) { b->click(); confirmed = true; return; }
        }
        if (++tries < 200) QTimer::singleShot(10, accept);
    };
    QTimer::singleShot(0, accept);
    remove->trigger();
    ASSERT_TRUE(confirmed);
    ASSERT_TRUE(itemIn(scene, top.get())); // fading out

    next->trigger(); // Ctrl+Tab at once, no event handled in between
    EXPECT_EQ(itemIn(scene, top.get()), nullptr); // removed as the diagram was left
    { QElapsedTimer w; w.start(); while (w.elapsed() < 300) QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
    EXPECT_EQ(itemIn(scene, top.get()), nullptr);
    closeWindows();
    QSettings::setDefaultFormat(QSettings::NativeFormat);
}
