#include "GraphicalHypergraph.h"
#include "PortAssignmentMIP.h"
#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

// ============================================================================
// The port-assignment MIP (portAssignmentMIP.cpp): whatever it does to a
// drawing, the guarantees it promises must hold. Checked on random layered
// graphs with long connections (so with dummy chains), laid out by the whole
// pipeline.
// ============================================================================

namespace hypergraph_logic {
    namespace graphicalhypergraph_tests {
        namespace port_assignment_mip_tests {

            namespace pa_mip = port_assignment_mip;

            class TestGraph : public GraphicalHypergraph {
            public:
                explicit TestGraph(const std::string& name) : GraphicalHypergraph(name) {}
                const std::unordered_map<Node*, NodeLayout>& nodeLayout() const { return node_layout_; }
            };

            // Five layers of boxes, each but the roots hanging from a box of the
            // layer above, plus connections skipping layers (dummy chains) and
            // extra sources (hyperedges). Rejected calls (transitive ones) are
            // simply skipped.
            static void buildRandom(TestGraph& g, unsigned seed) {
                std::mt19937 rng(seed);
                std::vector<std::vector<NodePtr>> layers(5);
                for (int i = 0; i < 3; ++i)
                    layers[0].push_back(g.createNode("r" + std::to_string(i), 0, i, nullptr));
                for (int l = 1; l < 5; ++l) {
                    const int count = 2 + static_cast<int>(rng() % 3);
                    for (int i = 0; i < count; ++i) {
                        const NodePtr& parent = layers[l - 1][rng() % layers[l - 1].size()];
                        layers[l].push_back(g.createNode("n" + std::to_string(l) + "_" + std::to_string(i),
                            parent->getLayer() + 1, i, parent));
                    }
                }
                for (int k = 0; k < 6; ++k) {
                    const int from = static_cast<int>(rng() % 3);
                    const int to = from + 2 + static_cast<int>(rng() % 2);
                    if (to >= 5) continue;
                    try {
                        g.addConnection(layers[from][rng() % layers[from].size()],
                            layers[to][rng() % layers[to].size()]);
                    }
                    catch (const std::exception&) {}
                }
                // A copy: adding a source changes the graph's hyperedges.
                const auto edges = g.getAllHyperedges();
                for (const auto& e : edges) {
                    if (e->isSegment() || e->getSources().empty() || rng() % 3 != 0) continue;
                    const int layer = e->getSources().front()->getLayer();
                    if (layer < 0 || layer >= 5) continue;
                    try { g.addSourceToEdge(e, layers[layer][rng() % layers[layer].size()]); }
                    catch (const std::exception&) {}
                }
            }

            TEST(PortAssignmentMIP, KeepsEveryGuaranteeOnRandomGraphs) {
                for (unsigned seed = 1; seed <= 12; ++seed) {
                    TestGraph g("mip_random_" + std::to_string(seed));
                    buildRandom(g, seed);
                    g.computeLayout();
                    const pa_mip::Report& report = pa_mip::lastReport();
                    SCOPED_TRACE("seed " + std::to_string(seed) + ": " + report.outcome);
                    ASSERT_TRUE(report.ran);

                    if (report.accepted) {
                        EXPECT_LT(report.mip.objective, report.greedy.objective);
                        EXPECT_EQ(report.mip.chain_jogs, 0) << "dummy chains are rigid and straight";
                        EXPECT_LE(report.mip.box_overlaps, report.greedy.box_overlaps);
                        EXPECT_EQ(report.mip.crowded_sides, 0) << "ports keep half their even spacing apart";
                    }

                    const double block_sep = g.getLayoutSettings().block_sep;
                    for (const auto& [layer, data] : g.getLayers()) {
                        for (size_t i = 0; i < data.nodes.size(); ++i) {
                            Node* n = data.nodes[i].get();
                            const NodeLayout& l = g.nodeLayout().at(n);
                            const double half = n->getWidth() / 2.0;
                            for (const auto* ports : { &l.source_ports, &l.target_ports }) {
                                for (size_t k = 0; k < ports->size(); ++k) {
                                    EXPECT_GE((*ports)[k].x, l.x - half - 1e-6) << n->getName();
                                    EXPECT_LE((*ports)[k].x, l.x + half + 1e-6) << n->getName();
                                    if (k > 0) EXPECT_LE((*ports)[k - 1].x, (*ports)[k].x + 1e-6) << "port order on " << n->getName();
                                }
                            }
                            if (i == 0 || report.greedy.box_overlaps > 0) continue;
                            Node* a = data.nodes[i - 1].get();
                            // Two dummies are lines: their widths (and at least
                            // MIN_VERTICAL_SEP) keep them apart; anything else
                            // keeps the block separation.
                            const double half_widths = (a->getWidth() + n->getWidth()) / 2.0;
                            const double sep = a->isDummy() && n->isDummy()
                                ? std::max(half_widths, MIN_VERTICAL_SEP) : half_widths + block_sep;
                            EXPECT_GE(l.x - g.nodeLayout().at(a).x, sep - 1e-6)
                                << a->getName() << " and " << n->getName();
                        }
                    }
                }
            }

