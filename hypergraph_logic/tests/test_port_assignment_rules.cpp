#include "GraphicalHypergraph.h"
#include "PortAssignment.h"
#include "PortAssignmentMIP.h"
#include "portAssignment/PortAssignmentInternal.h"
#include "../src/implementationAnalysis/BenchmarkInstances.h"
#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

// ============================================================================
// The rules the greedy port assignment and the integer model added for fans,
// chain ends and recentring (see the review guide and portAssignmentMIP.tex).
//
// Two kinds of test:
//   - on boxes placed by hand (instead of Brandes-Köpf), running only the step
//     under test, so that the expected x can be worked out exactly;
//   - on the whole pipeline (greedy alone and greedy + model), checking the
//     property the rule promises on the small drawing that motivated it.
// ============================================================================

namespace hypergraph_logic {
    namespace graphicalhypergraph_tests {
        namespace port_assignment_rules {
            using namespace port_assignment_internal;
            namespace pa_mip = port_assignment_mip;
            namespace bi = benchmark_instances;

            constexpr double kEps = 1e-6;

            class RulesGraph : public GraphicalHypergraph {
            public:
                explicit RulesGraph(const std::string& name) : GraphicalHypergraph(name) {}
                std::map<int, LayerData>& layers() { return layers_; }
                std::unordered_map<Node*, NodeLayout>& nodeLayout() { return node_layout_; }
                void assignXCoordinates() { GraphicalHypergraph::assignXCoordinates(); }
                void recentre() { recentreNodesUnderPorts(); }
                void placeChains(std::vector<PortAssigner*>& assigners, std::vector<double>& min_spacing) {
                    placeDummyChains(assigners, min_spacing);
                }
                double blockSep() const { return layout_settings_.block_sep; }
            };

            // ── Helpers ───────────────────────────────────────────────────────

            // Layers from the usual pipeline, then every given box at the given
            // x, with no ports yet.
            static void placeAt(RulesGraph& g, const std::vector<std::pair<NodePtr, double>>& xs) {
                g.assignXCoordinates();
                for (const auto& [n, x] : xs) g.nodeLayout()[n.get()].x = x;
                for (auto& [n, nl] : g.nodeLayout()) { nl.source_ports.clear(); nl.target_ports.clear(); }
            }

            // buildPorts on every layer gap, as assignPorts does.
            struct Assigners {
                std::vector<std::unique_ptr<PortAssigner>> owned;
                std::vector<PortAssigner*> ptrs;
                std::vector<double> min_spacing;
            };
            static Assigners buildAllPorts(RulesGraph& g) {
                Assigners a;
                const int count = static_cast<int>(g.layers().size());
                a.owned.resize(count > 0 ? count - 1 : 0);
                a.min_spacing.assign(a.owned.size(), MIN_VERTICAL_SEP);
                for (int layer = 0; layer + 1 < count; ++layer) {
                    if (g.layers().at(layer).outgoing_edges.empty()) continue;
                    a.owned[layer] = std::make_unique<PortAssigner>(layer, g.layers(), g.nodeLayout(), g.blockSep());
                    a.min_spacing[layer] = a.owned[layer]->buildPorts();
                }
                for (auto& o : a.owned) a.ptrs.push_back(o.get());
                return a;
            }

            static std::vector<std::string> layerNames(RulesGraph& g, int layer) {
                std::vector<std::string> names;
                for (const auto& n : g.layers().at(layer).nodes) names.push_back(n->isDummy() ? "~" : n->getName());
                return names;
            }

            static Node* byName(const GraphicalHypergraph& g, const std::string& name) {
                for (const auto& n : g.getAllNodes()) if (n->getName() == name) return n.get();
                ADD_FAILURE() << "no node " << name;
                return nullptr;
            }

            // The source port of 'a' and the target port of 'b' on the one-to-one
            // hyperedge a -> b (adjacent layers).
            static const Port* sourcePort(const std::unordered_map<Node*, NodeLayout>& nl, Node* a, Node* b) {
                for (const Port& p : nl.at(a).source_ports)
                    for (const auto& t : p.edge->getTargets()) if (t.get() == b) return &p;
                ADD_FAILURE() << "no source port " << a->getName() << " -> " << b->getName();
                return nullptr;
            }
            static const Port* targetPort(const std::unordered_map<Node*, NodeLayout>& nl, Node* b, Node* a) {
                for (const Port& p : nl.at(b).target_ports)
                    for (const auto& s : p.edge->getSources()) if (s.get() == a) return &p;
                ADD_FAILURE() << "no target port " << a->getName() << " -> " << b->getName();
                return nullptr;
            }
            static bool aligned(const std::unordered_map<Node*, NodeLayout>& nl, Node* a, Node* b) {
                const Port* s = sourcePort(nl, a, b);
                const Port* t = targetPort(nl, b, a);
                return s && t && std::abs(s->x - t->x) < kEps;
            }

