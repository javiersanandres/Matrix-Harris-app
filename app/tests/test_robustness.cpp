// ============================================================================
// Robustness of the editors and of the project file (the QA audit of
// December 2026): a failed edit leaves the diagram as it was, the editors
// refuse boxes and connections that are not the diagram's own, and saving and
// opening survive what a user's disk and file names can throw at them.
// ============================================================================
#include "HypergraphEditor.h"
#include "JointHypergraphEditor.h"
#include "Project.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace app_logic {
    namespace robustness_tests {

        using json = nlohmann::json;
        namespace fs = std::filesystem;

        json textOf(const GraphicalHypergraph& g) {
            json j;
            g.toJSON(j);
            return j;
        }

        // A chain a -> b -> c and a long line x -> c over two layers.
        struct Diagram {
            HypergraphEditor editor{ GraphicalHypergraph("d") };
            NodePtr a, b, c, x;
            Diagram() {
                a = editor.createNode("a", 0, 0, nullptr);
                b = editor.createNode("b", 1, 0, a);
                c = editor.createNode("c", 2, 0, b);
                x = editor.createNode("x", 0, 1, nullptr);
                editor.addConnection(x, c);
            }
        };

        HyperedgePtr originalFrom(const HypergraphEditor& ed, const NodePtr& source) {
            for (const auto& e : ed.getAllHyperedges())
                if (!e->isSegment() && e->containsSource(source)) return e;
            return nullptr;
        }

        // ── A failed edit puts the diagram back ───────────────────────────────

        // The layout's stage listener runs after the edit has changed the graph,
        // so throwing from it fails an edit half way.
        TEST(EditorRollback, AnEditThatFailsHalfWayLeavesTheDiagramAsItWas) {
            HypergraphEditor ed(GraphicalHypergraph("d"));
            NodePtr a = ed.createNode("a", 0, 0, nullptr);
            NodePtr b = ed.createNode("b", 0, 1, nullptr);
            const json before = textOf(ed.getGraph());
            const auto state = ed.stateId();
            const auto rollbacks = ed.rollbackCount();

            EXPECT_THROW(ed.reportingLayoutStages(
                [](LayoutStage) { throw std::runtime_error("layout failed"); },
                [&] { ed.addConnection(a, b); }), std::runtime_error);

            EXPECT_EQ(textOf(ed.getGraph()), before);
            EXPECT_EQ(ed.stateId(), state);
            EXPECT_EQ(ed.rollbackCount(), rollbacks + 1);
            // The diagram is a copy now: the old boxes are not its own.
            EXPECT_THROW(ed.removeNode(a), std::invalid_argument);
            // And the history is intact: the last step undoes as before.
            ed.undo();
            EXPECT_EQ(ed.getAllNodes().size(), 1u);
        }

        TEST(EditorRollback, ARefusedEditKeepsTheSameBoxes) {
            HypergraphEditor ed(GraphicalHypergraph("d"));
            NodePtr a = ed.createNode("a", 0, 0, nullptr);
            const auto rollbacks = ed.rollbackCount();
            EXPECT_THROW(ed.addConnection(a, a), std::invalid_argument);
            EXPECT_EQ(ed.rollbackCount(), rollbacks); // refused before anything changed
            EXPECT_EQ(ed.getAllNodes().front(), a);
            EXPECT_NO_THROW(ed.removeNode(a));
        }

        TEST(EditorRollback, TheJointIsPutBackToo) {
            Project project("p");
            project.getEditor(0).createNode("a", 0, 0, nullptr);
            project.getEditor(0).createNode("b", 0, 1, nullptr);
            auto& joint = project.getJointEditor();
            joint.addHypergraph(const_cast<GraphicalHypergraph&>(project.getEditor(0).getGraph()), true);
            const auto boxes = joint.getAllNodes();
            ASSERT_EQ(boxes.size(), 2u);
            const json before = textOf(joint.getGraph());
            EXPECT_THROW(joint.reportingLayoutStages(
                [](LayoutStage) { throw std::runtime_error("layout failed"); },
                [&] { joint.addConnection(boxes[0], boxes[1]); }), std::runtime_error);
            EXPECT_EQ(textOf(joint.getGraph()), before);
        }

        // ── Boxes and connections that are not the diagram's own ──────────────

        TEST(EditorArguments, NullBoxesAndConnectionsAreRefused) {
            Diagram d;
            EXPECT_THROW(d.editor.createNodeInEdge("x", nullptr), std::invalid_argument);
            EXPECT_THROW(d.editor.removeNode(nullptr), std::invalid_argument);
            EXPECT_THROW(d.editor.addConnection(d.a, nullptr), std::invalid_argument);
            EXPECT_THROW(d.editor.fuseNodes(nullptr, d.a, "x"), std::invalid_argument);
            EXPECT_THROW(d.editor.addSourceToEdge(nullptr, d.a), std::invalid_argument);
        }

        TEST(EditorArguments, BoxesOfAnotherDiagramAreRefused) {
            Diagram d, other;
            const json before = textOf(d.editor.getGraph());
            EXPECT_THROW(d.editor.addConnection(d.a, other.c), std::invalid_argument);
            EXPECT_THROW(d.editor.fuseNodes(d.a, other.a, "x"), std::invalid_argument);
            EXPECT_THROW(d.editor.addTargetToEdge(originalFrom(other.editor, other.a), d.c), std::invalid_argument);
            EXPECT_EQ(textOf(d.editor.getGraph()), before);
        }

        TEST(EditorArguments, StaleBoxesFromAnUndoneStepAreRefused) {
            Diagram d;
            const HyperedgePtr line = originalFrom(d.editor, d.x);
            ASSERT_NE(line, nullptr);
            d.editor.undo(); // the history swaps the graph for its copy
            EXPECT_THROW(d.editor.createSource("s", 0, line), std::invalid_argument);
            EXPECT_THROW(d.editor.removeNode(d.c), std::invalid_argument);
        }

        TEST(EditorArguments, DummiesAreRefused) {
            HypergraphEditor ed(GraphicalHypergraph("d"));
            NodePtr a = ed.createNode("a", 0, 0, nullptr);
            NodePtr b = ed.createNode("b", 1, 0, a);
            NodePtr c = ed.createNode("c", 2, 0, b);
            NodePtr x = ed.createNode("x", 0, 1, nullptr);
            ed.addConnection(x, c); // long: a dummy in layer 1
            NodePtr dummy;
            for (const auto& n : ed.getNodesAt(1)) if (n->isDummy()) dummy = n;
            ASSERT_NE(dummy, nullptr);
            EXPECT_THROW(ed.fuseNodes(a, dummy, "x"), std::invalid_argument);
            EXPECT_THROW(ed.removeNode(dummy), std::invalid_argument);
        }

        // ── Project files ─────────────────────────────────────────────────────

        // A folder of its own under the temp directory, removed at the end.
        struct Folder {
            fs::path path;
            explicit Folder(const fs::path& name) : path(fs::temp_directory_path() / name) {
                fs::remove_all(path);
                fs::create_directories(path);
            }
            ~Folder() { std::error_code ignored; fs::remove_all(path, ignored); }
        };

        TEST(ProjectFile, NamesWithAccentsAndOtherScriptsSaveAndOpen) {
            Folder folder(fs::path(u8"mh_robustness_José Ñ"));
            const fs::path file = folder.path / fs::path(u8"Excavación Δ.json");
            {
                Project p("p");
                p.getEditor(0).createNode("a", 0, 0, nullptr);
                p.save(file);
            }
            ASSERT_TRUE(fs::exists(file));
            EXPECT_FALSE(fs::exists(fs::path(file) += ".tmp"));
            const auto loaded = Project::load(file);
            EXPECT_EQ(loaded->getEditor(0).getAllNodes().size(), 1u);
        }

        TEST(ProjectFile, AFailedSaveLeavesThePreviousFile) {
            Folder folder("mh_robustness_save");
            const fs::path file = folder.path / "p.json";
            Project p("p");
            p.getEditor(0).createNode("a", 0, 0, nullptr);
            p.save(file);
            std::ifstream in(file);
            const std::string saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();

            // A read-only file cannot be replaced: the save fails...
            p.getEditor(0).createNode("b", 0, 1, nullptr);
            // (Windows marks a file read-only only when every write permission goes.)
            fs::permissions(file, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
            EXPECT_THROW(p.save(file), std::runtime_error);
            fs::permissions(file, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::add);

            // ...and the file is the previous one, whole, with no leftover.
            std::ifstream again(file);
            const std::string now((std::istreambuf_iterator<char>(again)), std::istreambuf_iterator<char>());
            EXPECT_EQ(now, saved);
            EXPECT_FALSE(fs::exists(fs::path(file) += ".tmp"));
            EXPECT_TRUE(p.hasUnsavedChanges());
        }

        TEST(ProjectFile, AnActiveIndexOutOfRangeOpensTheFirstDiagram) {
            Folder folder("mh_robustness_active");
            const fs::path file = folder.path / "p.json";
            {
                Project p("p");
                p.save(file);
            }
            for (const int bad : { 5, -7, 2147483647 }) {
                json j;
                { std::ifstream in(file); in >> j; }
                j["active_index"] = bad;
                { std::ofstream out(file); out << j.dump(); }
                const auto loaded = Project::load(file);
                EXPECT_EQ(loaded->getActiveIndex(), 0) << bad;
                EXPECT_NO_THROW(loaded->getActiveEditor());
            }
        }

        TEST(ProjectFile, CheckRefusesADamagedFileWhileAProjectIsOpen) {
            Folder folder("mh_robustness_check");
            const fs::path file = folder.path / "p.json";
            Project open("open"); // holds the joint: check must not need it
            open.getEditor(0).createNode("a", 0, 0, nullptr);
            open.getEditor(0).createNode("b", 1, 0, open.getEditor(0).getAllNodes().front());
            open.save(file);
            EXPECT_NO_THROW(Project::check(file));

            json j;
            { std::ifstream in(file); in >> j; }
            j["diagrams"][0]["layers"][1]["index"] = 3; // a gap in the layers
            { std::ofstream out(file); out << j.dump(); }
            EXPECT_THROW(Project::check(file), std::runtime_error);
        }

    } // namespace robustness_tests
} // namespace app_logic