            // {a, b, c} -> {d, e}: one hyperedge, so its bar stays whatever is
            // aligned and no jog can be removed. Brandes-Köpf's symmetric
            // drawing (d and e between the sources) must not be traded for
            // alignments under a and b.
            TEST(PortAssignmentMIP, KeepsAMultiPortHyperedgeSymmetric) {
                TestGraph g("mip_symmetric_fork");
                auto a = g.createNode("a", 0, 0, nullptr);
                auto b = g.createNode("b", 0, 1, nullptr);
                auto c = g.createNode("c", 0, 2, nullptr);
                auto d = g.createNode("d", 1, 0, a);
                auto e_node = g.createNode("e", 1, 1, nullptr);
                auto edge = g.getAllHyperedges().front();
                g.addSourceToEdge(edge, b);
                g.addSourceToEdge(edge, c);
                g.addTargetToEdge(edge, e_node);
                pa_mip::setKeepGreedyLayout(true);
                g.computeLayout();
                pa_mip::setKeepGreedyLayout(false);
                const pa_mip::Report& report = pa_mip::lastReport();
                ASSERT_TRUE(report.ran);
                const double xd = g.nodeLayout().at(d.get()).x, xe = g.nodeLayout().at(e_node.get()).x;
                const double xa = g.nodeLayout().at(a.get()).x, xb = g.nodeLayout().at(b.get()).x, xc = g.nodeLayout().at(c.get()).x;
                // d and e stay symmetric about the sources' middle.
                EXPECT_NEAR(xd + xe, xa + xc, 1e-6);
                EXPECT_NEAR(xb, (xa + xc) / 2.0, 1e-6);
                // And neither box is pulled under a source for a "jog".
                EXPECT_GT(std::abs(xd - xa), 1.0);
                EXPECT_GT(std::abs(xe - xb), 1.0);
            }

            // {s2, s3, s4, m} -> t, t two layers below the s's (as n17, n23 in
            // the North drawing that motivated it): the dummy below the s's is
            // the stem of a fork, so its line comes out of the middle between
            // the fork's extremes (s2 and the wide s4), not from under s3, the
            // median Brandes-Köpf picks. In the greedy drawing and in the
            // final one.
            TEST(PortAssignmentMIP, PutsADummyStemUnderTheMiddleOfItsFork) {
                for (const bool with_mip : { false, true }) {
                    TestGraph g(std::string("mip_fork_stem_") + (with_mip ? "mip" : "greedy"));
                    NodeAttributes wide("s4");
                    wide.width = 400.0;
                    auto s1 = g.createNode("s1", 0, 0, nullptr);
                    auto s2 = g.createNode("s2", 0, 1, nullptr);
                    auto s3 = g.createNode("s3", 0, 2, nullptr);
                    auto s4 = g.createNode(wide, 0, 3, nullptr);
                    auto m = g.createNode("m", 1, 0, s1);
                    g.createNode("k", 2, 0, m);
                    auto t = g.createNode("t", 2, 1, nullptr);
                    auto edge = g.addConnection(s2, t);
                    g.addSourceToEdge(edge, s3);
                    g.addSourceToEdge(edge, s4);
                    // Below the dummy, the line joins m's on a bar down to t: the
                    // chain lining up with t there would remove no jog.
                    g.addSourceToEdge(edge, m);
                    pa_mip::setEnabled(with_mip);
                    g.computeLayout();
                    pa_mip::setEnabled(true);
                    SCOPED_TRACE(with_mip ? "with the MIP" : "greedy");

                    Node* stem = nullptr;
                    for (const auto& n : g.getLayers().at(1).nodes)
                        if (n->isDummy()) stem = n.get();
                    ASSERT_NE(stem, nullptr);
                    const Hyperedge* top_edge = g.nodeLayout().at(stem).target_ports.front().edge;
                    auto portOf = [&](const NodePtr& n) {
                        for (const Port& p : g.nodeLayout().at(n.get()).source_ports)
                            if (p.edge == top_edge) return p.x;
                        ADD_FAILURE() << "no port of the fork on " << n->getName();
                        return 0.0;
                    };
                    EXPECT_NEAR(g.nodeLayout().at(stem).x, (portOf(s2) + portOf(s4)) / 2.0, 1e-6);
                    EXPECT_GT(std::abs(g.nodeLayout().at(stem).x - portOf(s3)), 1.0) << "the case must differ from the median";
                }
            }

            TEST(PortAssignmentMIP, SwitchedOffLeavesTheGreedyDrawing) {
                TestGraph g("mip_off");
                buildRandom(g, 3);
                pa_mip::setEnabled(false);
                g.computeLayout();
                pa_mip::setEnabled(true);
                EXPECT_FALSE(pa_mip::lastReport().ran);
                EXPECT_FALSE(pa_mip::lastReport().accepted);
            }

            TEST(PortAssignmentMIP, KeepsTheGreedyDrawingOnRequest) {
                TestGraph g("mip_keep");
                buildRandom(g, 5);
                pa_mip::setKeepGreedyLayout(true);
                g.computeLayout();
                pa_mip::setKeepGreedyLayout(false);
                const pa_mip::Report& report = pa_mip::lastReport();
                ASSERT_TRUE(report.ran);
                EXPECT_EQ(report.greedy_layout.size(), g.nodeLayout().size());
            }

        } // namespace port_assignment_mip_tests
    } // namespace graphicalhypergraph_tests
} // namespace hypergraph_logic
