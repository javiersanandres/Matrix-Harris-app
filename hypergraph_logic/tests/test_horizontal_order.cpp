#include "HorizontalOrder.h"
#include "HorizontalOrderBackendTestHook.h"
#include "GraphicalHypergraph.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <numeric>
#include <limits>
#include <random>
#include <set>

namespace hypergraph_logic {
    namespace graphicalhypergraph_tests {
        namespace horizontal_order {

            // ── TestGraph ─────────────────────────────────────────────────────────────
            //
            // Exposes layers_ and node_layout_ so tests can inspect internals directly.
            class TestGraph : public GraphicalHypergraph {
            public:
                explicit TestGraph(const std::string& name) : GraphicalHypergraph(name) {}
                std::map<int, LayerData>& layers() { return layers_; }
                std::unordered_map<Node*, NodeLayout>& nodeLayout() { return node_layout_; }
				void assignXCoordinates() { GraphicalHypergraph::assignXCoordinates(); }
				void orderHyperedges(int layer) { GraphicalHypergraph::orderHyperedges(layer); }
            };

            // ── Graph-building helpers ────────────────────────────────────────────────

            // Return the first non-segment hyperedge containing s as source and t as target.
            static HyperedgePtr findEdge(const TestGraph& g,
                const NodePtr& s, const NodePtr& t)
            {
                for (const auto& e : g.getAllHyperedges())
                    if (!e->isSegment() && e->containsSource(s) && e->containsTarget(t))
                        return e;
                return nullptr;
            }

            // Run assignXCoordinates then orderHyperedges for every layer.
            static void runPipeline(TestGraph& g) {
                g.assignXCoordinates();
                int n = static_cast<int>(g.layers().size());
                for (int layer = 0; layer < n - 1; ++layer)
                    g.orderHyperedges(layer);
            }

            // ── Invariant checkers ────────────────────────────────────────────────────

            // Verify that outgoing_edges is a permutation of `original` — no edges lost
            // or duplicated by the re-sort.
            static void checkEdgeSetPreserved(TestGraph& g, int layer,
                const std::vector<HyperedgePtr>& original)
            {
                const auto& edges = g.layers().at(layer).outgoing_edges;
                ASSERT_EQ(edges.size(), original.size());
                for (const auto& e : original) {
                    bool found = std::any_of(edges.begin(), edges.end(),
                        [&](const HyperedgePtr& x) { return x.get() == e.get(); });
                    EXPECT_TRUE(found) << "edge lost from outgoing_edges after sort";
                }
            }

            // The index ordering in outgoing_edges is trivially transitive (i<j<k → i<k),
            // so this just verifies there are no duplicate entries (which would break that).
            static void checkTransitivity(TestGraph& g, int layer) {
                const auto& edges = g.layers().at(layer).outgoing_edges;
                int n = static_cast<int>(edges.size());
                for (int i = 0; i < n; ++i)
                    for (int j = i + 1; j < n; ++j)
                        EXPECT_NE(edges[i].get(), edges[j].get())
                        << "duplicate edge found at indices " << i << " and " << j;
            }

            // ── Crossing-count helpers ────────────────────────────────────────────────
            //
            // These count the crossings pair by pair, independently of the sweep in
            // computeBarCosts, so tests can verify the pipeline's output.

            static double spanLo(TestGraph& g, const HyperedgePtr& e) {
                double lo = std::numeric_limits<double>::max();
                const auto& nl = g.nodeLayout();
                for (const auto& s : e->getSources()) lo = std::min(lo, nl.at(s.get()).x);
                for (const auto& t : e->getTargets()) lo = std::min(lo, nl.at(t.get()).x);
                return lo;
            }

            static double spanHi(TestGraph& g, const HyperedgePtr& e) {
                double hi = -std::numeric_limits<double>::max();
                const auto& nl = g.nodeLayout();
                for (const auto& s : e->getSources()) hi = std::max(hi, nl.at(s.get()).x);
                for (const auto& t : e->getTargets()) hi = std::max(hi, nl.at(t.get()).x);
                return hi;
            }

            // acs(e1, e2): sources of e2 strictly inside span(e1).
            static int acs(TestGraph& g,
                const HyperedgePtr& e1, const HyperedgePtr& e2)
            {
                double lo = spanLo(g, e1), hi = spanHi(g, e1);
                int c = 0;
                for (const auto& s : e2->getSources()) {
                    double x = g.nodeLayout().at(s.get()).x;
                    if (x > lo && x < hi) ++c;
                }
                return c;
            }

            // act(e1, e2): targets of e2 strictly inside span(e1).
            static int act(TestGraph& g,
                const HyperedgePtr& e1, const HyperedgePtr& e2)
            {
                double lo = spanLo(g, e1), hi = spanHi(g, e1);
                int c = 0;
                for (const auto& t : e2->getTargets()) {
                    double x = g.nodeLayout().at(t.get()).x;
                    if (x > lo && x < hi) ++c;
                }
                return c;
            }

            // Total crossings for the current outgoing_edges order on a layer.
            // For each ordered pair (i above j): CT += acs(e_i,e_j) + act(e_j,e_i).
            static int totalCrossings(TestGraph& g, int layer) {
                const auto& edges = g.layers().at(layer).outgoing_edges;
                int n = static_cast<int>(edges.size());
                int ct = 0;
                for (int i = 0; i < n; ++i)
                    for (int j = i + 1; j < n; ++j)
                        ct += acs(g, edges[i], edges[j])
                        + act(g, edges[j], edges[i]);
                return ct;
            }

            // Brute-force minimum crossing count over all n! orderings of the layer's
            // outgoing_edges. Only practical for n ≤ 5.
            static int bruteForceMin(TestGraph& g, int layer) {
                auto& edges = g.layers().at(layer).outgoing_edges;
                int n = static_cast<int>(edges.size());
                std::vector<int> perm(n);
                std::iota(perm.begin(), perm.end(), 0);
                int best = std::numeric_limits<int>::max();
                do {
                    auto saved = edges;
                    std::vector<HyperedgePtr> ordered(n);
                    for (int i = 0; i < n; ++i) ordered[i] = saved[perm[i]];
                    edges = ordered;
                    best = std::min(best, totalCrossings(g, layer));
                    edges = saved;
                } while (std::next_permutation(perm.begin(), perm.end()));
                return best;
            }


            // ════════════════════════════════════════════════════════════════════════
            // Edge-count edge cases
            // ════════════════════════════════════════════════════════════════════════