            using Records = std::vector<std::pair<int, bi::HyperedgeRecord>>;
            static Records records(const std::vector<std::pair<std::vector<std::string>, std::vector<std::string>>>& edges) {
                Records r;
                int id = 1;
                for (const auto& [s, t] : edges) r.push_back({ id++, bi::HyperedgeRecord{ s, t } });
                return r;
            }

            // The drawing's node layouts, read through a subclass.
            class PipelineGraph : public GraphicalHypergraph {
            public:
                explicit PipelineGraph(const std::string& name) : GraphicalHypergraph(name) {}
                const std::unordered_map<Node*, NodeLayout>& nodeLayout() const { return node_layout_; }
            };

            // Lays out the records with the whole pipeline, the model on or off.
            static void layOut(PipelineGraph& g, const Records& r, bool with_mip) {
                bi::buildFromCsvRecords(g, r);
                pa_mip::setEnabled(with_mip);
                g.computeLayout();
                pa_mip::setEnabled(true);
            }

            // A fan's mirrored lines, between 'box' and 'left' and between 'box'
            // and 'right' (the box above them, or below them when 'up'): both
            // aligned or neither (checked). Returns by how much their jogs miss
            // being mirror images (jog_l + jog_r; 0 when both are aligned).
            static double mirrorError(const PipelineGraph& g, const std::string& box, const std::string& left,
                const std::string& right, bool up = false)
            {
                Node* b = byName(g, box);
                Node* l = byName(g, left);
                Node* r = byName(g, right);
                if (!b || !l || !r) return 0.0;
                const auto& nl = g.nodeLayout();
                // Source over target, whichever way the fan opens.
                auto jog = [&](Node* partner) {
                    Node* top = up ? partner : b;
                    Node* bottom = up ? b : partner;
                    return targetPort(nl, bottom, top)->x - sourcePort(nl, top, bottom)->x;
                };
                const bool al = std::abs(jog(l)) < kEps, ar = std::abs(jog(r)) < kEps;
                EXPECT_EQ(al, ar) << box << ": " << left << " and " << right << " must be aligned together or not at all";
                if (al || ar) return 0.0;
                return jog(l) + jog(r);
            }
            // Both aligned or neither, and with neither, mirror images.
            static void expectMirrored(const PipelineGraph& g, const std::string& box, const std::string& left,
                const std::string& right, bool up = false)
            {
                EXPECT_NEAR(mirrorError(g, box, left, right, up), 0.0, kEps)
                    << box << ": the jogs to " << left << " and " << right << " are mirror images";
            }

            // ════════════════════════════════════════════════════════════════
            // findFan: which box sides are fans
            // ════════════════════════════════════════════════════════════════

            // Runs findFan on the bottom side of 'box' (layer 0 over layer 1).
            static bool fanOf(RulesGraph& g, const NodePtr& box, std::vector<FanLine>& fan) {
                return findFan(box.get(), true, g.layers().at(0), g.layers().at(1), g.nodeLayout(), g.blockSep(), fan);
            }
            static const FanLine* lineTo(const std::vector<FanLine>& fan, const NodePtr& partner) {
                for (const FanLine& f : fan) if (f.partner == partner.get()) return &f;
                return nullptr;
            }

            //      [a]
            //    /     \        a over b and c, between them: a fan.
            //  [b]     [c]
            TEST(FindFan, BoxBetweenItsTwoChildrenIsAFan) {
                RulesGraph g("fan_two_children");
                auto a = g.createNode("a", 0, 0, nullptr);
                auto b = g.createNode("b", 1, 0, a);
                auto c = g.createNode("c", 1, 1, a);
                placeAt(g, { {a, 100}, {b, 0}, {c, 200} });
                buildAllPorts(g);
                std::vector<FanLine> fan;
                ASSERT_TRUE(fanOf(g, a, fan));
                ASSERT_EQ(fan.size(), 2u);
                EXPECT_NE(lineTo(fan, b), nullptr);
                EXPECT_NE(lineTo(fan, c), nullptr);
                for (const FanLine& f : fan) EXPECT_FALSE(f.held);
            }

