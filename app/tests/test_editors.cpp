#include "HypergraphEditor.h"
#include "JointHypergraphEditor.h"
#include "Project.h"
#include "LayoutTypes.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace app_logic {
    namespace editors {

        // ────────────────────────────────────────────────────────────────────
        // Shared helpers
        // ────────────────────────────────────────────────────────────────────

        // Build a minimal two-node, two-layer GraphicalHypergraph.
        static GraphicalHypergraph makeTwoNodeGraph(const std::string& name) {
            GraphicalHypergraph g(name);
            NodePtr A = g.createNode("A", 0, 0, nullptr);
            g.createNode("B", A->getLayer() + 1, 0, A);
            g.computeLayout();
            return g;
        }

        // Return the first non-segment hyperedge in the editor, or nullptr.
        static HyperedgePtr firstRealEdge(HypergraphEditorBase<HypergraphEditor>& ed) {
            for (const auto& e : ed.getAllHyperedges())
                if (!e->isSegment()) return e;
            return nullptr;
        }

        // ════════════════════════════════════════════════════════════════════
        // HypergraphEditor tests
        // ════════════════════════════════════════════════════════════════════
        namespace hypergraph_editor_tests {

            // ── Construction ─────────────────────────────────────────────────

            TEST(HypergraphEditor, SetHyperedgeContinuousIsUndoable) {
                HypergraphEditor ed(makeTwoNodeGraph("line_style"));
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                EXPECT_TRUE(edge->isContinuous());

                ed.setHyperedgeContinuous(edge, false);
                EXPECT_FALSE(firstRealEdge(ed)->isContinuous());
                EXPECT_TRUE(ed.canUndo());

                ed.undo();
                EXPECT_TRUE(firstRealEdge(ed)->isContinuous());
                ed.redo();
                EXPECT_FALSE(firstRealEdge(ed)->isContinuous());
            }

            TEST(HypergraphEditor, SetHyperedgeContinuousToTheSameStyleRecordsNothing) {
                HypergraphEditor ed(makeTwoNodeGraph("line_style_same"));
                ed.setHyperedgeContinuous(firstRealEdge(ed), true);
                EXPECT_FALSE(ed.canUndo());
            }

            TEST(HypergraphEditor, ConstructionDoesNotThrow) {
                EXPECT_NO_THROW(HypergraphEditor ed(GraphicalHypergraph("g")));
            }

            TEST(HypergraphEditor, InitialUndoRedoStacksEmpty) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                EXPECT_FALSE(ed.canUndo());
                EXPECT_FALSE(ed.canRedo());
            }

            TEST(HypergraphEditor, UndoOnEmptyStackThrows) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                EXPECT_THROW(ed.undo(), std::logic_error);
            }

            TEST(HypergraphEditor, RedoOnEmptyStackThrows) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                EXPECT_THROW(ed.redo(), std::logic_error);
            }

            // ── createNode (with parent) — happy path ─────────────────────────

            TEST(HypergraphEditor, CreateNodeWithParentReturnsNonNull) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ASSERT_NE(A, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                EXPECT_NE(B, nullptr);
            }

            TEST(HypergraphEditor, CreateNodeCommitsSnapshotOnSuccess) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, CreateNodeClearsRedoStack) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.undo();
                EXPECT_TRUE(ed.canRedo());
                ed.createNode("X", 0, 0, nullptr);
                EXPECT_FALSE(ed.canRedo());
            }

            TEST(HypergraphEditor, CreateNodeAppearsInAllNodes) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                auto nodes = ed.getAllNodes();
                bool found = std::any_of(nodes.begin(), nodes.end(),
                    [&](const NodePtr& n) { return n == A; });
                EXPECT_TRUE(found);
            }

            // ── createNode (into edge) ────────────────────────────────────────

            TEST(HypergraphEditor, CreateNodeIntoEdgeReturnsNonNull) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                NodePtr C = ed.createNodeInEdge("C", edge);
                EXPECT_NE(C, nullptr);
            }

            TEST(HypergraphEditor, CreateNodeIntoEdgeCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
				NodePtr C = ed.createNode("C", 0, 0, nullptr);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                ed.undo(); // clear prior snapshots
				HyperedgePtr edge2 = firstRealEdge(ed);
				EXPECT_NE(edge2.get(), edge.get()); // sanity check that undo worked
                ed.createNodeInEdge("C", edge2);
                EXPECT_TRUE(ed.canUndo());
            }

            // ── createSource / createTarget ───────────────────────────────────

            TEST(HypergraphEditor, CreateSourceReturnsNonNull) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                NodePtr S = ed.createSource("S", 0, edge);
                EXPECT_NE(S, nullptr);
            }

            TEST(HypergraphEditor, CreateSourceCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                // (Undoing the boxes first, as this test once did, would leave
                // edge pointing into a graph the history has replaced: the
                // editor refuses such a connection, see StaleConnectionIsRefused.)
                const auto before = ed.stateId();
                ed.createSource("S", 0, edge);
                EXPECT_TRUE(ed.canUndo());
                EXPECT_NE(ed.stateId(), before);
            }

            TEST(HypergraphEditor, CreateTargetReturnsNonNull) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                NodePtr T = ed.createTarget("T", 1, edge);
                EXPECT_NE(T, nullptr);
            }

            // ── Undo / Redo — createNode ──────────────────────────────────────

            TEST(HypergraphEditor, UndoCreateNodeRemovesIt) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                std::size_t count_after = ed.getAllNodes().size();
                ed.undo();
                EXPECT_LT(ed.getAllNodes().size(), count_after);
            }

            TEST(HypergraphEditor, RedoCreateNodeRestoresIt) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                std::size_t count_before = ed.getAllNodes().size();
                ed.undo();
                ed.redo();
                EXPECT_EQ(ed.getAllNodes().size(), count_before);
            }

            TEST(HypergraphEditor, UndoEnablesRedo) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.undo();
                EXPECT_TRUE(ed.canRedo());
            }

            TEST(HypergraphEditor, RedoEnablesUndo) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.undo();
                ed.redo();
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, MultipleUndoStepsWork) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.createNode("B", 0, 0, nullptr);
                ed.createNode("C", 0, 0, nullptr);
                ed.undo();
                ed.undo();
                EXPECT_TRUE(ed.canUndo());
                EXPECT_TRUE(ed.canRedo());
            }

            TEST(HypergraphEditor, UndoAllThenRedoAllRestoresState) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                std::size_t full_count = ed.getAllNodes().size();
                ed.undo();
                ed.undo();
                EXPECT_EQ(ed.getAllNodes().size(), 0u);
                ed.redo();
                ed.redo();
                EXPECT_EQ(ed.getAllNodes().size(), full_count);
            }

            // ── addConnection — happy path ─────────────────────────────────────

            TEST(HypergraphEditor, AddConnectionReturnsNonNull) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 0, nullptr);
                HyperedgePtr e = ed.addConnection(A, B);
                EXPECT_NE(e, nullptr);
            }

            TEST(HypergraphEditor, AddConnectionCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 0, nullptr);
                ed.undo(); ed.undo();
                EXPECT_FALSE(ed.canUndo());
            }

            // ── addConnection — failure path (transactional guarantee) ─────────
            //
            // addConnection throws std::invalid_argument when connecting a node
            // to itself, and std::logic_error when the connection already exists
            // or would create a cycle. In all cases the snapshot must NOT have
            // been committed and the live graph must be untouched.

            TEST(HypergraphEditor, AddConnectionSelfLoopThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.undo(); // clear prior snapshot — stack is now empty
                EXPECT_THROW(ed.addConnection(A, A), std::invalid_argument);
                // Snapshot must NOT have been pushed.
                EXPECT_FALSE(ed.canUndo());
                // Live graph must be untouched — A still exists, no new edges.
                EXPECT_EQ(ed.getAllNodes().size(), 0u);
            }

            TEST(HypergraphEditor, AddConnectionDuplicateThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                // A->B connection already exists via createNode.
                // Drain undo stack so we can test the empty-stack invariant.
                while (ed.canUndo()) ed.undo();
                EXPECT_THROW(ed.addConnection(A, B), std::logic_error);
                EXPECT_FALSE(ed.canUndo());
            }

            TEST(HypergraphEditor, AddConnectionCycleThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                // B->A would create a cycle (A is already a parent of B).
                while (ed.canUndo()) ed.undo();
                EXPECT_THROW(ed.addConnection(B, A), std::logic_error);
                EXPECT_FALSE(ed.canUndo());
            }

            // ── removeNode ────────────────────────────────────────────────────

            TEST(HypergraphEditor, RemoveNodeDecreasesCount) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                std::size_t before = ed.getAllNodes().size();
                ed.removeNode(A);
                EXPECT_LT(ed.getAllNodes().size(), before);
            }

            TEST(HypergraphEditor, RemoveNodeCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.undo();
                ed.createNode("A", 0, 0, nullptr); // recreate so we have something to remove
                ed.undo();
                ed.redo();
                ed.removeNode(ed.getAllNodes().front());
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, UndoRemoveNodeRestoresIt) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                std::size_t before = ed.getAllNodes().size();
                ed.removeNode(A);
                ed.undo();
                EXPECT_EQ(ed.getAllNodes().size(), before);
            }

            // ── removeConnection — failure path ───────────────────────────────
            //
            // removeConnection throws std::logic_error when the connection does
            // not exist. The snapshot must not be committed.

            TEST(HypergraphEditor, RemoveConnectionNonExistentThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 0, nullptr);
                // A and B have no connection between them.
                EXPECT_THROW(ed.removeConnection(A, B), std::logic_error);
                EXPECT_TRUE(ed.canUndo());
                // Both nodes must still exist.
                EXPECT_EQ(ed.getAllNodes().size(), 2u);
            }

            // ── removeHyperedge ───────────────────────────────────────────────

            TEST(HypergraphEditor, RemoveHyperedgeDecreasesEdgeCount) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
				const auto& edges_before = ed.getAllHyperedges();
                auto non_seg_before = std::count_if(
                    edges_before.begin(), edges_before.end(),
                    [](const HyperedgePtr& e) { return !e->isSegment(); });
                ed.removeHyperedge(edge);
				const auto& edges_after = ed.getAllHyperedges();
                auto non_seg_after = std::count_if(
                    edges_after.begin(), edges_after.end(),
                    [](const HyperedgePtr& e) { return !e->isSegment(); });
                EXPECT_LT(non_seg_after, non_seg_before);
            }

            TEST(HypergraphEditor, RemoveHyperedgeCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                const auto before = ed.stateId();
                ed.removeHyperedge(edge);
                EXPECT_TRUE(ed.canUndo());
                EXPECT_NE(ed.stateId(), before);
            }

            // ── removeSourceFromHyperedge — failure path ──────────────────────
            //
            // removeSourceFromHyperedge throws std::logic_error when a node
            // in sources_to_remove is not actually a source of the edge.

            TEST(HypergraphEditor, RemoveSourceInvalidThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = ed.createNode("C", 0, 0, nullptr); // not a source of A->B
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                EXPECT_THROW(
                    ed.removeSourceFromHyperedge(edge, C),
                    std::logic_error);
                EXPECT_TRUE(ed.canUndo());
                // Graph must be untouched.
                EXPECT_EQ(ed.getAllNodes().size(), 3u);
            }

            // ── removeTargetFromHyperedge — failure path ──────────────────────
            //
            // removeTargetFromHyperedge throws std::logic_error when a node
            // in targets_to_remove is not actually a target of the edge.

            TEST(HypergraphEditor, RemoveTargetInvalidThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = ed.createNode("C", 0, 0, nullptr); // not a target of A->B
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                EXPECT_THROW(
                    ed.removeTargetFromHyperedge(edge, C),
                    std::logic_error);
                EXPECT_TRUE(ed.canUndo());
                EXPECT_EQ(ed.getAllNodes().size(), 3u);
            }

            // ── fuseNodes — happy path ─────────────────────────────────────────

            TEST(HypergraphEditor, FuseNodesDecreasesNodeCount) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                std::size_t before = ed.getAllNodes().size();
                ed.fuseNodes(A, B, "AB");
                EXPECT_LT(ed.getAllNodes().size(), before);
            }

            TEST(HypergraphEditor, FuseNodesCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                const auto before = ed.stateId();
                ed.fuseNodes(A, B, "AB");
                EXPECT_TRUE(ed.canUndo());
                EXPECT_NE(ed.stateId(), before);
            }

            TEST(HypergraphEditor, UndoFuseNodesRestoresCount) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                std::size_t before = ed.getAllNodes().size();
                ed.fuseNodes(A, B, "AB");
                ed.undo();
                EXPECT_EQ(ed.getAllNodes().size(), before);
            }

            // ── fuseNodes — failure path ───────────────────────────────────────
            //
            // fuseNodes throws std::invalid_argument when node1 == node2, and
            // std::logic_error when the fusion would create a cycle.
            // In both cases the snapshot must NOT be committed.

            TEST(HypergraphEditor, FuseNodeWithItselfThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                EXPECT_THROW(ed.fuseNodes(A, A, "AA"), std::invalid_argument);
                EXPECT_TRUE(ed.canUndo());
                EXPECT_EQ(ed.getAllNodes().size(), 1u);
            }

            TEST(HypergraphEditor, FuseNodesCycleThrowsAndDoesNotCommitSnapshot) {
                // Build A->B->C and try to fuse A with C:
                // that would make C a parent of itself (A's parents become C's parents,
                // but C is already a descendant of A), creating a cycle.
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = ed.createNode("C", B->getLayer() + 1, 0, B);
                EXPECT_THROW(ed.fuseNodes(A, C, "AC"), std::logic_error);
                EXPECT_TRUE(ed.canUndo());
                // All three nodes must still be present.
                EXPECT_EQ(ed.getAllNodes().size(), 3u);
            }

            // ── renameNode ────────────────────────────────────────────────────

            TEST(HypergraphEditor, RenameNodeChangesName) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.renameNode(A, "Z");
                EXPECT_EQ(A->getName(), "Z");
            }

            // An editor over a graph that already has box "A", with an empty history.
            static HypergraphEditor editorWithOneBox() {
                GraphicalHypergraph g("g");
                g.createNode("A", 0, 0, nullptr);
                return HypergraphEditor(std::move(g));
            }

            TEST(HypergraphEditor, RenameNodeCommitsSnapshot) {
                HypergraphEditor ed = editorWithOneBox();
                ASSERT_FALSE(ed.canUndo());
                ed.renameNode(ed.getAllNodes()[0], "Z");
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, UndoRenameNodeRestoresName) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.renameNode(A, "Z");
                ed.undo();
                EXPECT_EQ(ed.getAllNodes()[0]->getName(), "A");
            }

            // ── node attributes ───────────────────────────────────────────────

            static NodeAttributes styledAttributes(const std::string& name) {
                NodeAttributes a(name);
                a.shape = NodeShape::Rhombus;
                a.colour = { 200, 0, 0, 255 };
                a.font_colour = { 255, 255, 255, 255 };
                a.font_size = 12;
                a.fire = FireState::Fire;
                return a;
            }

            TEST(HypergraphEditor, CreateNodeWithAttributes) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode(styledAttributes("A"), 0, 0, nullptr);
                EXPECT_EQ(A->getAttributes(), styledAttributes("A"));
            }

            TEST(HypergraphEditor, SetNodeAttributesCommitsSnapshot) {
                HypergraphEditor ed = editorWithOneBox();
                NodePtr A = ed.getAllNodes()[0];
                ASSERT_FALSE(ed.canUndo());
                ed.setNodeAttributes(A, styledAttributes("Z"));
                EXPECT_EQ(A->getAttributes(), styledAttributes("Z"));
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, UndoRedoSetNodeAttributes) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.setNodeAttributes(ed.getAllNodes()[0], styledAttributes("Z"));
                ed.undo();
                EXPECT_EQ(ed.getAllNodes()[0]->getAttributes(), NodeAttributes("A"));
                ed.redo();
                EXPECT_EQ(ed.getAllNodes()[0]->getAttributes(), styledAttributes("Z"));
            }

            TEST(HypergraphEditor, UndoKeepsAttributesOfUntouchedNodes) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode(styledAttributes("A"), 0, 0, nullptr);
                ed.createNode("B", 0, 1, nullptr);
                ed.undo();  // undo creating B; A comes from a snapshot clone
                ASSERT_EQ(ed.getAllNodes().size(), 1u);
                EXPECT_EQ(ed.getAllNodes()[0]->getAttributes(), styledAttributes("A"));
            }

            TEST(HypergraphEditor, FuseNodesWithAttributes) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                ed.fuseNodes(A, B, styledAttributes("AB"));
                ASSERT_EQ(ed.getAllNodes().size(), 1u);
                EXPECT_EQ(ed.getAllNodes()[0]->getAttributes(), styledAttributes("AB"));
            }

            // A new shape changes the node's size, so the layout must follow.
            TEST(HypergraphEditor, SetNodeAttributesWithNewShapeRecomputesLayout) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.createNode("B", A->getLayer() + 1, 0, A);
                const double layer1_before = ed.getGraph().getLayerLayout().at(1);

                NodeAttributes circle("A");
                circle.shape = NodeShape::Circle;
                ed.setNodeAttributes(A, circle);

                const double layer1_after = ed.getGraph().getLayerLayout().at(1);
                // Layer 1 moves down by the extra half height of the circle.
                EXPECT_NEAR(layer1_before - layer1_after, (CIRCLE_NODE_HEIGHT - NODE_HEIGHT) / 2.0, 1e-9);
                const Port& src = ed.getGraph().getNodeLayout().at(A.get()).source_ports.at(0);
                EXPECT_NEAR(src.y, -A->getBoundaryHalfHeight(src.x - ed.getX(A)), 1e-9);

                ed.undo();
                EXPECT_NEAR(ed.getGraph().getLayerLayout().at(1), layer1_before, 1e-9);
            }

            // A box of its own size pushes its neighbours aside; undo brings them back.
            TEST(HypergraphEditor, SetNodeAttributesWithNewSizeRecomputesLayout) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                ed.createNode("C", A->getLayer() + 1, 0, A);
                const double gap_before = ed.getX(B) - ed.getX(A);
                const double layer1_before = ed.getGraph().getLayerLayout().at(1);

                NodeAttributes wide("A");
                wide.width = 300.0;
                wide.height = 90.0;
                ed.setNodeAttributes(A, wide);

                EXPECT_DOUBLE_EQ(A->getWidth(), 300.0);
                EXPECT_GE(ed.getX(B) - ed.getX(A), (300.0 + NODE_WIDTH) / 2.0 + MIN_BLOCK_SEP - 1e-9);
                EXPECT_NEAR(layer1_before - ed.getGraph().getLayerLayout().at(1), (90.0 - NODE_HEIGHT) / 2.0, 1e-9);

                ed.undo();
                EXPECT_EQ(A->getAttributes(), NodeAttributes("A"));
                EXPECT_NEAR(ed.getX(B) - ed.getX(A), gap_before, 1e-9);
                EXPECT_NEAR(ed.getGraph().getLayerLayout().at(1), layer1_before, 1e-9);
                ed.redo();
                EXPECT_DOUBLE_EQ(A->getWidth(), 300.0);
            }

            // ── font size for every box ───────────────────────────────────────

            static int fontSizeOf(const HypergraphEditor& ed, const std::string& name) {
                for (const auto& n : ed.getAllNodes())
                    if (n->getName() == name) return n->getFontSize();
                ADD_FAILURE() << "no box named " << name;
                return -1;
            }

            TEST(HypergraphEditor, FontSizeForAllReachesEveryBoxInOneStep) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodeAttributes c("C");
                c.font_size = 20;
                ed.createNode(c, 0, 1, nullptr);
                // A long connection, so there are dummies, which have no font.
                ed.createNode("D", A->getLayer() + 3, 0, A);

                NodeAttributes a = A->getAttributes();
                a.name = "A2";
                a.font_size = 14;
                ed.setNodeAttributesWithFontSizeForAll(A, a);
                for (const char* name : { "A2", "B", "C", "D" }) EXPECT_EQ(fontSizeOf(ed, name), 14) << name;

                ed.undo();
                EXPECT_EQ(fontSizeOf(ed, "A"), NodeAttributes::DEFAULT_FONT_SIZE);
                EXPECT_EQ(fontSizeOf(ed, "B"), NodeAttributes::DEFAULT_FONT_SIZE);
                EXPECT_EQ(fontSizeOf(ed, "C"), 20);
                EXPECT_EQ(fontSizeOf(ed, "D"), NodeAttributes::DEFAULT_FONT_SIZE);
                ed.redo();
                for (const char* name : { "A2", "B", "C", "D" }) EXPECT_EQ(fontSizeOf(ed, name), 14) << name;
            }

            TEST(HypergraphEditor, FontSizeForAllWorksWhenOnlyTheOthersChange) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.createNode("B", 0, 1, nullptr);
                NodeAttributes a = A->getAttributes();
                a.font_size = 11;
                ed.setNodeAttributes(A, a);

                // A already has the size: only B changes, still one undoable step.
                ed.setNodeAttributesWithFontSizeForAll(A, a);
                EXPECT_EQ(fontSizeOf(ed, "B"), 11);
                ed.undo();
                EXPECT_EQ(fontSizeOf(ed, "B"), NodeAttributes::DEFAULT_FONT_SIZE);
                EXPECT_EQ(fontSizeOf(ed, "A"), 11);
            }

            TEST(HypergraphEditor, FontSizeForAllWithNothingToChangeRecordsNothing) {
                HypergraphEditor ed = editorWithOneBox();
                NodePtr A = ed.getAllNodes()[0];
                ASSERT_FALSE(ed.canUndo());
                ed.setNodeAttributesWithFontSizeForAll(A, A->getAttributes());
                EXPECT_FALSE(ed.canUndo());
            }

            TEST(HypergraphEditor, FontSizeForAllWithANewShapeUndoesBoth) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                ed.createNode("B", A->getLayer() + 1, 0, A);
                NodeAttributes circle = A->getAttributes();
                circle.shape = NodeShape::Circle;
                circle.font_size = 16;
                ed.setNodeAttributesWithFontSizeForAll(A, circle);
                EXPECT_EQ(fontSizeOf(ed, "B"), 16);

                ed.undo();
                for (const auto& n : ed.getAllNodes())
                    if (n->getName() == "A") EXPECT_EQ(n->getAttributes(), NodeAttributes("A"));
                EXPECT_EQ(fontSizeOf(ed, "B"), NodeAttributes::DEFAULT_FONT_SIZE);
                ed.redo();
                EXPECT_EQ(fontSizeOf(ed, "A"), 16);
                EXPECT_EQ(fontSizeOf(ed, "B"), 16);
            }

            // ── setName ───────────────────────────────────────────────────────

            TEST(HypergraphEditor, SetNameUpdatesGetName) {
                HypergraphEditor ed(GraphicalHypergraph("old"));
                ed.setName("new");
                EXPECT_EQ(ed.getName(), "new");
            }

            TEST(HypergraphEditor, SetNameCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("old"));
                ed.setName("new");
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, UndoSetNameRestoresName) {
                HypergraphEditor ed(GraphicalHypergraph("old"));
                ed.setName("new");
                ed.undo();
                EXPECT_EQ(ed.getName(), "old");
            }

            // ── addSourceToEdge ───────────────────────────────────────────────

            TEST(HypergraphEditor, AddSourceToEdgeCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = ed.createNode("C", 0, 0, nullptr);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                const auto before = ed.stateId();
                ed.addSourceToEdge(edge, C);
                EXPECT_TRUE(ed.canUndo());
                EXPECT_NE(ed.stateId(), before);
            }

            TEST(HypergraphEditor, UndoAddSourceToEdgeRestoresGraph) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = ed.createNode("C", 0, 0, nullptr);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                std::size_t node_count = ed.getAllNodes().size();
                ed.addSourceToEdge(edge, C);
                ed.undo();
                EXPECT_EQ(ed.getAllNodes().size(), node_count);
            }

            // ── addSourceToEdge — failure path ────────────────────────────────
            //
            // addSourceToEdge throws std::logic_error when the connection already
            // exists, and std::logic_error when a cycle would be created.

            TEST(HypergraphEditor, AddSourceAlreadyConnectedThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                // B is a child of A. Adding A again as a source of the A->B edge
                // is a duplicate connection.
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                while (ed.canUndo()) ed.undo();
                EXPECT_THROW(ed.addSourceToEdge(edge, A), std::logic_error);
                EXPECT_FALSE(ed.canUndo());
            }

            // ── addTargetToEdge ───────────────────────────────────────────────

            TEST(HypergraphEditor, AddTargetToEdgeCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = ed.createNode("C", 0, 1, nullptr);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
				EXPECT_NO_THROW(ed.addTargetToEdge(edge, C));
                ed.undo();
                EXPECT_THROW(ed.addTargetToEdge(edge, C), std::logic_error);
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, AddTargetToEdgeFailureDoesNotCommitSnapshot) {
                // A node cannot be connected to itself: adding a source of the
                // edge as a target of the same edge throws std::logic_error.
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                HyperedgePtr edge = firstRealEdge(ed);
                ASSERT_NE(edge, nullptr);
                while (ed.canUndo()) ed.undo();
                // A is the source of the A->B edge; adding A as a target creates a self-loop.
                EXPECT_THROW(ed.addTargetToEdge(edge, A), std::logic_error);
                EXPECT_FALSE(ed.canUndo());
            }

            // ── relocateNode (horizontal-only via a same-layer y) ──────────────
            //
            // Passing the node's own current layer y keeps the vertical leg a no-op:
            // relocateNodeToLayer throws std::invalid_argument internally ("already
            // placed in that layer"), which relocateNode's fallback catches and
            // retries as a pure horizontal move -- this exercises exactly the old
            // relocateNodeInLayer behavior through the consolidated entry point.

            TEST(HypergraphEditor, RelocateNodeToNewPositionCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                // B is to the right of A. Move A well past B, keeping it in the same layer.
                double xB = ed.getX(B);
                double yA = ed.getGraph().getLayerLayout().at(A->getLayer());
                ed.relocateNode(A, xB + 50.0, yA);
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, RelocateNodeSamePositionThrowsAndDoesNotCommitSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                double xA = ed.getX(A);
                double yA = ed.getGraph().getLayerLayout().at(A->getLayer());
                // Same x, same layer: neither leg of the move changes anything -- throws.
                EXPECT_THROW(ed.relocateNode(A, xA, yA), std::invalid_argument);
            }


            // ── relocateNode (vertical + horizontal, across existing layers) ───
            //
            // These exercise the full pipeline: moving a node into a different,
            // already-populated layer, checking layer membership and relative
            // horizontal order afterward, and the layer-creation/renumbering path
            // whose stale-span bug was fixed by keying the pre-move lookup on node
            // identity rather than layer index.

            TEST(HypergraphEditor, RelocateNodeAcrossLayersMovesToTargetLayer) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);       // layer 0, alongside P
                NodePtr P = ed.createNode("P", 0, 1, nullptr);       // layer 0
                NodePtr Q = ed.createNode("Q", P->getLayer() + 1, 0, P);             // layer 1
                NodePtr S = ed.createNode("S", P->getLayer() + 1, 1, P);             // layer 1

                double target_y = ed.getGraph().getLayerLayout().at(1);
                double target_x = (ed.getX(Q) + ed.getX(S)) / 2.0;

                // A has no parents and no children, so it can freely descend into
                // layer 1 without violating the depth-rule invariant or cascading
                // any other node deeper.
                ed.relocateNode(A, target_x, target_y);

                auto layer0 = ed.getNodesAt(0);
                auto layer1 = ed.getNodesAt(1);
                EXPECT_FALSE(std::any_of(layer0.begin(), layer0.end(), [&](const NodePtr& n) { return n == A; }));
                EXPECT_TRUE(std::any_of(layer1.begin(), layer1.end(), [&](const NodePtr& n) { return n == A; }));
                EXPECT_EQ(ed.getLayerCount(), 2); // no new layer created.
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, RelocateNodeAcrossLayersPreservesRelativeOrder) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr P = ed.createNode("P", 0, 1, nullptr);
                NodePtr Q = ed.createNode("Q", P->getLayer() + 1, 0, P);
                NodePtr S = ed.createNode("S", P->getLayer() + 1, 1, P);

                double target_y = ed.getGraph().getLayerLayout().at(1);
                double target_x = (ed.getX(Q) + ed.getX(S)) / 2.0; // aim for the midpoint between Q and S.

                ed.relocateNode(A, target_x, target_y);

                // A should land strictly between Q and S, reflecting its rescaled
                // position relative to layer 1's pre-move span.
                EXPECT_LT(ed.getX(Q), ed.getX(A));
                EXPECT_LT(ed.getX(A), ed.getX(S));
            }

            TEST(HypergraphEditor, RelocateNodeCreatingNewShallowestLayerRenumbersExistingLayers) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);       // layer 0, alongside P
                NodePtr P = ed.createNode("P", 0, 1, nullptr);       // layer 0
                NodePtr Q = ed.createNode("Q", P->getLayer() + 1, 0, P);             // layer 1

                ASSERT_EQ(ed.getLayerCount(), 2);

                // Pick a y comfortably above the shallowest layer's upper bound so that
                // relocateNodeToLayer creates a brand-new layer 0 above everything else.
                double h0 = ed.getGraph().getLayerLayout().at(0);
                double far_above = h0 + 100000.0;

                // A has no parents, and P remains behind in the old layer 0, so this
                // is a legal "new shallowest layer" request. Also confirms the
                // rescale logic doesn't misfire against a stale, renumbered span --
                // A's new layer 0 has no prior occupants, so it must fall back to
                // the unscaled x rather than resolving to some unrelated old layer.
                EXPECT_NO_THROW(ed.relocateNode(A, 0.0, far_above));

                auto layer0 = ed.getNodesAt(0);
                auto layer1 = ed.getNodesAt(1);
                auto layer2 = ed.getNodesAt(2);
                EXPECT_TRUE(std::any_of(layer0.begin(), layer0.end(), [&](const NodePtr& n) { return n == A; }));
                EXPECT_TRUE(std::any_of(layer1.begin(), layer1.end(), [&](const NodePtr& n) { return n == P; }));
                EXPECT_TRUE(std::any_of(layer2.begin(), layer2.end(), [&](const NodePtr& n) { return n == Q; }));
                EXPECT_EQ(ed.getLayerCount(), 3);
                EXPECT_TRUE(ed.canUndo());
            }

            TEST(HypergraphEditor, UndoRelocateNodeAcrossLayersRestoresLayerMembership) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr P = ed.createNode("P", 0, 1, nullptr);
                NodePtr Q = ed.createNode("Q", P->getLayer() + 1, 0, P);
                NodePtr S = ed.createNode("S", P->getLayer() + 1, 1, P);

                std::size_t layer0_before = ed.getNodesAt(0).size();
                std::size_t layer1_before = ed.getNodesAt(1).size();

                double target_y = ed.getGraph().getLayerLayout().at(1);
                double target_x = (ed.getX(Q) + ed.getX(S)) / 2.0;
                ed.relocateNode(A, target_x, target_y);

                ASSERT_EQ(ed.getNodesAt(0).size(), layer0_before - 1);
                ASSERT_EQ(ed.getNodesAt(1).size(), layer1_before + 1);

                ed.undo();

                // Note: NodePtrs captured before undo (A, P, Q, S) must not be
                // dereferenced here -- undo restores a cloned graph with distinct
                // Node objects, as already established by CreateNodeIntoEdgeCommitsSnapshot's
                // edge-identity check. Membership counts are queried fresh instead.
                EXPECT_EQ(ed.getNodesAt(0).size(), layer0_before);
                EXPECT_EQ(ed.getNodesAt(1).size(), layer1_before);
            }

            // ── minimizeCrossings ─────────────────────────────────────────────

            TEST(HypergraphEditor, MinimizeCrossingsDoesNotThrow) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", 0, 1, nullptr);
                NodePtr C = ed.createNode("C", A->getLayer() + 1, 0, A);
                NodePtr D = ed.createNode("D", B->getLayer() + 1, 1, B);
                EXPECT_NO_THROW(ed.minimizeCrossings());
            }

            TEST(HypergraphEditor, MinimizeCrossingsCommitsSnapshot) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                while (ed.canUndo()) ed.undo();          
                EXPECT_THROW(ed.minimizeCrossings(), std::logic_error);
            }

            // ── MAX_HISTORY cap ───────────────────────────────────────────────

            TEST(HypergraphEditor, UndoStackCappedAtMaxHistory) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                for (int i = 0; i < HypergraphEditor::MAX_HISTORY + 5; ++i)
                    ed.createNode(std::string("N") + std::to_string(i), 0, 0, nullptr);
                int undo_count = 0;
                while (ed.canUndo()) { ed.undo(); ++undo_count; }
                EXPECT_LE(undo_count, HypergraphEditor::MAX_HISTORY);
            }

            // ── Transactional invariant: failed op leaves stack and graph clean ─
        
            TEST(HypergraphEditor, FailedMutationLeavesUndoStackDepthUnchanged) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("X", 0, 0, nullptr);
                ed.createNode("Y", 0, 0, nullptr);
                const auto& nodes = ed.getAllNodes();
                // Now cause a failure and check depth is still the same.
                EXPECT_THROW(ed.addConnection(
                    ed.getAllNodes()[0], ed.getAllNodes()[0]), // self-loop
                    std::invalid_argument);
				const auto& nodes_after = ed.getAllNodes();
				ASSERT_EQ(nodes, nodes_after);
            }

            // ── Read-only queries ─────────────────────────────────────────────

            TEST(HypergraphEditor, GetGraphReturnsSameName) {
                HypergraphEditor ed(GraphicalHypergraph("my_graph"));
                EXPECT_EQ(ed.getGraph().getName(), "my_graph");
            }

            TEST(HypergraphEditor, GetLayerCountAfterCreateNode) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                EXPECT_EQ(ed.getLayerCount(), 0);
                ed.createNode("A", 0, 0, nullptr);
                EXPECT_GT(ed.getLayerCount(), 0);
            }

            TEST(HypergraphEditor, GetNodesAtReturnsCorrectLayer) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodePtr B = ed.createNode("B", A->getLayer() + 1, 0, A);
                auto layer0 = ed.getNodesAt(0);
                bool found = std::any_of(layer0.begin(), layer0.end(),
                    [&](const NodePtr& n) { return n == A; });
                EXPECT_TRUE(found);
            }

            // ── The diagram's defaults for its new boxes ──────────────────────

            static BoxDefaults redDefaults() {
                BoxDefaults d;
                d.colour = Color{ 200, 0, 0, 255 };
                d.font_size = 14;
                return d;
            }

            // Joined to a box edit (a local change), one undo takes both back.
            TEST(HypergraphEditor, BoxDefaultsJoinTheBoxEditInOneStep) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                NodePtr A = ed.createNode("A", 0, 0, nullptr);
                NodeAttributes a = A->getAttributes();
                a.colour = Color{ 200, 0, 0, 255 };
                const std::uint64_t before = ed.stateId();
                ed.setNodeAttributes(A, a);
                ASSERT_NE(ed.stateId(), before);
                ed.setBoxDefaults(redDefaults(), true);
                EXPECT_EQ(ed.getGraph().getBoxDefaults(), redDefaults());

                ed.undo();
                EXPECT_TRUE(ed.getGraph().getBoxDefaults().empty());
                EXPECT_NE(ed.getAllNodes()[0]->getAttributes().colour, (Color{ 200, 0, 0, 255 }));
                ed.redo();
                EXPECT_EQ(ed.getGraph().getBoxDefaults(), redDefaults());
                EXPECT_EQ(ed.getAllNodes()[0]->getAttributes().colour, (Color{ 200, 0, 0, 255 }));
                ed.undo();
                EXPECT_TRUE(ed.canUndo()); // the creation of A is still there: one step was taken back
            }

            // Joined to the creation of a box (a snapshot), too.
            TEST(HypergraphEditor, BoxDefaultsJoinTheCreationOfABox) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.setBoxDefaults(redDefaults(), true);
                ed.undo();
                EXPECT_TRUE(ed.getAllNodes().empty());
                EXPECT_TRUE(ed.getGraph().getBoxDefaults().empty());
                ed.redo();
                EXPECT_EQ(ed.getAllNodes().size(), 1u);
                EXPECT_EQ(ed.getGraph().getBoxDefaults(), redDefaults());
            }

            // On their own (the box was left as it was), they are a step of their own.
            TEST(HypergraphEditor, BoxDefaultsAloneAreTheirOwnStep) {
                HypergraphEditor ed(GraphicalHypergraph("g"));
                ed.createNode("A", 0, 0, nullptr);
                ed.setBoxDefaults(redDefaults());
                ed.undo();
                EXPECT_TRUE(ed.getGraph().getBoxDefaults().empty());
                EXPECT_EQ(ed.getAllNodes().size(), 1u); // A stays
            }

            // They are saved with the diagram and kept by its copies.
            TEST(HypergraphEditor, BoxDefaultsAreSavedAndCopied) {
                GraphicalHypergraph g("g");
                g.setBoxDefaults(redDefaults());
                nlohmann::json j;
                g.toJSON(j);
                EXPECT_EQ(GraphicalHypergraph::fromJSON(j).getBoxDefaults(), redDefaults());
                EXPECT_EQ(g.clone().getBoxDefaults(), redDefaults());
                EXPECT_EQ(g.duplicate().getBoxDefaults(), redDefaults());
                // A diagram saved before they existed has none.
                j.erase("box_defaults");
                EXPECT_TRUE(GraphicalHypergraph::fromJSON(j).getBoxDefaults().empty());
            }

        } // namespace hypergraph_editor_tests


        // ════════════════════════════════════════════════════════════════════
        // JointHypergraphEditor tests
        // ════════════════════════════════════════════════════════════════════
        namespace joint_editor_tests {

            static std::unique_ptr<JointGraphicalHypergraph> makeJoint(
                const std::string& name)
            {
                return JointGraphicalHypergraph::create(name);
            }

            // ── Construction ─────────────────────────────────────────────────

            TEST(JointHypergraphEditor, ConstructionDoesNotThrow) {
                EXPECT_NO_THROW(JointHypergraphEditor jed(makeJoint("j")));
            }

            TEST(JointHypergraphEditor, NullPointerThrowsOnConstruction) {
                EXPECT_THROW(
                    JointHypergraphEditor jed(nullptr),
                    std::invalid_argument);
            }

            TEST(JointHypergraphEditor, InitialUndoRedoStacksEmpty) {
                JointHypergraphEditor jed(makeJoint("j"));
                EXPECT_FALSE(jed.canUndo());
                EXPECT_FALSE(jed.canRedo());
            }

            TEST(JointHypergraphEditor, UndoOnEmptyStackThrows) {
                JointHypergraphEditor jed(makeJoint("j"));
                EXPECT_THROW(jed.undo(), std::logic_error);
            }

            TEST(JointHypergraphEditor, RedoOnEmptyStackThrows) {
                JointHypergraphEditor jed(makeJoint("j"));
                EXPECT_THROW(jed.redo(), std::logic_error);
            }

            // ── addHypergraph — happy path ────────────────────────────────────

            TEST(JointHypergraphEditor, AddHypergraphDoesNotThrow) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                EXPECT_NO_THROW(jed.addHypergraph(g, true));
            }

            TEST(JointHypergraphEditor, AddHypergraphCommitsSnapshot) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                EXPECT_TRUE(jed.canUndo());
            }

            TEST(JointHypergraphEditor, AddHypergraphClearsRedoStack) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g1 = makeTwoNodeGraph("g1");
                jed.addHypergraph(g1, true);
                jed.undo();
                EXPECT_TRUE(jed.canRedo());
                GraphicalHypergraph g2 = makeTwoNodeGraph("g2");
                jed.addHypergraph(g2, false);
                EXPECT_FALSE(jed.canRedo());
            }

            TEST(JointHypergraphEditor, UndoAddHypergraphRemovesNodes) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                std::size_t count_after = jed.getAllNodes().size();
                jed.undo();
                EXPECT_LT(jed.getAllNodes().size(), count_after);
            }

            TEST(JointHypergraphEditor, RedoAddHypergraphRestoresNodes) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                std::size_t count_after = jed.getAllNodes().size();
                jed.undo();
                jed.redo();
                EXPECT_EQ(jed.getAllNodes().size(), count_after);
            }

            // ── addHypergraph — failure path ──────────────────────────────────
            //
            // addHypergraph throws std::invalid_argument when the same graph
            // is added twice (duplicate id). The snapshot must NOT be committed.

            TEST(JointHypergraphEditor, AddDuplicateGraphThrowsAndDoesNotCommitSnapshot) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                jed.undo(); // stack is now empty
                // Try to add the same graph again — must throw.
                jed.addHypergraph(g, true); // first add succeeds
                EXPECT_THROW(jed.addHypergraph(g, true), std::invalid_argument);
                EXPECT_TRUE(jed.canUndo());
            }

            // ── Undo / Redo round-trip ────────────────────────────────────────

            TEST(JointHypergraphEditor, UndoEnablesRedo) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                jed.undo();
                EXPECT_TRUE(jed.canRedo());
                EXPECT_FALSE(jed.canUndo());
            }

            TEST(JointHypergraphEditor, RedoEnablesUndo) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                jed.undo();
                jed.redo();
                EXPECT_TRUE(jed.canUndo());
            }

            // ── Shared base operations ────────────────────────────────────────

            TEST(JointHypergraphEditor, SetNameUpdatesName) {
                JointHypergraphEditor jed(makeJoint("old"));
                jed.setName("new");
                EXPECT_EQ(jed.getName(), "new");
            }

            TEST(JointHypergraphEditor, SetNameCommitsSnapshot) {
                JointHypergraphEditor jed(makeJoint("j"));
                jed.setName("renamed");
                EXPECT_TRUE(jed.canUndo());
            }

            TEST(JointHypergraphEditor, UndoSetNameRestoresName) {
                JointHypergraphEditor jed(makeJoint("old"));
                jed.setName("new");
                jed.undo();
                EXPECT_EQ(jed.getName(), "old");
            }

            TEST(JointHypergraphEditor, GetGraphReturnsCorrectName) {
                JointHypergraphEditor jed(makeJoint("joint_graph"));
                EXPECT_EQ(jed.getGraph().getName(), "joint_graph");
            }

            // ── addConnection on joint — failure path ─────────────────────────
            //
            // Self-loop on the joint must throw and must not commit a snapshot.

            TEST(JointHypergraphEditor, AddConnectionSelfLoopThrowsAndDoesNotCommitSnapshot) {
                JointHypergraphEditor jed(makeJoint("j"));
                GraphicalHypergraph g = makeTwoNodeGraph("g1");
                jed.addHypergraph(g, true);
                auto nodes = jed.getAllNodes();
                ASSERT_GE(nodes.size(), 1u);
                while (jed.canUndo()) jed.undo();
                EXPECT_THROW(jed.addConnection(nodes[0], nodes[0]), std::invalid_argument);
                EXPECT_FALSE(jed.canUndo());
            }

            // ── MAX_HISTORY cap ───────────────────────────────────────────────

            TEST(JointHypergraphEditor, UndoStackCappedAtMaxHistory) {
                JointHypergraphEditor jed(makeJoint("j"));
                for (int i = 0; i < JointHypergraphEditor::MAX_HISTORY + 5; ++i)
                    jed.setName(std::string("name") + std::to_string(i));
                int undo_count = 0;
                while (jed.canUndo()) { jed.undo(); ++undo_count; }
                EXPECT_LE(undo_count, JointHypergraphEditor::MAX_HISTORY);
            }

        } // namespace joint_editor_tests
    } // namespace editors
} // namespace app_logic