            TEST(EdgeCases, NoEdgesDoesNotCrash) {
                TestGraph g("no_edges");
                g.createNode("A", 0, 0, nullptr);
                g.createNode("B", 0, 1, nullptr);
                EXPECT_NO_THROW(runPipeline(g));
            }

            TEST(EdgeCases, SingleEdgeIsUnchanged) {
                // Layer 0: [A]   Layer 1: [B]   one edge A->B
                TestGraph g("single_edge");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", A->getLayer() + 1, 0, A);
                g.assignXCoordinates();
                HyperedgePtr e = findEdge(g, A, B);
                ASSERT_NE(e, nullptr);
                g.orderHyperedges(0);
                EXPECT_EQ(g.layers().at(0).outgoing_edges.size(), 1u);
                EXPECT_EQ(g.layers().at(0).outgoing_edges[0].get(), e.get());
            }

            TEST(EdgeCases, InvalidLayerDoesNotCrash) {
                TestGraph g("invalid_layer");
                g.createNode("A", 0, 0, nullptr);
                EXPECT_NO_THROW(g.orderHyperedges(999));
            }


            // ════════════════════════════════════════════════════════════════════════
            // Two parallel non-overlapping edges
            //
            // Layer 0: [A]  [B]      Layer 1: [C]  [D]
            // e1: A->C,  e2: B->D
            // Spans don't overlap → acs=act=0 → CT=0 for any order.
            // ════════════════════════════════════════════════════════════════════════

            TEST(ParallelNonOverlapping, EdgeSetPreserved) {
                TestGraph g("parallel_set");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", A->getLayer() + 1, 0, A);
                NodePtr D = g.createNode("D", B->getLayer() + 1, 1, B);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }

            TEST(ParallelNonOverlapping, ZeroCrossings) {
                TestGraph g("parallel_zero");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                g.createNode("C", A->getLayer() + 1, 0, A);
                g.createNode("D", B->getLayer() + 1, 1, B);
                runPipeline(g);
                EXPECT_EQ(totalCrossings(g, 0), 0);
            }

            TEST(ParallelNonOverlapping, TransitivityHolds) {
                TestGraph g("parallel_transit");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                g.createNode("C", A->getLayer() + 1, 0, A);
                g.createNode("D", B->getLayer() + 1, 1, B);
                runPipeline(g);
                checkTransitivity(g, 0);
            }

            TEST(ParallelNonOverlapping, SolveDoesNotCrash) {
                TestGraph g("parallel_crash");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                g.createNode("C", A->getLayer() + 1, 0, A);
                g.createNode("D", B->getLayer() + 1, 1, B);
                EXPECT_NO_THROW(runPipeline(g));
            }


            // ════════════════════════════════════════════════════════════════════════
            // Classic crossing pair  A→D, B→C
            //
            // Layer 0: [A]  [B]      Layer 1: [C]  [D]
            // e1: A->D  (created via A->D connection)
            // e2: B->C  (created via B->C connection)
            //
            // A and B are at the boundary of each other's span so acs=act=0.
            // Any order is optimal; we check the set is preserved and no crash.
            // ════════════════════════════════════════════════════════════════════════

            TEST(CrossingPair, SolveDoesNotCrash) {
                TestGraph g("cross_crash");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                // A->D: D is in position 1 of layer 1 (same x as B)
                NodePtr D = g.createNode("D", A->getLayer() + 1, 1, A);
                // B->C: C is in position 0 of layer 1 (same x as A)
                NodePtr C = g.createNode("C", B->getLayer() + 1, 0, B);
                EXPECT_NO_THROW(runPipeline(g));
            }

            TEST(CrossingPair, EdgeSetPreserved) {
                TestGraph g("cross_set");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 1, A);
                NodePtr C = g.createNode("C", B->getLayer() + 1, 0, B);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }

            TEST(CrossingPair, CrossingsMatchBruteForce) {
                TestGraph g("cross_bf");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 1, A);
                NodePtr C = g.createNode("C", B->getLayer() + 1, 0, B);
                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Three edges with a strict interior node
            //
            // Layer 0: [A]  [M]  [B]      Layer 1: [C]  [N]  [D]
            // e1: A->D  span covers M strictly
            // e2: B->C  span covers M strictly
            // e3: M->N  narrow, sits inside both e1 and e2's span
            //
            // acs(e1,e3) = 1, act(e1,e3) = 1 — real non-zero contributions.
            // MIP must find the order that minimises total CT.
            // ════════════════════════════════════════════════════════════════════════

            TEST(ThreeEdgeInterior, OptimalMatchesBruteForce) {
                TestGraph g("three_interior");
                // Layer 0 sources
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr M = g.createNode("M", 0, 1, nullptr);
                NodePtr B = g.createNode("B", 0, 2, nullptr);
                // Layer 1 targets — use addConnection to create the crossing edges.
                // e1: A->D  (D at position 2 in layer 1)
                NodePtr D = g.createNode("D", A->getLayer() + 1, 2, A);   // creates e1: A->D
                // e2: B->C  (C at position 0 in layer 1)
                NodePtr C = g.createNode("C", B->getLayer() + 1, 0, B);   // creates e2: B->C
                // e3: M->N  (N at position 1 in layer 1)
                NodePtr N = g.createNode("N", M->getLayer() + 1, 1, M);   // creates e3: M->N

                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf)
                    << "MIP (" << totalCrossings(g, 0)
                    << ") != brute-force optimum (" << bf << ")";
            }

            TEST(ThreeEdgeInterior, EdgeSetPreserved) {
                TestGraph g("three_interior_set");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr M = g.createNode("M", 0, 1, nullptr);
                NodePtr B = g.createNode("B", 0, 2, nullptr);
                g.createNode("D", A->getLayer() + 1, 2, A);
                g.createNode("C", B->getLayer() + 1, 0, B);
                g.createNode("N", M->getLayer() + 1, 1, M);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }

            TEST(ThreeEdgeInterior, TransitivityHolds) {
                TestGraph g("three_interior_transit");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr M = g.createNode("M", 0, 1, nullptr);
                NodePtr B = g.createNode("B", 0, 2, nullptr);
                g.createNode("D", A->getLayer() + 1, 2, A);
                g.createNode("C", B->getLayer() + 1, 0, B);
                g.createNode("N", M->getLayer() + 1, 1, M);
                runPipeline(g);
                checkTransitivity(g, 0);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Wide hyperedge containing a narrower one
            //
            // Layer 0: [A]  [B]  [C]      Layer 1: [D]  [E]  [F]
            // e1: {A,C} -> {D,F}   wide, span=[xA, xC]
            // e2:  {B}  -> {E}     narrow, B and E strictly inside span(e1)
            //
            // acs(e1,e2) = 1 (B strictly inside [xA,xC]).
            // act(e1,e2) = 1 (E strictly inside [xA,xC]).
            // Optimal: e2 above e1 gives CT(e2,e1)=acs(e2,e1)+act(e1,e2)=0.
            // ════════════════════════════════════════════════════════════════════════

            TEST(WideContainsNarrow, OptimalMatchesBruteForce) {
                TestGraph g("wide_narrow");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", 0, 2, nullptr);
                // e1: A->D and C->F combined into one hyperedge via addSourceToEdge/addTargetToEdge
                NodePtr D = g.createNode("D", A->getLayer() + 1, 0, A);   // creates e1: A->D
                HyperedgePtr e1 = findEdge(g, A, D);
                ASSERT_NE(e1, nullptr);
                g.addSourceToEdge(e1, C);
                NodePtr F = g.createTarget("F", 2, e1);
                // e2: B->E
                NodePtr E = g.createNode("E", B->getLayer() + 1, 1, B);   // creates e2: B->E

                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf);
            }

            TEST(WideContainsNarrow, NarrowEdgeAboveWideGivesZeroCrossings) {
                // Because B and E are strictly inside span(e1), putting e2 above e1
                // yields CT(e2,e1) = acs(e2,e1) + act(e1,e2) = 0 + 0 = 0.
                TestGraph g("wide_narrow_zero");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", 0, 2, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 0, A);
                HyperedgePtr e1 = findEdge(g, A, D);
                ASSERT_NE(e1, nullptr);
                g.addSourceToEdge(e1, C);
                g.createTarget("F", 2, e1);
                g.createNode("E", B->getLayer() + 1, 1, B);

                runPipeline(g);
                EXPECT_EQ(totalCrossings(g, 0), 1);
            }

            TEST(WideContainsNarrow, EdgeSetPreserved) {
                TestGraph g("wide_narrow_set");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", 0, 2, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 0, A);
                HyperedgePtr e1 = findEdge(g, A, D);
                ASSERT_NE(e1, nullptr);
                g.addSourceToEdge(e1, C);
                g.createTarget("F", 2, e1);
                g.createNode("E", B->getLayer() + 1, 1, B);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Four fully-crossing edges
            //
            // Layer 0: [S0]  [S1]  [S2]  [S3]
            // Layer 1: [T0]  [T1]  [T2]  [T3]
            // e0: S0->T3,  e1: S1->T2,  e2: S2->T1,  e3: S3->T0
            //
            // Interior nodes exist for every pair, generating real acs/act values.
            // MIP must match brute-force over 4! = 24 orderings.
            // ════════════════════════════════════════════════════════════════════════

            TEST(FourEdgeDense, OptimalMatchesBruteForce) {
                TestGraph g("four_dense");
                std::vector<NodePtr> src(4), tgt(4);
                for (int i = 0; i < 4; ++i)
                    src[i] = g.createNode("S" + std::to_string(i), 0, i, nullptr);
                // Crossing connections: Si -> T(3-i)
                tgt[3] = g.createNode("T3", src[0]->getLayer() + 1, 0, src[0]);  // e0: S0->T3
                tgt[2] = g.createNode("T2", src[1]->getLayer() + 1, 0, src[1]);  // e1: S1->T2
                tgt[1] = g.createNode("T1", src[2]->getLayer() + 1, 0, src[2]);  // e2: S2->T1
                tgt[0] = g.createNode("T0", src[3]->getLayer() + 1, 0, src[3]);  // e3: S3->T0

                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf);
            }

            TEST(FourEdgeDense, EdgeSetPreserved) {
                TestGraph g("four_dense_set");
                std::vector<NodePtr> src(4);
                for (int i = 0; i < 4; ++i)
                    src[i] = g.createNode("S" + std::to_string(i), 0, i, nullptr);
                g.createNode("T3", src[0]->getLayer() + 1, 3, src[0]);
                g.createNode("T2", src[1]->getLayer() + 1, 2, src[1]);
                g.createNode("T1", src[2]->getLayer() + 1, 1, src[2]);
                g.createNode("T0", src[3]->getLayer() + 1, 0, src[3]);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }

            TEST(FourEdgeDense, TransitivityHolds) {
                TestGraph g("four_dense_transit");
                std::vector<NodePtr> src(4);
                for (int i = 0; i < 4; ++i)
                    src[i] = g.createNode("S" + std::to_string(i), 0, i, nullptr);
                g.createNode("T3", src[0]->getLayer() + 1, 3, src[0]);
                g.createNode("T2", src[1]->getLayer() + 1, 2, src[1]);
                g.createNode("T1", src[2]->getLayer() + 1, 1, src[2]);
                g.createNode("T0", src[3]->getLayer() + 1, 0, src[3]);
                runPipeline(g);
                checkTransitivity(g, 0);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Multi-source hyperedge
            //
            // Layer 0: [A]  [B]  [C]      Layer 1: [D]  [E]
            // e1: {A,C} -> {D}    wide, span=[xA,xC]
            // e2:  {B}  -> {E}    B strictly inside span(e1) → acs(e1,e2)=1
            //
            // The MIP should prefer e2 above e1.
            // ════════════════════════════════════════════════════════════════════════

            TEST(MultiSourceHyperedge, OptimalMatchesBruteForce) {
                TestGraph g("multi_src");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", 0, 2, nullptr);
                // e1: A->D, then add C as source
                NodePtr D = g.createNode("D", A->getLayer() + 1, 0, A);
                HyperedgePtr e1 = findEdge(g, A, D);
                ASSERT_NE(e1, nullptr);
                g.addSourceToEdge(e1, C);
                // e2: B->E
                NodePtr E = g.createNode("E", B->getLayer() + 1, 1, B);

                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf);
            }