            // A box out at one end of its children draws an L, not a mirror image.
            TEST(FindFan, BoxOutsideItsChildrenSpanIsNoFan) {
                RulesGraph g("fan_outside");
                auto a = g.createNode("a", 0, 0, nullptr);
                auto b = g.createNode("b", 1, 0, a);
                auto c = g.createNode("c", 1, 1, a);
                placeAt(g, { {a, 300}, {b, 0}, {c, 200} });
                buildAllPorts(g);
                std::vector<FanLine> fan;
                EXPECT_FALSE(fanOf(g, a, fan));
            }

            //   [a]   [x]
            //    | \ / |        a ladder: a and x both over b and y. Their
            //    | / \ |        spans overlap and they share two partners, so
            //   [b]   [y]       neither mirror image can hold: no fans.
            TEST(FindFan, LadderSharingTwoPartnersHasNoFans) {
                RulesGraph g("fan_ladder");
                auto a = g.createNode("a", 0, 0, nullptr);
                auto x = g.createNode("x", 0, 1, nullptr);
                auto b = g.createNode("b", 1, 0, a);
                auto y = g.createNode("y", 1, 1, x);
                g.addConnection(a, y);
                g.addConnection(x, b);
                placeAt(g, { {a, 50}, {x, 210}, {b, 0}, {y, 260} });
                ASSERT_EQ(layerNames(g, 0), (std::vector<std::string>{ "a", "x" }));
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "b", "y" }));
                buildAllPorts(g);
                std::vector<FanLine> fan;
                EXPECT_FALSE(fanOf(g, a, fan));
                EXPECT_FALSE(fanOf(g, x, fan));
            }

            //    [a]     [b]
            //   /   \   /   \      a zigzag: a and b share only d, their spans
            // [c]    [d]    [e]    touch. Both are fans.
            TEST(FindFan, ZigzagSharingOnePartnerKeepsBothFans) {
                RulesGraph g("fan_zigzag");
                auto a = g.createNode("a", 0, 0, nullptr);
                auto b = g.createNode("b", 0, 1, nullptr);
                auto c = g.createNode("c", 1, 0, a);
                auto d = g.createNode("d", 1, 1, a);
                auto e = g.createNode("e", 1, 2, b);
                g.addConnection(b, d);
                placeAt(g, { {a, 100}, {b, 300}, {c, 0}, {d, 200}, {e, 400} });
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "c", "d", "e" }));
                buildAllPorts(g);
                std::vector<FanLine> fan;
                EXPECT_TRUE(fanOf(g, a, fan));
                EXPECT_TRUE(fanOf(g, b, fan));
            }

            //   [a]     [b]
            //   |  \   /          s35: c also hangs from b, which is no fan and
            //  [d]  [c]           could line up with it, so a's line to c is
            //                     held (a's pair may be aligned on one side).
            static void buildHeld(RulesGraph& g, double b_x, NodePtr& a, NodePtr& c, NodePtr& d) {
                a = g.createNode("a", 0, 0, nullptr);
                auto b = g.createNode("b", 0, 1, nullptr);
                d = g.createNode("d", 1, 0, a);
                c = g.createNode("c", 1, 1, a);
                g.addConnection(b, c);
                placeAt(g, { {a, 100}, {b, b_x}, {d, 0}, {c, 200} });
                ASSERT_EQ(layerNames(g, 0), (std::vector<std::string>{ "a", "b" }));
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "d", "c" }));
                buildAllPorts(g);
            }
            TEST(FindFan, PartnerSharedWithANonFanBoxWithinReachIsHeld) {
                RulesGraph g("fan_held");
                NodePtr a, c, d;
                buildHeld(g, 300, a, c, d);
                std::vector<FanLine> fan;
                ASSERT_TRUE(fanOf(g, a, fan));
                ASSERT_NE(lineTo(fan, c), nullptr);
                EXPECT_TRUE(lineTo(fan, c)->held);
                EXPECT_FALSE(lineTo(fan, d)->held);
                EXPECT_TRUE(fanPairFree(fan[0], fan[1]));
            }

            // b too far to ever line up with c (s20's case): nothing is held,
            // and a's lines keep their mirror image.
            TEST(FindFan, PartnerSharedWithABoxOutOfReachIsNotHeld) {
                RulesGraph g("fan_not_held_far");
                NodePtr a, c, d;
                // Reach: one block separation plus half of each box's width.
                const double far = 200 + MIN_BLOCK_SEP + NODE_WIDTH + 60;
                buildHeld(g, far, a, c, d);
                std::vector<FanLine> fan;
                ASSERT_TRUE(fanOf(g, a, fan));
                for (const FanLine& f : fan) EXPECT_FALSE(f.held);
                EXPECT_FALSE(fanPairFree(fan[0], fan[1]));
            }

            //   [a]     [b]
            //   /  \   /   \      s20: c is shared, but b is a fan itself, so
            // [d]   [c]    [e]    its line to c holds nothing.
            TEST(FindFan, PartnerSharedWithAnotherFanIsNotHeld) {
                RulesGraph g("fan_not_held_fan");
                auto a = g.createNode("a", 0, 0, nullptr);
                auto b = g.createNode("b", 0, 1, nullptr);
                auto d = g.createNode("d", 1, 0, a);
                auto c = g.createNode("c", 1, 1, a);
                auto e = g.createNode("e", 1, 2, b);
                g.addConnection(b, c);
                placeAt(g, { {a, 100}, {b, 300}, {d, 0}, {c, 200}, {e, 400} });
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "d", "c", "e" }));
                buildAllPorts(g);
                std::vector<FanLine> fan;
                ASSERT_TRUE(fanOf(g, a, fan));
                for (const FanLine& f : fan) EXPECT_FALSE(f.held);
                ASSERT_TRUE(fanOf(g, b, fan));
                for (const FanLine& f : fan) EXPECT_FALSE(f.held);
            }

            // ════════════════════════════════════════════════════════════════
            // Fans in the finished drawing (greedy, and greedy + model)
            // ════════════════════════════════════════════════════════════════

            TEST(FanDrawing, TwoThreeAndFourChildrenStayMirrored) {
                for (const bool with_mip : { false, true }) {
                    SCOPED_TRACE(with_mip ? "greedy + model" : "greedy");
                    {
                        PipelineGraph g("fan_s02");
                        layOut(g, records({ {{"a"}, {"b"}}, {{"a"}, {"c"}} }), with_mip);
                        expectMirrored(g, "a", "b", "c");
                    }
                    {
                        PipelineGraph g("fan_s03");
                        layOut(g, records({ {{"a"}, {"b"}}, {{"a"}, {"c"}}, {{"a"}, {"d"}} }), with_mip);
                        expectMirrored(g, "a", "b", "d");
                    }
                    {
                        PipelineGraph g("fan_s04");
                        layOut(g, records({ {{"a"}, {"b"}}, {{"a"}, {"c"}}, {{"a"}, {"d"}}, {{"a"}, {"e"}} }), with_mip);
                        // The model mirrors every pair. The greedy centres the box
                        // on the mean of its pairs (restoreFanSymmetry): with
                        // children unevenly spaced, the pairs miss by opposite
                        // amounts that add up to nothing.
                        if (with_mip) {
                            expectMirrored(g, "a", "b", "e");
                            expectMirrored(g, "a", "c", "d");
                        }
                        else {
                            EXPECT_NEAR(mirrorError(g, "a", "b", "e") + mirrorError(g, "a", "c", "d"), 0.0, kEps);
                        }
                    }
                    {
                        PipelineGraph g("fan_s05");
                        layOut(g, records({ {{"a"}, {"c"}}, {{"b"}, {"c"}} }), with_mip);
                        expectMirrored(g, "c", "a", "b", true); // a fan upwards
                    }
                }
            }

            TEST(FanDrawing, ZigzagKeepsBothFansMirrored) {
                for (const bool with_mip : { false, true }) {
                    SCOPED_TRACE(with_mip ? "greedy + model" : "greedy");
                    PipelineGraph g("fan_s19");
                    layOut(g, records({ {{"a"}, {"c"}}, {{"a"}, {"d"}}, {{"b"}, {"d"}}, {{"b"}, {"e"}} }), with_mip);
                    expectMirrored(g, "a", "c", "d");
                    expectMirrored(g, "b", "d", "e");
                }
            }

            TEST(FanDrawing, SharedChildKeepsTheFanMirrored) {
                for (const bool with_mip : { false, true }) {
                    SCOPED_TRACE(with_mip ? "greedy + model" : "greedy");
                    PipelineGraph g("fan_s20");
                    layOut(g, records({ {{"a"}, {"c"}}, {{"b"}, {"c"}}, {{"a"}, {"d"}}, {{"b"}, {"e"}} }), with_mip);
                    // The layer is drawn c, d, e: a fans over c and d. b's
                    // partners c and e are not consecutive, so b is no fan.
                    expectMirrored(g, "a", "c", "d");
                }
            }

            // s35: c is held by b, so a's pair is free. The model lines up d
            // under a and c under b: one jog left (a -> c) instead of three.
            TEST(FanDrawing, HeldPartnerLetsTheModelAlignBothFreeLines) {
                PipelineGraph g("fan_s35");
                layOut(g, records({ {{"a"}, {"d"}}, {{"b"}, {"c"}}, {{"a"}, {"c"}} }), true);
                const auto& nl = g.nodeLayout();
                Node* a = byName(g, "a"); Node* b = byName(g, "b");
                Node* c = byName(g, "c"); Node* d = byName(g, "d");
                EXPECT_TRUE(aligned(nl, a, d));
                EXPECT_TRUE(aligned(nl, b, c));
                EXPECT_FALSE(aligned(nl, a, c));
            }

            // ════════════════════════════════════════════════════════════════
            // Re-spread after an overlap repair (rearrangeConflictingPorts)
            // ════════════════════════════════════════════════════════════════

            //   [e]        [====u====]          u: 4 source ports, to a..d far right
            //    \            |  |  |  |         e -> l: l's single target port is
            //     \______________[l]             right under u's second port, and
            //                                    e -> l comes before u's edges in
            //                                    the gap: a conflict.
            // The repair moves u's second port and l's; then u's side is spread
            // evenly again, only the port that would fall within MIN_VERTICAL_SEP
            // of l's port stepping just out of that zone.
            TEST(RespreadAfterRepair, SideIsEvenAgainWithOnePortNudgedOutOfTheZone) {
                RulesGraph g("respread");
                auto e = g.createNode("e", 0, 0, nullptr);
                auto u = g.createNode("u", 0, 1, nullptr);
                auto l = g.createNode("l", 1, 0, e);
                auto a = g.createNode("a", 1, 1, u);
                auto b = g.createNode("b", 1, 2, u);
                auto c = g.createNode("c", 1, 3, u);
                auto d = g.createNode("d", 1, 4, u);
                placeAt(g, { {e, 0}, {u, 400}, {l, 392}, {a, 600}, {b, 760}, {c, 920}, {d, 1080} });
                ASSERT_EQ(layerNames(g, 0), (std::vector<std::string>{ "e", "u" }));
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "l", "a", "b", "c", "d" }));
                Assigners as = buildAllPorts(g);

                const auto& up = g.nodeLayout().at(u.get()).source_ports;
                ASSERT_EQ(up.size(), 4u);
                // Even spacing w / (k + 1) = 20 over [350, 450].
                EXPECT_NEAR(up[1].x, 390.0, kEps);
                const double lx = g.nodeLayout().at(l.get()).target_ports.front().x;
                ASSERT_NEAR(lx, 392.0, kEps);
                ASSERT_FALSE(as.ptrs[0]->detectConflicts(MIN_VERTICAL_SEP).empty());

                as.ptrs[0]->solveVerticalOverlaps(MIN_VERTICAL_SEP);

                const double l_after = g.nodeLayout().at(l.get()).target_ports.front().x;
                // No conflict left: every port of u at least MIN_VERTICAL_SEP from l's.
                for (const Port& p : up) EXPECT_GE(std::abs(p.x - l_after), MIN_VERTICAL_SEP - kEps);
                for (size_t i = 1; i < up.size(); ++i) EXPECT_LT(up[i - 1].x, up[i].x) << "order kept";
                // Every port is back on u's even spacing (350 + 20 (i + 1)), but
                // one that would fall in the zone around l's port: it stands
                // just at the zone's edge.
                int nudged = 0;
                for (size_t i = 0; i < up.size(); ++i) {
                    const double even = 350.0 + 20.0 * static_cast<double>(i + 1);
                    if (std::abs(up[i].x - even) < kEps) continue;
                    ++nudged;
                    EXPECT_NEAR(std::abs(up[i].x - l_after), MIN_VERTICAL_SEP, 1e-3) << "port " << i << " at " << up[i].x;
                    EXPECT_LT(std::abs(even - l_after), MIN_VERTICAL_SEP) << "port " << i << " was not in the zone";
                }
                EXPECT_LE(nudged, 1);
            }

            // ════════════════════════════════════════════════════════════════
            // Recentring pushes a blocked neighbour (recentreNodesUnderPorts)
            // ════════════════════════════════════════════════════════════════

            //   [x]  [y]            x's only port is 'off' right of its centre
            //   /      |            (its line jogs to w, far left), y stands
            // [w]     [z]           right at the block separation, and z hangs
            //                       straight under y. x moves under its port by
            //                       pushing y, and z with it (one block).
            TEST(RecentringPush, BlockedBoxPushesItsNeighbourAndWhatIsAlignedToIt) {
                RulesGraph g("recentre_push");
                auto x = g.createNode("x", 0, 0, nullptr);
                auto y = g.createNode("y", 0, 1, nullptr);
                auto w = g.createNode("w", 1, 0, x);
                auto z = g.createNode("z", 1, 1, y);
                g.computeLayout();
                ASSERT_EQ(layerNames(g, 0), (std::vector<std::string>{ "x", "y" }));
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "w", "z" }));

                const double off = g.blockSep() / 2.0;
                const double sep = NODE_WIDTH + g.blockSep();
                auto& nl = g.nodeLayout();
                auto put = [&](const NodePtr& n, double box, double port) {
                    nl.at(n.get()).x = box;
                    for (Port& p : nl.at(n.get()).source_ports) p.x = port;
                    for (Port& p : nl.at(n.get()).target_ports) p.x = port;
                };
                put(x, 0.0, off);
                put(w, -200.0, -200.0);
                put(y, sep, sep);
                put(z, sep, sep);

                g.recentre();

                EXPECT_NEAR(nl.at(x.get()).x, off, kEps) << "x under its port";
                EXPECT_NEAR(nl.at(y.get()).x, sep + off, kEps) << "y pushed";
                EXPECT_NEAR(nl.at(z.get()).x, sep + off, kEps) << "z pushed with y";
                EXPECT_NEAR(nl.at(y.get()).source_ports.front().x, nl.at(z.get()).target_ports.front().x, kEps)
                    << "y and z still aligned";
                EXPECT_NEAR(nl.at(y.get()).x - nl.at(x.get()).x, sep, kEps) << "still at the block separation";
            }

            // Never further than one block separation in all.
            TEST(RecentringPush, PushIsCappedAtOneBlockSeparation) {
                RulesGraph g("recentre_push_cap");
                NodeAttributes wide("x");
                wide.width = 300.0;
                auto x = g.createNode(wide, 0, 0, nullptr);
                auto y = g.createNode("y", 0, 1, nullptr);
                auto w = g.createNode("w", 1, 0, x);
                auto z = g.createNode("z", 1, 1, y);
                g.computeLayout();
                ASSERT_EQ(layerNames(g, 0), (std::vector<std::string>{ "x", "y" }));
                ASSERT_EQ(layerNames(g, 1), (std::vector<std::string>{ "w", "z" }));

                // x's port further off than one block separation (still on x).
                const double bs = g.blockSep();
                const double off = 100.0;
                ASSERT_LT(bs, off) << "the case needs a port further off than the cap";
                const double sep = (300.0 + NODE_WIDTH) / 2.0 + bs;
                auto& nl = g.nodeLayout();
                auto put = [&](const NodePtr& n, double box, double port) {
                    nl.at(n.get()).x = box;
                    for (Port& p : nl.at(n.get()).source_ports) p.x = port;
                    for (Port& p : nl.at(n.get()).target_ports) p.x = port;
                };
                put(x, 0.0, off);
                put(w, -300.0, -300.0);
                put(y, sep, sep);
                put(z, sep, sep);

                g.recentre();

                EXPECT_NEAR(nl.at(y.get()).x, sep + bs, kEps) << "pushed by the block separation only";
                EXPECT_NEAR(nl.at(x.get()).x, bs, kEps);
            }

            // ════════════════════════════════════════════════════════════════
            // Chain ends: fork stems, spans that do not meet, isolated ports
            // ════════════════════════════════════════════════════════════════

            //  [=====s1=====]  [=====s2=====]     {s1, s2} -> t, t two layers down:
            //   |   |    \        /               the dummy below them is the
            //  [k1] [k2]   ~ dummy                stem of a fork. s1's port is
            //              |                      crowded (k1, k2 beside it),
            //             [t] (at t_x)            s2's stands alone.
            // Returns the dummy's x after placeDummyChains, and the two ports.
            struct StemCase { double dummy_x, s1_port, s2_port; };
            static StemCase placeStem(double t_x) {
                RulesGraph g("stem_" + std::to_string(static_cast<int>(t_x)));
                NodeAttributes w1("s1"), w2("s2");
                w1.width = 300.0;
                w2.width = 300.0;
                auto s1 = g.createNode(w1, 0, 0, nullptr);
                auto s2 = g.createNode(w2, 0, 1, nullptr);
                auto k1 = g.createNode("k1", 1, 0, s1);
                auto k2 = g.createNode("k2", 1, 1, s1);
                auto t = g.createNode("t", 2, 0, nullptr);
                auto edge = g.addConnection(s1, t);
                g.addSourceToEdge(edge, s2);
                g.assignXCoordinates();
                Node* dummy = nullptr;
                for (const auto& n : g.layers().at(1).nodes) if (n->isDummy()) dummy = n.get();
                EXPECT_NE(dummy, nullptr);
                if (!dummy) return {};
                EXPECT_EQ(layerNames(g, 1), (std::vector<std::string>{ "k1", "k2", "~" }));
                // s1's ports at -75, 0, 75 (the fork's on the right, at 75); s2's
                // only port at its centre, 360. The dummy within half a width
                // of both, closer to s1's.
                placeAt(g, { {s1, 0}, {s2, 360}, {k1, -200}, {k2, 0}, {t, t_x} });
                g.nodeLayout()[dummy].x = 215;
                Assigners as = buildAllPorts(g);
                StemCase out;
                out.s1_port = sourcePort(g.nodeLayout(), s1.get(), dummy)->x;
                out.s2_port = sourcePort(g.nodeLayout(), s2.get(), dummy)->x;
                g.placeChains(as.ptrs, as.min_spacing);
                out.dummy_x = g.nodeLayout().at(dummy).x;
                return out;
            }

            // t under the fork: the spans meet, so the stem comes out of the
            // fork's middle. (t is more than half its width from the dummy:
            // lining up with t would otherwise remove a jog, and win.)
            TEST(ChainEnds, StemUnderTheMiddleOfAForkWhenTheSpansMeet) {
                const StemCase c = placeStem(300);
                EXPECT_NEAR(c.s1_port, 75.0, kEps);
                EXPECT_NEAR(c.s2_port, 360.0, kEps);
                EXPECT_NEAR(c.dummy_x, (c.s1_port + c.s2_port) / 2.0, kEps);
            }

            // t far right: the connection runs sideways, no stem. The chain lines
            // up with a port, the one standing alone on its side (s2's), though
            // s1's is closer.
            TEST(ChainEnds, SidewaysChainLinesUpWithTheMostIsolatedPort) {
                const StemCase c = placeStem(800);
                EXPECT_NEAR(c.dummy_x, c.s2_port, kEps);
            }

            // ════════════════════════════════════════════════════════════════
            // Real matrices
            // ════════════════════════════════════════════════════════════════

            static Records loadData(const std::string& file) {
                return bi::parseBenchmarkCsv(std::filesystem::path(TEST_DATA_DIR) / "port_assignment" / file);
            }

            // MOLA PRE14: Brandes-Köpf bends long chains, some across each other.
            // A chain with no room left between its neighbours (an empty window)
            // must stay where it is: before that fix the greedy put 149 boxes
            // too close or out of order. (The model, which needs straight chains,
            // is infeasible there: that is reported, not tested.)
            TEST(RealMatrices, BentChainsLeaveNoBoxTooCloseInTheGreedyDrawing) {
                PipelineGraph g("mola_pre14_forks");
                bi::buildFromCsvRecords(g, loadData("mola_pre14_forks.csv"));
                g.computeLayout();
                const pa_mip::Report& report = pa_mip::lastReport();
                ASSERT_TRUE(report.ran);
                EXPECT_EQ(report.greedy.box_overlaps, 0);
                EXPECT_EQ(report.greedy.overlaps, 0);
            }

        } // namespace port_assignment_rules
    } // namespace graphicalhypergraph_tests
} // namespace hypergraph_logic