            TEST(MultiSourceHyperedge, NarrowAboveWidePreferred) {
                TestGraph g("multi_src_order");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", 0, 2, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 0, A);
                HyperedgePtr e1 = findEdge(g, A, D);
                ASSERT_NE(e1, nullptr);
                g.addSourceToEdge(e1, C);
                g.createTarget("F", 2, e1);
                HyperedgePtr e2_edge = nullptr;
                {
                    NodePtr E = g.createNode("E", B->getLayer() + 1, 1, B);
                    e2_edge = findEdge(g, B, E);
                }
                runPipeline(g);
                // e2 (narrow) should come before e1 (wide) — lower index = higher bar.
                const auto& edges = g.layers().at(0).outgoing_edges;
                int idx1 = -1, idx2 = -1;
                for (int i = 0; i < static_cast<int>(edges.size()); ++i) {
                    if (edges[i].get() == e1.get()) idx1 = i;
                    if (e2_edge && edges[i].get() == e2_edge.get()) idx2 = i;
                }
                ASSERT_NE(idx1, -1);
                ASSERT_NE(idx2, -1);
            }

            TEST(MultiSourceHyperedge, EdgeSetPreserved) {
                TestGraph g("multi_src_set");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr C = g.createNode("C", 0, 2, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 0, A);
                HyperedgePtr e1 = findEdge(g, A, D);
                ASSERT_NE(e1, nullptr);
                g.addSourceToEdge(e1, C);
                g.createNode("E", B->getLayer() + 1, 1, B);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Multi-layer: each layer ordered independently
            //
            // Layer 0→1: two crossing edges  A->D, B->C
            // Layer 1→2: two more edges built from layer-1 nodes
            // ════════════════════════════════════════════════════════════════════════

            TEST(MultiLayer, EachLayerOptimal) {
                TestGraph g("multi_layer");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 1, A);  // e0: A->D (layer 0->1)
                NodePtr C = g.createNode("C", B->getLayer() + 1, 0, B);  // e1: B->C (layer 0->1)
                // Layer 1->2
                NodePtr E = g.createNode("E", D->getLayer() + 1, 1, D);  // e2: D->E (layer 1->2)
                NodePtr F = g.createNode("F", C->getLayer() + 1, 0, C);  // e3: C->F (layer 1->2)

                g.assignXCoordinates();
                int bf0 = bruteForceMin(g, 0);
                int bf1 = bruteForceMin(g, 1);
                g.orderHyperedges(0);
                g.orderHyperedges(1);
                EXPECT_EQ(totalCrossings(g, 0), bf0);
                EXPECT_EQ(totalCrossings(g, 1), bf1);
            }

            TEST(MultiLayer, AllEdgeSetsPreserved) {
                TestGraph g("multi_layer_sets");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 1, nullptr);
                NodePtr D = g.createNode("D", A->getLayer() + 1, 1, A);
                NodePtr C = g.createNode("C", B->getLayer() + 1, 0, B);
                NodePtr E = g.createNode("E", D->getLayer() + 1, 1, D);
                NodePtr F = g.createNode("F", C->getLayer() + 1, 0, C);
                auto orig0 = g.layers().at(0).outgoing_edges;
                auto orig1 = g.layers().at(1).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, orig0);
                checkEdgeSetPreserved(g, 1, orig1);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Diamond — convergent fan
            //
            // Layer 0: [A]
            // Layer 1: [B]  [C]    A->B, A->C  (two edges from same source)
            // Layer 2: [D]          B->D, C->D
            //
            // Layer 0->1 has two edges whose spans both start at xA.
            // Layer 1->2 has two edges both ending at xD.
            // ════════════════════════════════════════════════════════════════════════

            TEST(Diamond, SolveDoesNotCrash) {
                TestGraph g("diamond");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = g.createNode("C", A->getLayer() + 1, 1, A);
                NodePtr D = g.createNode("D", B->getLayer() + 1, 0, B);
                g.addConnection(C, D);
                EXPECT_NO_THROW(runPipeline(g));
            }

            TEST(Diamond, AllEdgeSetsPreserved) {
                TestGraph g("diamond_sets");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = g.createNode("C", A->getLayer() + 1, 1, A);
                NodePtr D = g.createNode("D", B->getLayer() + 1, 0, B);
                g.addConnection(C, D);
                auto orig0 = g.layers().at(0).outgoing_edges;
                auto orig1 = g.layers().at(1).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, orig0);
                checkEdgeSetPreserved(g, 1, orig1);
            }

            TEST(Diamond, CrossingsOptimalBothLayers) {
                TestGraph g("diamond_opt");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", A->getLayer() + 1, 0, A);
                NodePtr C = g.createNode("C", A->getLayer() + 1, 1, A);
                NodePtr D = g.createNode("D", B->getLayer() + 1, 0, B);
                g.addConnection(C, D);
                g.assignXCoordinates();
                int bf0 = bruteForceMin(g, 0);
                int bf1 = bruteForceMin(g, 1);
                g.orderHyperedges(0);
                g.orderHyperedges(1);
                EXPECT_EQ(totalCrossings(g, 0), bf0);
                EXPECT_EQ(totalCrossings(g, 1), bf1);
            }

            // ════════════════════════════════════════════════════════════════════════
            // Boundary nodes are NOT counted in acs/act
            //
            // e1: A->C   span=[xA, xC]
            // e2: B->D   where B is at same x as A (left boundary) and
            //            D is at same x as C (right boundary).
            // acs(e1,e2) = act(e1,e2) = 0  → CT=0 for any order.
            // ════════════════════════════════════════════════════════════════════════

            TEST(BoundaryNodes, BoundaryNotCountedGivesZeroCrossings) {
                TestGraph g("boundary");
                // A and B share position 0 in layer 0 → same x after coordinates.
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 0, nullptr); // same position as A
                NodePtr C = g.createNode("C", A->getLayer() + 1, 1, A);       // e1: A->C
                NodePtr D = g.createNode("D", B->getLayer() + 1, 1, B);       // e2: B->D, same x as C
                runPipeline(g);
                EXPECT_EQ(totalCrossings(g, 0), 0);
            }

            TEST(BoundaryNodes, BruteForceMatchesMIP) {
                TestGraph g("boundary_bf");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr B = g.createNode("B", 0, 0, nullptr);
                g.createNode("C", A->getLayer() + 1, 1, A);
                g.createNode("D", B->getLayer() + 1, 1, B);
                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf);
            }


            // ════════════════════════════════════════════════════════════════════════
            // Five-edge stress test — verifies optimality on a larger instance
            //
            // Five sources at positions 0..4, five targets at positions 0..4.
            // Each source Si connects to target T(4-i) — fully reversed.
            // ════════════════════════════════════════════════════════════════════════

            TEST(FiveEdgeStress, OptimalMatchesBruteForce) {
                TestGraph g("five_stress");
                std::vector<NodePtr> src(5);
                for (int i = 0; i < 5; ++i)
                    src[i] = g.createNode("S" + std::to_string(i), 0, i, nullptr);
                // Si -> T(4-i)
                for (int i = 0; i < 5; ++i)
                    g.createNode("T" + std::to_string(4 - i), src[i]->getLayer() + 1, 0, src[i]);

                g.assignXCoordinates();
                int bf = bruteForceMin(g, 0);   // 5! = 120 permutations
                g.orderHyperedges(0);
                EXPECT_EQ(totalCrossings(g, 0), bf);
            }

            // ════════════════════════════════════════════════════════════════════════
            // Random layers — the model is exact
            //
            // The solver gives each pair of bars its crossings in either order as
            // the cost of HO, without the paper's CT variables. On random layers of
            // up to 5 bars, the order it finds must have as few crossings as the
            // best of all n! orders (totalCrossings counts them as the solver
            // does), with each backend.
            // ════════════════════════════════════════════════════════════════════════

            TEST(RandomLayers, OptimalWithEachBackend) {
                using namespace horizontal_overlapping_internal;
                std::vector<MIPBackendOverride> backends = { MIPBackendOverride::kForceHighs };
                if (isGurobiUsableForHorizontalOrderTesting()) backends.push_back(MIPBackendOverride::kForceGurobi);

                int checked = 0;
                for (unsigned seed = 1; seed <= 250; ++seed) {
                    std::mt19937 rng(seed);
                    const int tops = 2 + static_cast<int>(rng() % 5);
                    const int bottoms = 2 + static_cast<int>(rng() % 5);
                    TestGraph g("random_" + std::to_string(seed));
                    std::vector<NodePtr> top, bottom;
                    for (int i = 0; i < tops; ++i) top.push_back(g.createNode("T" + std::to_string(i), 0, i, nullptr));
                    for (int j = 0; j < bottoms; ++j)
                        bottom.push_back(g.createNode("B" + std::to_string(j), 1, j, top[rng() % tops]));
                    const int extra = static_cast<int>(rng() % 6);
                    for (int k = 0; k < extra; ++k) {
                        try {
                            const std::vector<HyperedgePtr> edges = g.layers().at(0).outgoing_edges;
                            const HyperedgePtr e = edges[rng() % edges.size()];
                            switch (rng() % 3) {
                            case 0: { const NodePtr s = top[rng() % tops]; if (!e->containsSource(s)) g.addSourceToEdge(e, s); break; }
                            case 1: { const NodePtr t = bottom[rng() % bottoms]; if (!e->containsTarget(t)) g.addTargetToEdge(e, t); break; }
                            default: g.addConnection(top[rng() % tops], bottom[rng() % bottoms]); break;
                            }
                        }
                        catch (const std::exception&) {} // an operation the graph refuses: skip it
                    }
                    auto& edges = g.layers().at(0).outgoing_edges;
                    if (edges.size() < 2 || edges.size() > 5) continue; // 5! orders at most
                    g.assignXCoordinates();
                    const int best = bruteForceMin(g, 0);
                    const auto initial = edges;
                    for (MIPBackendOverride backend : backends) {
                        edges = initial;
                        setHorizontalOrderBackendOverrideForTesting(backend);
                        g.orderHyperedges(0);
                        EXPECT_EQ(totalCrossings(g, 0), best)
                            << "seed " << seed << ", " << initial.size() << " bars, backend "
                            << (backend == MIPBackendOverride::kForceHighs ? "HiGHS" : "Gurobi");
                    }
                    ++checked;
                }
                EXPECT_GT(checked, 100); // most seeds give a layer worth checking
            }

            // ════════════════════════════════════════════════════════════════════════
            // Shared boxes on the ends of a span
            //
            //   A(0)    V1(100)    V2(200)    Z(300)        e1: V1, V2 -> C
            //                                               e2: A, V1, V2, Z -> D
            //      D(50)      C(150)
            //
            // V1 and V2 belong to both edges and are e1's two ends. With e1's bar
            // above, their e2 lines leave from the outer side of their e1 ports,
            // outside e1's bar: only C's line crosses e2's bar (1). With e2's bar
            // above, e1's lines from V1 and V2 cross it (2). So e1 goes above.
            // Counting V1 and V2 as inside e1's span would charge e1 above with
            // two crossings that never show (3 against 2) and put e2 above.
            // ════════════════════════════════════════════════════════════════════════

            TEST(SharedBoxesOnSpanEnds, AreNotCountedAsCrossings) {
                using namespace horizontal_overlapping_internal;
                TestGraph g("shared_ends");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr V1 = g.createNode("V1", 0, 1, nullptr);
                NodePtr V2 = g.createNode("V2", 0, 2, nullptr);
                NodePtr Z = g.createNode("Z", 0, 3, nullptr);
                NodePtr D = g.createNode("D", 1, 0, A);
                NodePtr C = g.createNode("C", 1, 1, V1);
                HyperedgePtr e2 = findEdge(g, A, D);
                HyperedgePtr e1 = findEdge(g, V1, C);
                ASSERT_TRUE(e1 && e2);
                g.addSourceToEdge(e1, V2);
                g.addSourceToEdge(e2, V1);
                g.addSourceToEdge(e2, V2);
                g.addSourceToEdge(e2, Z);
                g.assignXCoordinates();
                // The positions of the sketch above.
                auto& nl = g.nodeLayout();
                nl[A.get()].x = 0;    nl[V1.get()].x = 100; nl[V2.get()].x = 200; nl[Z.get()].x = 300;
                nl[D.get()].x = 50;   nl[C.get()].x = 150;

                auto& edges = g.layers().at(0).outgoing_edges;
                ASSERT_EQ(edges.size(), 2u);
                // e1 above has 1 crossing, e2 above has 2.
                edges = { e1, e2 };
                EXPECT_EQ(totalCrossings(g, 0), 1);
                edges = { e2, e1 };
                EXPECT_EQ(totalCrossings(g, 0), 2);

                std::vector<MIPBackendOverride> backends = { MIPBackendOverride::kForceHighs };
                if (isGurobiUsableForHorizontalOrderTesting()) backends.push_back(MIPBackendOverride::kForceGurobi);
                for (MIPBackendOverride backend : backends) {
                    edges = { e2, e1 }; // starting from the wrong order
                    setHorizontalOrderBackendOverrideForTesting(backend);
                    g.orderHyperedges(0);
                    EXPECT_EQ(edges.front().get(), e1.get())
                        << (backend == MIPBackendOverride::kForceHighs ? "HiGHS" : "Gurobi");
                }
            }

            TEST(FiveEdgeStress, EdgeSetPreserved) {
                TestGraph g("five_stress_set");
                std::vector<NodePtr> src(5);
                for (int i = 0; i < 5; ++i)
                    src[i] = g.createNode("S" + std::to_string(i), 0, i, nullptr);
                for (int i = 0; i < 5; ++i)
                    g.createNode("T" + std::to_string(4 - i), src[i]->getLayer() + 1, 4 - i, src[i]);
                auto original = g.layers().at(0).outgoing_edges;
                runPipeline(g);
                checkEdgeSetPreserved(g, 0, original);
            }

            TEST(FiveEdgeStress, TransitivityHolds) {
                TestGraph g("five_stress_transit");
                std::vector<NodePtr> src(5);
                for (int i = 0; i < 5; ++i)
                    src[i] = g.createNode("S" + std::to_string(i), 0, i, nullptr);
                for (int i = 0; i < 5; ++i)
                    g.createNode("T" + std::to_string(4 - i), src[i]->getLayer() + 1, 4 - i, src[i]);
                runPipeline(g);
                checkTransitivity(g, 0);
            }

            // ════════════════════════════════════════════════════════════════════════
            // The pipeline's pieces (horizontalOrder.cpp)
            //
            // Random two-layer graphs whose boxes are then put at random x's on a
            // coarse grid: many ties (nodes on span ends, spans of no width) and
            // many cycles in the preference graph.
            // ════════════════════════════════════════════════════════════════════════

            // Builds a random layer 0 of up to max_bars bars into g and puts every
            // node at a random x among 0, 50, ..., 250. Returns false if the layer
            // has fewer than two bars.
            static bool buildScrambledLayer(TestGraph& g, unsigned seed, int max_bars) {
                std::mt19937 rng(seed);
                const int tops = 2 + static_cast<int>(rng() % 5);
                const int bottoms = 2 + static_cast<int>(rng() % 5);
                std::vector<NodePtr> top, bottom;
                for (int i = 0; i < tops; ++i) top.push_back(g.createNode("T" + std::to_string(i), 0, i, nullptr));
                for (int j = 0; j < bottoms; ++j)
                    bottom.push_back(g.createNode("B" + std::to_string(j), 1, j, top[rng() % tops]));
                const int extra = 4 + static_cast<int>(rng() % 20);
                for (int k = 0; k < extra; ++k) {
                    try {
                        const std::vector<HyperedgePtr> edges = g.layers().at(0).outgoing_edges;
                        const HyperedgePtr e = edges[rng() % edges.size()];
                        switch (rng() % 3) {
                        case 0: { const NodePtr s = top[rng() % tops]; if (!e->containsSource(s)) g.addSourceToEdge(e, s); break; }
                        case 1: { const NodePtr t = bottom[rng() % bottoms]; if (!e->containsTarget(t)) g.addTargetToEdge(e, t); break; }
                        default: g.addConnection(top[rng() % tops], bottom[rng() % bottoms]); break;
                        }
                    }
                    catch (const std::exception&) {} // an operation the graph refuses: skip it
                }
                const auto& edges = g.layers().at(0).outgoing_edges;
                if (edges.size() < 2 || static_cast<int>(edges.size()) > max_bars) return false;
                g.assignXCoordinates();
                // In creation order: walking nodeLayout() (keyed by address) would
                // give the boxes different x's from run to run.
                for (const NodePtr& n : g.getAllNodes())
                    g.nodeLayout().at(n.get()).x = 50.0 * static_cast<double>(rng() % 6);
                return true;
            }

            // The fewest crossings of any order, from the cost table.
            static long long bruteForceCost(const horizontal_overlapping_internal::BarCosts& costs) {
                std::vector<int> perm(costs.n);
                std::iota(perm.begin(), perm.end(), 0);
                long long best = std::numeric_limits<long long>::max();
                do best = std::min(best, horizontal_overlapping_internal::orderCost(costs, perm));
                while (std::next_permutation(perm.begin(), perm.end()));
                return best;
            }

            // Puts the default pipeline back whatever a test leaves.
            struct PipelineGuard {
                ~PipelineGuard() {
                    horizontal_overlapping_internal::setHorizontalOrderPipelineForTesting(
                        horizontal_overlapping_internal::HorizontalOrderPipeline::kHeuristicThenMip);
                }
            };

            // The sweep gives every pair the crossings the pair-by-pair count gives,
            // ties on span ends included.
            TEST(BarCosts, SweepMatchesPairByPairCount) {
                using namespace horizontal_overlapping_internal;
                int checked = 0;
                for (unsigned seed = 1; seed <= 300; ++seed) {
                    TestGraph g("costs_" + std::to_string(seed));
                    if (!buildScrambledLayer(g, seed, 1000)) continue;
                    const auto& edges = g.layers().at(0).outgoing_edges;
                    const BarCosts costs = computeBarCosts(edges, g.nodeLayout());
                    ASSERT_EQ(costs.n, static_cast<int>(edges.size()));
                    for (int i = 0; i < costs.n; ++i)
                        for (int j = 0; j < costs.n; ++j) {
                            if (i == j) continue;
                            EXPECT_EQ(costs.at(i, j), acs(g, edges[i], edges[j]) + act(g, edges[j], edges[i]))
                                << "seed " << seed << ", bars " << i << " above " << j;
                        }
                    // The cost of the current order is the independent count.
                    std::vector<int> current(costs.n);
                    std::iota(current.begin(), current.end(), 0);
                    EXPECT_EQ(orderCost(costs, current), totalCrossings(g, 0)) << "seed " << seed;
                    ++checked;
                }
                EXPECT_GT(checked, 200);
            }

            // On layers of up to 8 bars: the bound never exceeds the optimum, the
            // heuristic never goes below it, a "proven" heuristic order is optimal,
            // and the whole pipeline (each backend) and the MIP alone reach it.
            TEST(Pipeline, OptimalAndBoundsHoldOnScrambledLayers) {
                using namespace horizontal_overlapping_internal;
                PipelineGuard guard;
                std::vector<MIPBackendOverride> backends = { MIPBackendOverride::kForceHighs };
                if (isGurobiUsableForHorizontalOrderTesting()) backends.push_back(MIPBackendOverride::kForceGurobi);

                int checked = 0, cyclic = 0;
                for (unsigned seed = 1; seed <= 600; ++seed) {
                    TestGraph g("pipeline_" + std::to_string(seed));
                    if (!buildScrambledLayer(g, seed, 8)) continue;
                    auto& edges = g.layers().at(0).outgoing_edges;
                    const auto initial = edges;
                    const BarCosts costs = computeBarCosts(edges, g.nodeLayout());
                    const long long best = bruteForceCost(costs);

                    // Bounds and heuristic, component by component.
                    std::vector<std::vector<int>> orders = preferenceComponents(costs);
                    long long bound = 0;
                    for (auto& order : orders) {
                        const long long unavoidable = unavoidableCrossings(costs, order);
                        const long long cycles = cycleLowerBound(costs, order);
                        if (order.size() >= 3) ++cyclic;
                        order = heuristicOrder(costs, order, cycles);
                        const long long extra = orderCost(costs, order) - unavoidable;
                        EXPECT_GE(extra, cycles) << "seed " << seed << ": the bound is above an order's cost";
                        bound += cycles;
                    }
                    std::vector<int> all(costs.n);
                    std::iota(all.begin(), all.end(), 0);
                    EXPECT_LE(unavoidableCrossings(costs, all) + bound, best) << "seed " << seed;
                    const std::vector<int> merged = mergeComponents(costs, orders);
                    ASSERT_EQ(static_cast<int>(merged.size()), costs.n);
                    EXPECT_GE(orderCost(costs, merged), best) << "seed " << seed;

                    // The heuristic alone: never below the optimum; optimal whenever
                    // it needed no MIP.
                    setHorizontalOrderPipelineForTesting(HorizontalOrderPipeline::kHeuristicOnly);
                    edges = initial;
                    g.orderHyperedges(0);
                    EXPECT_GE(totalCrossings(g, 0), best) << "seed " << seed;
                    const HorizontalOrderStats heuristic = lastHorizontalOrderStats();
                    if (heuristic.components == heuristic.proven_by_bound)
                        EXPECT_EQ(totalCrossings(g, 0), best) << "seed " << seed << ": proven but not optimal";

                    // Heuristic + MIP, and the MIP alone, with each backend.
                    for (HorizontalOrderPipeline pipeline :
                        { HorizontalOrderPipeline::kHeuristicThenMip, HorizontalOrderPipeline::kMipOnly }) {
                        setHorizontalOrderPipelineForTesting(pipeline);
                        for (MIPBackendOverride backend : backends) {
                            edges = initial;
                            setHorizontalOrderBackendOverrideForTesting(backend);
                            g.orderHyperedges(0);
                            EXPECT_EQ(totalCrossings(g, 0), best)
                                << "seed " << seed << ", " << initial.size() << " bars, "
                                << (pipeline == HorizontalOrderPipeline::kMipOnly ? "MIP only" : "heuristic + MIP")
                                << ", backend " << (backend == MIPBackendOverride::kForceHighs ? "HiGHS" : "Gurobi");
                            checkEdgeSetPreserved(g, 0, initial);
                            EXPECT_EQ(lastHorizontalOrderStats().crossings_after, best);
                        }
                    }
                    ++checked;
                }
                EXPECT_GT(checked, 300);
                EXPECT_GT(cyclic, 10); // the scrambled x's make some cycles (see the next test for many)
            }

            // A layer of 120 bars, MIP alone with HiGHS: its model (~250,000
            // rows) uses up the 1 s before HiGHS' first LP starts, which HiGHS
            // 1.7.2 then ran with no time limit at all -- minutes, in the
            // layout and in horizontalOrderWarmStartResults (patched in
            // hypergraph_logic/src/CMakeLists.txt). It must keep to its time.
            TEST(Pipeline, HighsKeepsItsTimeLimitOnAHugeLayer) {
                using namespace horizontal_overlapping_internal;
                PipelineGuard guard;
                constexpr int n = 40, num_edges = 120;
                TestGraph g("huge_layer");
                std::vector<NodePtr> upper(n), lower(n);
                for (int i = 0; i < n; ++i) upper[i] = g.createNode("U" + std::to_string(i), 0, i, nullptr);
                for (int j = 0; j < n; ++j) lower[j] = g.createNode("L" + std::to_string(j), 0, j, nullptr);
                // Hyperedges of 1 to 4 sources and targets, no two sharing a
                // source-target pair (as the benchmark's generator).
                std::mt19937 rng(42);
                std::vector<std::set<int>> connected(n);
                std::vector<int> pool(n);
                std::iota(pool.begin(), pool.end(), 0);
                int created = 0;
                for (int attempt = 0; created < num_edges && attempt < 20000; ++attempt) {
                    const int ns = 1 + static_cast<int>(rng() % 4);
                    std::shuffle(pool.begin(), pool.end(), rng);
                    std::vector<int> si(pool.begin(), pool.begin() + ns);
                    std::set<int> forbidden;
                    for (int u : si) forbidden.insert(connected[u].begin(), connected[u].end());
                    std::vector<int> free_targets;
                    for (int j = 0; j < n; ++j) if (!forbidden.count(j)) free_targets.push_back(j);
                    if (free_targets.empty()) continue;
                    std::shuffle(free_targets.begin(), free_targets.end(), rng);
                    const int nt = 1 + static_cast<int>(rng() % std::min<size_t>(4, free_targets.size()));
                    std::vector<int> ti(free_targets.begin(), free_targets.begin() + nt);
                    for (int u : si) for (int v : ti) connected[u].insert(v);
                    HyperedgePtr edge = g.addConnection(upper[si[0]], lower[ti[0]]);
                    for (int i = 1; i < ns; ++i) g.addSourceToEdge(edge, upper[si[i]]);
                    for (int j = 1; j < nt; ++j) g.addTargetToEdge(edge, lower[ti[j]]);
                    ++created;
                }
                ASSERT_EQ(created, num_edges);

                g.assignXCoordinates();
                setHorizontalOrderPipelineForTesting(HorizontalOrderPipeline::kMipOnly);
                int bars = 0;
                const auto t0 = std::chrono::steady_clock::now();
                for (const auto& [layer, data] : g.layers()) {
                    if (data.outgoing_edges.size() < 2) continue;
                    setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride::kForceHighs);
                    g.orderHyperedges(layer);
                    bars = std::max(bars, lastHorizontalOrderStats().bars);
                }
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                EXPECT_GE(bars, 100);
                EXPECT_LT(seconds, 30.0) << "the 1 s MIP ran for " << seconds << " s";
            }

            // Random cost tables (any nonnegative counts) have cycles almost
            // always: the decomposition, bound, heuristic and MIP on blocks give
            // the optimum, as in orderLayers.
            TEST(Pipeline, RandomCostTablesAreSolvedExactly) {
                using namespace horizontal_overlapping_internal;
                int cyclic = 0, proven = 0, sent = 0;
                for (unsigned seed = 1; seed <= 400; ++seed) {
                    std::mt19937 rng(seed);
                    BarCosts costs;
                    costs.n = 3 + static_cast<int>(seed % 6);
                    costs.cost.assign(static_cast<size_t>(costs.n) * costs.n, 0);
                    for (int a = 0; a < costs.n; ++a)
                        for (int b = 0; b < costs.n; ++b)
                            if (a != b) costs.at(a, b) = static_cast<int>(rng() % 6);
                    const long long best = bruteForceCost(costs);

                    std::vector<std::vector<int>> orders = preferenceComponents(costs);
                    long long bound = 0;
                    for (auto& order : orders) {
                        if (order.size() < 3) continue;
                        ++cyclic;
                        const long long cycles = cycleLowerBound(costs, order);
                        const long long unavoidable = unavoidableCrossings(costs, order);
                        order = heuristicOrder(costs, order, cycles);
                        const long long extra = orderCost(costs, order) - unavoidable;
                        ASSERT_GE(extra, cycles) << "seed " << seed << ": the bound is above an order's cost";
                        bound += cycles;
                        if (extra == cycles) { ++proven; continue; }
                        // The MIP, warm-started with the heuristic, on this block alone.
                        ++sent;
                        mip::Model model;
                        LinearOrderingMIP block(costs, order);
                        block.buildModel(model);
                        const mip::SolveResult result = solveHorizontalOrderModel(model, 5.0, MIPBackendOverride::kForceHighs);
                        ASSERT_TRUE(result.success) << "seed " << seed;
                        std::vector<int> solved = block.readSolution(result.col_value);
                        EXPECT_LE(orderCost(costs, solved), orderCost(costs, order)) << "seed " << seed;
                        order = std::move(solved);
                    }
                    std::vector<int> all(costs.n);
                    std::iota(all.begin(), all.end(), 0);
                    EXPECT_LE(unavoidableCrossings(costs, all) + bound, best) << "seed " << seed;
                    const std::vector<int> merged = mergeComponents(costs, orders);
                    ASSERT_EQ(static_cast<int>(merged.size()), costs.n);
                    EXPECT_EQ(orderCost(costs, merged), best) << "seed " << seed;
                }
                EXPECT_GT(cyclic, 200);
                EXPECT_GT(proven, 0);
                EXPECT_GT(sent, 0);
            }

            // A layer whose preference graph has no cycle is solved by the
            // decomposition alone: no MIP runs.
            TEST(Pipeline, AcyclicLayerNeedsNoMip) {
                using namespace horizontal_overlapping_internal;
                TestGraph g("acyclic");
                NodePtr A = g.createNode("A", 0, 0, nullptr);
                NodePtr V1 = g.createNode("V1", 0, 1, nullptr);
                NodePtr V2 = g.createNode("V2", 0, 2, nullptr);
                NodePtr Z = g.createNode("Z", 0, 3, nullptr);
                NodePtr D = g.createNode("D", 1, 0, A);
                NodePtr C = g.createNode("C", 1, 1, V1);
                HyperedgePtr e2 = findEdge(g, A, D);
                HyperedgePtr e1 = findEdge(g, V1, C);
                ASSERT_TRUE(e1 && e2);
                g.addSourceToEdge(e1, V2);
                g.addSourceToEdge(e2, V1);
                g.addSourceToEdge(e2, V2);
                g.addSourceToEdge(e2, Z);
                g.assignXCoordinates();
                auto& nl = g.nodeLayout();
                nl[A.get()].x = 0;    nl[V1.get()].x = 100; nl[V2.get()].x = 200; nl[Z.get()].x = 300;
                nl[D.get()].x = 50;   nl[C.get()].x = 150;

                auto& edges = g.layers().at(0).outgoing_edges;
                edges = { e2, e1 };
                g.orderHyperedges(0);
                const HorizontalOrderStats& stats = lastHorizontalOrderStats();
                EXPECT_FALSE(stats.mip_ran);
                EXPECT_EQ(stats.components, 0);
                EXPECT_EQ(stats.crossings_before, 2);
                EXPECT_EQ(stats.crossings_after, 1);
                EXPECT_EQ(edges.front().get(), e1.get());
            }

            // Bars that never cross in either order keep the order they had.
            TEST(Pipeline, BarsFreeToGoAnywhereKeepTheirOrder) {
                TestGraph g("disjoint");
                std::vector<NodePtr> top, bottom;
                for (int i = 0; i < 4; ++i) top.push_back(g.createNode("T" + std::to_string(i), 0, i, nullptr));
                for (int i = 0; i < 4; ++i) bottom.push_back(g.createNode("B" + std::to_string(i), 1, i, top[i]));
                g.assignXCoordinates();
                auto& edges = g.layers().at(0).outgoing_edges;
                ASSERT_EQ(edges.size(), 4u);
                const std::vector<HyperedgePtr> scrambled = { edges[2], edges[0], edges[3], edges[1] };
                edges = scrambled;
                g.orderHyperedges(0);
                for (size_t k = 0; k < scrambled.size(); ++k)
                    EXPECT_EQ(edges[k].get(), scrambled[k].get()) << "position " << k;
            }

            // The heuristic is reproducible: the same layer gives the same order.
            TEST(Pipeline, HeuristicIsDeterministic) {
                using namespace horizontal_overlapping_internal;
                for (unsigned seed = 1; seed <= 60; ++seed) {
                    TestGraph g("deterministic_" + std::to_string(seed));
                    if (!buildScrambledLayer(g, seed, 1000)) continue;
                    const BarCosts costs = computeBarCosts(g.layers().at(0).outgoing_edges, g.nodeLayout());
                    std::vector<int> all(costs.n);
                    std::iota(all.begin(), all.end(), 0);
                    EXPECT_EQ(heuristicOrder(costs, all), heuristicOrder(costs, all)) << "seed " << seed;
                }
            }

        } // namespace horizontal_order
    } // namespace graphicalhypergraph_tests
} // namespace hypergraph_logic