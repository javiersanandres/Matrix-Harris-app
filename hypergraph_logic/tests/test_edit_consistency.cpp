// =============================================================================
// test_edit_consistency.cpp
//
// Edits that used to leave the graph inconsistent, or took too long:
//   - parent/child links that no line backs, or lines with no link (fuseNodes,
//     removing the targets of a line that spans several layers);
//   - a direct connection already implied by another path (removeNode);
//   - a box inserted into a line deeper than the depth rule allows
//     (createNodeInEdge);
//   - ancestor and descendant searches that walked every path (exponential);
//   - a saved diagram that is damaged, which is refused when read, and a saved
//     drawing that is incomplete, which is laid out again instead;
//   - a drawing saved and put back exactly (saveLayout / restoreLayout).
// =============================================================================

#include <gtest/gtest.h>
#include "GraphicalHypergraph.h"
#include "JointGraphicalHypergraph.h"
#include "PortAssignmentMIP.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <functional>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hypergraph_logic::edit_consistency_tests {

    // Every parent/child link is backed by a line, and every line by its links:
    // a real box's children are the targets of the connections it starts; a
    // dummy's, the targets of the segment it feeds. Returns what is wrong, or
    // an empty string.
    static std::string linkProblems(const Hypergraph& g) {
        std::unordered_map<const Node*, std::unordered_set<const Node*>> children, parents;
        for (const auto& e : g.getAllHyperedges()) {
            for (const auto& s : e->getSources()) {
                if (e->isSegment() != s->isDummy()) continue;
                for (const auto& t : e->getTargets()) children[s.get()].insert(t.get());
            }
            for (const auto& t : e->getTargets()) {
                if (e->isSegment() != t->isDummy()) continue;
                for (const auto& s : e->getSources()) parents[t.get()].insert(s.get());
            }
        }
        std::string problems;
        for (const auto& n : g.getAllNodes()) {
            std::unordered_set<const Node*> c, p;
            for (const auto& x : n->getChildren()) c.insert(x.get());
            for (const auto& x : n->getParents()) p.insert(x.get());
            if (c != children[n.get()]) problems += " children of " + n->getName() + (n->isDummy() ? " (dummy)" : "") + ";";
            if (p != parents[n.get()]) problems += " parents of " + n->getName() + (n->isDummy() ? " (dummy)" : "") + ";";
        }
        return problems;
    }

    static HyperedgePtr lineFrom(const Hypergraph& g, const NodePtr& source, const NodePtr& target) {
        for (const auto& e : g.getAllHyperedges()) {
            if (e->isSegment()) continue;
            if (e->containsSource(source) && e->containsTarget(target)) return e;
        }
        return nullptr;
    }

    // ── Links ─────────────────────────────────────────────────────────────────

    // A line x -> {c, d} two layers down runs through a dummy; taking c out of
    // it must take c out of the dummy's children too.
    TEST(EditConsistency, RemovingATargetOfALongLineUnlinksItsDummy) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto b = g.createNode("b", 1, 0, a);
        auto c = g.createNode("c", 2, 0, b);
        auto d = g.createNode("d", 2, 1, b);
        auto x = g.createNode("x", 0, 1, nullptr);
        auto line = g.addConnection(x, c);
        ASSERT_TRUE(line);
        g.addTargetToEdge(line, d);
        ASSERT_EQ(linkProblems(g), "");

        g.removeTargetsFromHyperedge(line, { c.get() }, false);

        EXPECT_EQ(linkProblems(g), "");
        EXPECT_FALSE(line->containsTarget(c));
        EXPECT_TRUE(line->containsTarget(d));
    }

    // Fusing the target of a long line with another box: the dummy above it
    // must point at the box that remains.
    TEST(EditConsistency, FusingTheEndOfALongLineKeepsItsDummyLinked) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto b = g.createNode("b", 1, 0, a);
        auto c = g.createNode("c", 2, 0, b);
        auto y = g.createNode("y", 2, 1, b);
        auto x = g.createNode("x", 0, 1, nullptr);
        ASSERT_TRUE(g.addConnection(x, c));
        ASSERT_EQ(linkProblems(g), "");

        g.fuseNodes(c, y, "cy");

        EXPECT_EQ(linkProblems(g), "");
        const auto nodes = g.getAllNodes();
        const auto survivor = std::find_if(nodes.begin(), nodes.end(),
            [](const NodePtr& n) { return n->getName() == "cy"; });
        ASSERT_NE(survivor, nodes.end());
        EXPECT_TRUE(lineFrom(g, x, *survivor));
    }

    // ── The order relation ────────────────────────────────────────────────────

    // a -> m -> c and a -> b -> c: removing m must not join a to c directly,
    // since a still reaches c through b.
    TEST(EditConsistency, RemovingAMiddleBoxAddsNoImpliedConnection) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto m = g.createNode("m", 1, 0, a);
        auto b = g.createNode("b", 1, 1, a);
        auto c = g.createNode("c", 2, 0, m);
        ASSERT_TRUE(g.addConnection(b, c));

        g.removeNode(m);

        EXPECT_FALSE(lineFrom(g, a, c));
        EXPECT_TRUE(lineFrom(g, b, c));
        EXPECT_EQ(linkProblems(g), "");
    }

    // a -> m -> {c, d}, and a reaches neither otherwise: both are joined to a.
    TEST(EditConsistency, RemovingAMiddleBoxKeepsWhatItJoined) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto m = g.createNode("m", 1, 0, a);
        auto c = g.createNode("c", 2, 0, m);
        auto d = g.createNode("d", 2, 1, m);

        g.removeNode(m);

        EXPECT_TRUE(lineFrom(g, a, c));
        EXPECT_TRUE(lineFrom(g, a, d));
        EXPECT_EQ(linkProblems(g), "");
    }

    // A line p -> {t1, t2}, with s -> t1 on a line of its own and s -> m -> t2.
    // Adding s as a source of the line regroups s -> t1, but s -> t2 would be
    // implied by m: it is refused, as it is when s reaches no target directly.
    TEST(EditConsistency, ASourceJoiningALineMustNotImplyItsOtherTargets) {
        GraphicalHypergraph g("g");
        auto p = g.createNode("p", 0, 0, nullptr);
        auto s = g.createNode("s", 0, 1, nullptr);
        auto t1 = g.createNode("t1", 1, 0, p);
        auto m = g.createNode("m", 1, 1, s);
        ASSERT_TRUE(g.addConnection(s, t1));
        auto t2 = g.createNode("t2", 2, 0, m);
        g.addTargetToEdge(lineFrom(g, p, t1), t2);
        const auto line = lineFrom(g, p, t1);
        ASSERT_TRUE(line && line->containsTarget(t2));

        EXPECT_FALSE(g.canAddSourceToEdge(line, s));
        EXPECT_THROW(g.addSourceToEdge(line, s), std::logic_error);
        EXPECT_FALSE(line->containsSource(s));
        EXPECT_FALSE(lineFrom(g, s, t2));
        EXPECT_EQ(linkProblems(g), "");
    }

    // The same with a target: a line {a, b} -> c, with a -> t on a line of its own
    // and b -> m -> t. Adding t to the line would join b to t, which m implies.
    TEST(EditConsistency, ATargetJoiningALineMustNotBeImpliedByItsOtherSources) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto b = g.createNode("b", 0, 1, nullptr);
        auto c = g.createNode("c", 1, 0, a);
        g.addSourceToEdge(lineFrom(g, a, c), b);
        auto m = g.createNode("m", 1, 1, b);
        auto t = g.createNode("t", 2, 0, m);
        ASSERT_TRUE(g.addConnection(a, t));
        const auto line = lineFrom(g, a, c);
        ASSERT_TRUE(line && line->containsSource(b));

        EXPECT_FALSE(g.canAddTargetToEdge(line, t));
        EXPECT_THROW(g.addTargetToEdge(line, t), std::logic_error);
        EXPECT_FALSE(line->containsTarget(t));
        EXPECT_FALSE(lineFrom(g, b, t));
        EXPECT_EQ(linkProblems(g), "");
    }

    // ── Depth ─────────────────────────────────────────────────────────────────

    // A line {s1, s2} -> {t} with s1 on layer 0 and s2 on layer 1: a box put in
    // it goes right below its deepest source.
    TEST(EditConsistency, ABoxInsertedInALineSitsBelowItsDeepestSource) {
        GraphicalHypergraph g("g");
        auto r = g.createNode("r", 0, 0, nullptr);
        auto s2 = g.createNode("s2", 1, 0, r);
        auto t = g.createNode("t", 2, 0, s2);
        auto s1 = g.createNode("s1", 0, 1, nullptr);
        auto line = lineFrom(g, s2, t);
        ASSERT_TRUE(line);
        g.addSourceToEdge(line, s1);
        ASSERT_TRUE(line->containsSource(s1) && line->containsSource(s2));
        ASSERT_EQ(s1->getLayer(), 0);
        ASSERT_EQ(s2->getLayer(), 1);

        auto inserted = g.createNodeInEdge("n", line);
        ASSERT_TRUE(inserted);

        int deepest = -1;
        for (const auto& p : inserted->getParents()) deepest = std::max(deepest, p->getLayer());
        EXPECT_EQ(inserted->getLayer(), deepest + 1);
        EXPECT_EQ(linkProblems(g), "");
    }

    // A line {s1, s2} -> {t} with s1 on layer 0 and s2 placed on layer 2: the
    // line's dummy is all there is on layer 1. Putting a box in it takes the
    // line apart and makes two new ones, which cross that layer again, so it
    // must stay: no box moves up, and the new one goes right below s2.
    TEST(EditConsistency, ABoxInsertedInALineLeavesTheLayersItCrosses) {
        GraphicalHypergraph g("g");
        auto s1 = g.createNode("s1", 0, 0, nullptr);
        auto t = g.createNode("t", 1, 0, s1);
        auto s2 = g.createNode("s2", 2, 0, nullptr);
        auto line = lineFrom(g, s1, t);
        ASSERT_TRUE(line);
        g.addSourceToEdge(line, s2);
        ASSERT_TRUE(line->containsSource(s1) && line->containsSource(s2));
        ASSERT_EQ(s1->getLayer(), 0);
        ASSERT_EQ(s2->getLayer(), 2);
        ASSERT_EQ(t->getLayer(), 3);
        for (const auto& n : g.getLayers().at(1).nodes) ASSERT_TRUE(n->isDummy());

        auto inserted = g.createNodeInEdge("n", line);
        ASSERT_TRUE(inserted);

        EXPECT_EQ(s1->getLayer(), 0);
        EXPECT_EQ(s2->getLayer(), 2);
        EXPECT_EQ(inserted->getLayer(), 3);
        EXPECT_EQ(t->getLayer(), 4);
        for (const auto& [index, layer] : g.getLayers())
            EXPECT_FALSE(layer.nodes.empty()) << "layer " << index << " is empty";
        EXPECT_EQ(linkProblems(g), "");
    }

    // The edits below take a line apart and build others in its place. A layer
    // the old line alone crossed is closed up only if the new lines leave it
    // empty: a box placed below it (on a layer the user chose) stays there.

    // Every layer holds a box or a line, and every box has a layer.
    static std::string layerProblems(const GraphicalHypergraph& g) {
        std::string out;
        for (const auto& [index, layer] : g.getLayers())
            if (layer.nodes.empty() && layer.outgoing_edges.empty()) out += "layer " + std::to_string(index) + " is empty; ";
        return out;
    }

    // A line {s1 (0), s2 (placed on 2)} -> t (3); layer 1 holds only its dummy.
    struct TwoSourceLine {
        GraphicalHypergraph g{ "g" };
        NodePtr s1, s2, t;
        TwoSourceLine() {
            s1 = g.createNode("s1", 0, 0, nullptr);
            t = g.createNode("t", 1, 0, s1);
            s2 = g.createNode("s2", 2, 0, nullptr);
            g.addSourceToEdge(lineFrom(g, s1, t), s2);
        }
        bool layerOneHoldsOnlyDummies() const {
            for (const auto& n : g.getLayers().at(1).nodes) if (!n->isDummy()) return false;
            return true;
        }
    };

    // Splitting s1 -> t out of the line keeps the same connections: nothing moves.
    TEST(EditConsistency, SplittingAConnectionOutOfALineMovesNoBox) {
        TwoSourceLine d;
        ASSERT_EQ(d.s2->getLayer(), 2);
        ASSERT_EQ(d.t->getLayer(), 3);
        ASSERT_TRUE(d.layerOneHoldsOnlyDummies());

        d.g.addConnection(d.s1, d.t);

        EXPECT_EQ(d.s2->getLayer(), 2);
        EXPECT_EQ(d.s2->getDesiredLayer(), 2);
        EXPECT_EQ(d.t->getLayer(), 3);
        EXPECT_EQ(layerProblems(d.g), "");
        EXPECT_EQ(linkProblems(d.g), "");
    }

    // Removing s2 -> t: t goes up below s1, and s2 stays where it was placed.
    TEST(EditConsistency, RemovingAConnectionLeavesAPlacedSourceWhereItIs) {
        TwoSourceLine d;
        ASSERT_TRUE(d.layerOneHoldsOnlyDummies());

        d.g.removeConnection(d.s2, d.t);

        EXPECT_EQ(d.t->getLayer(), 1);
        EXPECT_EQ(d.s2->getLayer(), 2);
        EXPECT_EQ(layerProblems(d.g), "");
        EXPECT_EQ(linkProblems(d.g), "");
    }

    // s -> {t (1), u (placed on 3)}; layer 2 holds only the line's dummy. s
    // joins x -> t: its line is taken apart and s -> u built again, through 2.
    TEST(EditConsistency, ASourceJoiningALineLeavesTheLayersItsOldLineCrossed) {
        GraphicalHypergraph g("g");
        auto s = g.createNode("s", 0, 0, nullptr);
        auto t = g.createNode("t", 1, 0, s);
        auto f1 = g.createNode("f1", 1, 1, nullptr);
        auto f2 = g.createNode("f2", 2, 0, nullptr);
        auto u = g.createNode("u", 3, 0, nullptr);
        g.addTargetToEdge(lineFrom(g, s, t), u);
        g.removeNode(f2);
        g.removeNode(f1);
        auto x = g.createNode("x", 0, 1, nullptr);
        g.addConnection(x, t);
        ASSERT_EQ(u->getLayer(), 3);
        for (const auto& n : g.getLayers().at(2).nodes) ASSERT_TRUE(n->isDummy());

        g.addSourceToEdge(lineFrom(g, x, t), s);

        EXPECT_EQ(u->getLayer(), 3);
        EXPECT_TRUE(lineFrom(g, s, u));
        EXPECT_EQ(layerProblems(g), "");
        EXPECT_EQ(linkProblems(g), "");
    }

    // {p, w} -> c (placed on 3); layer 2 holds only the line's dummy. c joins
    // p -> y: its line is taken apart and w -> c built again, through 2.
    TEST(EditConsistency, ATargetJoiningALineLeavesTheLayersItsOldLineCrossed) {
        GraphicalHypergraph g("g");
        auto p = g.createNode("p", 0, 0, nullptr);
        auto w = g.createNode("w", 0, 1, nullptr);
        auto y = g.createNode("y", 1, 0, p);
        auto f = g.createNode("f", 2, 0, nullptr);
        auto c = g.createNode("c", 3, 0, nullptr);
        g.addConnection(p, c);
        g.addSourceToEdge(lineFrom(g, p, c), w);
        g.removeNode(f);
        ASSERT_EQ(c->getLayer(), 3);
        for (const auto& n : g.getLayers().at(2).nodes) ASSERT_TRUE(n->isDummy());

        g.addTargetToEdge(lineFrom(g, p, y), c);

        EXPECT_EQ(c->getLayer(), 3);
        EXPECT_TRUE(lineFrom(g, w, c));
        EXPECT_EQ(layerProblems(g), "");
        EXPECT_EQ(linkProblems(g), "");
    }

    // p -> v -> c (placed on 3); layer 2 holds only v -> c's dummy. Removing v
    // joins p to c, through the same layers: c stays.
    TEST(EditConsistency, RemovingAMiddleBoxLeavesAPlacedChildWhereItIs) {
        GraphicalHypergraph g("g");
        auto p = g.createNode("p", 0, 0, nullptr);
        auto v = g.createNode("v", 1, 0, p);
        auto f = g.createNode("f", 2, 0, nullptr);
        auto c = g.createNode("c", 3, 0, nullptr);
        g.addConnection(v, c);
        g.removeNode(f);
        ASSERT_EQ(c->getLayer(), 3);

        g.removeNode(v);

        EXPECT_EQ(c->getLayer(), 3);
        EXPECT_TRUE(lineFrom(g, p, c));
        EXPECT_EQ(layerProblems(g), "");
        EXPECT_EQ(linkProblems(g), "");
    }

    // But a layer that ends up empty is still closed up: removing the only
    // connection through layer 1 leaves nothing there.
    TEST(EditConsistency, ALayerLeftEmptyIsStillClosedUp) {
        TwoSourceLine d;
        ASSERT_TRUE(d.layerOneHoldsOnlyDummies());

        d.g.removeConnection(d.s1, d.t);

        EXPECT_EQ(d.s2->getLayer(), 1);
        EXPECT_EQ(d.t->getLayer(), 2);
        EXPECT_EQ(layerProblems(d.g), "");
        EXPECT_EQ(linkProblems(d.g), "");
    }

    // A line s -> {t, x} where t is equivalent to e, and e -> m -> x. A new
    // source deep down pushes t below it; e goes with t (equivalent boxes share
    // a layer), m below e, and x, though one of the targets moved first, must
    // end up below m too: every connection still goes down.
    TEST(EditConsistency, ATargetBelowAnotherTargetIsPlacedAfterIt) {
        GraphicalHypergraph g("g");
        auto a0 = g.createNode("a0", 0, 0, nullptr);
        auto a1 = g.createNode("a1", 1, 0, a0);
        auto a2 = g.createNode("a2", 2, 0, a1);
        auto a3 = g.createNode("a3", 3, 0, a2);
        auto s = g.createNode("s", 0, 1, nullptr);
        auto t = g.createNode("t", 1, 1, s);
        auto r = g.createNode("r", 0, 2, nullptr);
        auto e = g.createNode("e", 1, 2, r);
        auto m = g.createNode("m", 2, 1, e);
        auto x = g.createNode("x", 3, 1, m);
        auto line = lineFrom(g, s, t);
        ASSERT_TRUE(line);
        g.addTargetToEdge(line, x);
        ASSERT_TRUE(g.canAddEquivalence(t, e));
        g.addEquivalence(t, e);
        ASSERT_TRUE(line->containsTarget(t) && line->containsTarget(x));

        ASSERT_NO_THROW(g.addSourceToEdge(line, a3));

        for (const auto& edge : g.getAllHyperedges()) {
            int deepest_source = -1, shallowest_target = INT_MAX;
            for (const auto& src : edge->getSources()) deepest_source = std::max(deepest_source, src->getLayer());
            for (const auto& tgt : edge->getTargets()) shallowest_target = std::min(shallowest_target, tgt->getLayer());
            EXPECT_LT(deepest_source, shallowest_target);
        }
        EXPECT_GT(x->getLayer(), m->getLayer());
        EXPECT_EQ(t->getLayer(), e->getLayer());
        EXPECT_EQ(linkProblems(g), "");
    }

    // Every connection goes down, and every box is on the layer its parents
    // (or its desired layer) say: nothing left too high or too low.
    static std::string layeringProblems(const GraphicalHypergraph& g) {
        std::string out;
        for (const auto& edge : g.getAllHyperedges()) {
            int deepest_source = -1, shallowest_target = INT_MAX;
            for (const auto& src : edge->getSources()) deepest_source = std::max(deepest_source, src->getLayer());
            for (const auto& tgt : edge->getTargets()) shallowest_target = std::min(shallowest_target, tgt->getLayer());
            if (deepest_source >= shallowest_target) out += "a line going up; ";
        }
        for (const auto& n : g.getAllNodes()) {
            if (n->isDummy()) continue;
            std::vector<NodePtr> chain{ n }; // its equivalents share its layer
            for (const auto& c : g.getEquivalences())
                if (std::find(c.members.begin(), c.members.end(), n) != c.members.end()) chain = c.members;
            int rule = 0;
            for (const auto& m : chain)
                for (const auto& p : m->getParents()) rule = std::max(rule, p->getLayer() + 1);
            const int want = std::max(rule, n->getDesiredLayer());
            if (n->getLayer() != want && n->getDesiredLayer() == -1)
                out += n->getAttributes().name + " on " + std::to_string(n->getLayer()) + ", rule says " + std::to_string(rule) + "; ";
        }
        return out;
    }

    // The shape of N1 (fuzz seed 119): a line {n112, n123} -> {n120, n101, n118},
    // n120 equivalent to n119, and n119 -> n113 -> n118. Adding n144 (on n118's
    // layer) as a source sends the targets below it; n113 follows n119, and n118,
    // a target that hangs from n113, must end below it, not where it went first.
    TEST(Relocation, ATargetHangingFromAnotherMovedTargetEndsBelowIt) {
        GraphicalHypergraph g("g");
        auto n112 = g.createNode("n112", 0, 0, nullptr);
        auto n120 = g.createNode("n120", 1, 0, n112);
        auto line = lineFrom(g, n112, n120);
        ASSERT_TRUE(line);
        auto n123 = g.createNode("n123", 0, 1, nullptr);
        g.addSourceToEdge(line, n123);
        auto n101 = g.createNode("n101", 0, 2, nullptr);
        g.addTargetToEdge(line, n101);
        auto n119 = g.createNode("n119", 0, 3, nullptr);
        g.addEquivalence(n120, n119);
        auto n113 = g.createNode("n113", n119->getLayer() + 1, 0, n119);
        auto n118 = g.createNode("n118", n113->getLayer() + 1, 0, n113);
        g.addTargetToEdge(line, n118);
        auto n144 = g.createNode("n144", 0, 4, nullptr);
        g.Hypergraph::relocateNodeToLayer(n144, n118->getLayer());
        ASSERT_EQ(n120->getLayer(), 1);
        ASSERT_EQ(n113->getLayer(), 2);
        ASSERT_EQ(n118->getLayer(), 3);
        ASSERT_EQ(n144->getLayer(), 3);

        g.addSourceToEdge(line, n144);

        EXPECT_EQ(n144->getLayer(), 3);
        EXPECT_EQ(n120->getLayer(), 4);
        EXPECT_EQ(n119->getLayer(), 4);
        EXPECT_EQ(n101->getLayer(), 4);
        EXPECT_EQ(n113->getLayer(), 5);
        EXPECT_EQ(n118->getLayer(), 6);
        EXPECT_EQ(layeringProblems(g), "");
        EXPECT_EQ(linkProblems(g), "");
    }

    // relocateNodeToLayer takes the same path: a box moved down by hand drags
    // the chain hanging from it (c equivalent to d), what hangs from the chain
    // (e), and a box that hangs from both the moved box and e (f).
    TEST(Relocation, ABoxMovedByHandTakesItsChainAndWhatHangsFromIt) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto c = g.createNode("c", 1, 0, a);
        auto d = g.createNode("d", 0, 1, nullptr);
        g.addEquivalence(c, d);
        auto e = g.createNode("e", 2, 0, d);
        auto f = g.createNode("f", 3, 0, e);
        g.addConnection(a, f);
        // Keeps layers 0 and 1 from being left empty (closing them would bring
        // everything back up).
        auto z = g.createNode("z", 0, 1, nullptr);
        auto y = g.createNode("y", 1, 2, z);
        ASSERT_EQ(y->getLayer(), 1);
        ASSERT_EQ(c->getLayer(), 1);
        ASSERT_EQ(d->getLayer(), 1);

        g.Hypergraph::relocateNodeToLayer(a, 2);

        EXPECT_EQ(a->getLayer(), 2);
        EXPECT_EQ(c->getLayer(), 3);
        EXPECT_EQ(d->getLayer(), 3);
        EXPECT_EQ(e->getLayer(), 4);
        EXPECT_EQ(f->getLayer(), 5);
        EXPECT_EQ(layeringProblems(g), "");
        EXPECT_EQ(linkProblems(g), "");
    }

    // A chain dragged along its row far enough to pass other boxes moves as a
    // whole; dropped between two members of another chain, it goes to that
    // chain's nearer end instead of splitting it.
    TEST(Relocation, AChainDroppedInsideAnotherGoesToItsNearerEnd) {
        GraphicalHypergraph g("g");
        auto p = g.createNode("p", 0, 0, nullptr);
        auto q = g.createNode("q", 0, 1, nullptr);
        auto t = g.createNode("t", 0, 2, nullptr);
        auto r = g.createNode("r", 0, 3, nullptr);
        auto s = g.createNode("s", 0, 4, nullptr);
        g.addEquivalence(p, q);
        g.addEquivalence(q, t);
        g.addEquivalence(r, s);
        g.computeLayout();
        auto order = [&] {
            std::string names;
            for (const auto& n : g.getLayerData(0).nodes) names += n->getName();
            return names;
        };
        ASSERT_EQ(order(), "pqtrs");

        // Between p and q: past the boxes next to the chain, so it moves as a whole.
        g.relocateNodeInLayer(r, (g.getX(p) + g.getX(q)) / 2.0);

        EXPECT_EQ(order(), "rspqt");
        EXPECT_EQ(layeringProblems(g), "");
    }

    // ── Reachability ──────────────────────────────────────────────────────────

    // A ladder of 2 boxes per layer, each joined to both boxes of the next:
    // 2^40 paths from the top, 80 boxes. Walking every path never ends; walking
    // every box once is instant.
    TEST(EditConsistency, AncestorsAndDescendantsVisitEachBoxOnce) {
        Hypergraph g("g");
        constexpr int LAYERS = 40;
        std::vector<NodePtr> left, right;
        left.push_back(g.createNode("l0", 0, 0, nullptr));
        right.push_back(g.createNode("r0", 0, 1, nullptr));
        for (int i = 1; i < LAYERS; ++i) {
            left.push_back(g.createNode("l" + std::to_string(i), i, 0, left.back()));
            right.push_back(g.createNode("r" + std::to_string(i), i, 1, right[i - 1]));
            g.addConnection(left[i - 1], right[i]);
            g.addConnection(right[i - 1], left[i]);
        }

        const auto start = std::chrono::steady_clock::now();
        const auto below = left.front()->getAllDescendants();
        const auto above = left.back()->getAllAncestors();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        EXPECT_EQ(below.size(), static_cast<size_t>(2 * (LAYERS - 1)));
        EXPECT_EQ(above.size(), static_cast<size_t>(2 * (LAYERS - 1)));
        EXPECT_LT(seconds, 1.0);
        EXPECT_FALSE(g.canAddConnection(left.back(), left.front()));
    }

    // ── Reading a saved diagram ───────────────────────────────────────────────

    static nlohmann::json jsonOf(const GraphicalHypergraph& g) {
        nlohmann::json j;
        g.toJSON(j);
        return j;
    }

    static GraphicalHypergraph laidOutChain() {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto b = g.createNode("b", 1, 0, a);
        auto c = g.createNode("c", 2, 0, b);
        auto x = g.createNode("x", 0, 1, nullptr);
        g.addConnection(x, c);
        g.computeLayout();
        return g;
    }

    TEST(SavedDiagram, IsWrittenTheSameEveryTime) {
        GraphicalHypergraph g = laidOutChain();
        EXPECT_EQ(jsonOf(g).dump(), jsonOf(g).dump());
        EXPECT_EQ(jsonOf(g).dump(), jsonOf(GraphicalHypergraph::fromJSON(jsonOf(g))).dump());
    }

    TEST(SavedDiagram, ABoxOnTheWrongLayerIsRefused) {
        nlohmann::json j = jsonOf(laidOutChain());
        j["nodes"][0]["layer"] = 7;
        EXPECT_THROW(GraphicalHypergraph::fromJSON(j), std::runtime_error);
    }

    TEST(SavedDiagram, AConnectionToAnUnknownBoxIsRefused) {
        nlohmann::json j = jsonOf(laidOutChain());
        for (auto& e : j["edges"]) if (!e["segment"].get<bool>()) { e["targets"][0] = 9999; break; }
        EXPECT_ANY_THROW(GraphicalHypergraph::fromJSON(j));
    }

    TEST(SavedDiagram, AConnectionGoingUpIsRefused) {
        nlohmann::json j = jsonOf(laidOutChain());
        for (auto& e : j["edges"]) {
            if (e["segment"].get<bool>()) continue;
            std::swap(e["sources"], e["targets"]);
            break;
        }
        EXPECT_ANY_THROW(GraphicalHypergraph::fromJSON(j));
    }

    // Two lines both joining b to c: removing the connection would leave one of
    // them drawn with no link behind it. The app never writes this.
    TEST(SavedDiagram, AConnectionInTwoLinesIsRefused) {
        nlohmann::json j = jsonOf(laidOutChain());
        int b = -1, c = -1, next_id = 0;
        for (const auto& n : j["nodes"]) {
            if (n.value("name", "") == "b") b = n["id"].get<int>();
            if (n.value("name", "") == "c") c = n["id"].get<int>();
        }
        for (const auto& e : j["edges"]) next_id = std::max(next_id, e["id"].get<int>() + 1);
        ASSERT_GE(b, 0);
        ASSERT_GE(c, 0);
        j["edges"].push_back({ { "id", next_id }, { "layer", 1 }, { "segment", false }, { "origin", nullptr },
                               { "continuous", true }, { "sources", { b } }, { "targets", { c } } });
        for (auto& layer : j["layers"]) if (layer["index"] == 1) layer["outgoing_edges"].push_back(next_id);
        EXPECT_THROW(GraphicalHypergraph::fromJSON(j), std::runtime_error);
    }

    // A box placed lower than its parents need, in a file from before desired
    // layers were saved: it is read as placed there, so no edit pulls it up.
    TEST(SavedDiagram, ABoxPlacedLowerInAnOlderFileStaysThere) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        g.createNode("b", 1, 0, a);
        auto y = g.createNode("y", 1, 1, nullptr); // a root put on layer 1 by hand
        g.computeLayout();
        ASSERT_EQ(y->getLayer(), 1);
        nlohmann::json j = jsonOf(g);
        for (auto& n : j["nodes"]) n.erase("desired_layer");

        GraphicalHypergraph read = GraphicalHypergraph::fromJSON(j);
        for (const auto& n : read.getAllNodes()) {
            if (n->getName() == "y") EXPECT_EQ(n->getDesiredLayer(), 1);
            else if (!n->isDummy()) EXPECT_EQ(n->getDesiredLayer(), -1) << n->getName();
        }
    }

    TEST(SavedDiagram, AnIncompleteDrawingIsLaidOutAgain) {
        GraphicalHypergraph g = laidOutChain();
        nlohmann::json j = jsonOf(g);
        j["layout"]["node_layout"].erase(0);
        GraphicalHypergraph read = GraphicalHypergraph::fromJSON(j);
        // Nothing is drawn from half a layout: it is empty, and laying it out
        // again gives every box a place.
        EXPECT_TRUE(read.getNodeLayout().empty());
        read.computeLayout();
        EXPECT_EQ(read.getNodeLayout().size(), read.getAllNodes().size());
    }

    // ── Numbers in a saved diagram ────────────────────────────────────────────

    TEST(SavedDiagram, AnIdThatIsNotAWholeIntIsRefused) {
        for (const nlohmann::json id : { nlohmann::json(1.5), nlohmann::json(4294967297ull),
                                         nlohmann::json(-4294967297ll), nlohmann::json("0") }) {
            nlohmann::json j = jsonOf(laidOutChain());
            j["nodes"][0]["id"] = id;
            EXPECT_THROW(GraphicalHypergraph::fromJSON(j), std::exception) << id.dump();
        }
    }

    TEST(SavedDiagram, ARepeatedIdIsRefused) {
        nlohmann::json j = jsonOf(laidOutChain());
        j["nodes"][1]["id"] = j["nodes"][0]["id"];
        EXPECT_THROW(GraphicalHypergraph::fromJSON(j), std::runtime_error);
        j = jsonOf(laidOutChain());
        j["edges"][1]["id"] = j["edges"][0]["id"];
        EXPECT_THROW(GraphicalHypergraph::fromJSON(j), std::runtime_error);
    }

    // "0abc" is not read as layer 0: the drawing is not used (and is made again),
    // while the boxes and connections open.
    TEST(SavedDiagram, ALayerHeightKeyMustBeAllNumber) {
        nlohmann::json j = jsonOf(laidOutChain());
        auto& heights = j["layout"]["layer_layout"];
        heights["0abc"] = heights["0"];
        heights.erase("0");
        GraphicalHypergraph read = GraphicalHypergraph::fromJSON(j);
        EXPECT_TRUE(read.getLayerLayout().empty());
        EXPECT_EQ(read.getAllNodes().size(), laidOutChain().getAllNodes().size());
    }

    // Damage only in the drawing (a key missing, a box or line it does not know,
    // a value of another type) does not keep the diagram from opening: its
    // drawing is dropped and made again, as an incomplete one is.
    TEST(SavedDiagram, ADrawingThatCannotBeReadIsLaidOutAgain) {
        const auto damages = std::vector<std::function<void(nlohmann::json&)>>{
            [](nlohmann::json& l) { l["node_layout"][0].erase("target_ports"); },
            [](nlohmann::json& l) { l["node_layout"][0]["node_id"] = 9999; },
            [](nlohmann::json& l) { l["node_layout"][0]["x"] = "x"; },
            [](nlohmann::json& l) { l["edge_layout"][0]["edge_id"] = 9999; },
            [](nlohmann::json& l) { l["layer_layout"]["0"] = nlohmann::json::array(); },
            [](nlohmann::json& l) { l.erase("edge_layout"); },
            [](nlohmann::json& l) { l = 7; },
        };
        for (size_t k = 0; k < damages.size(); ++k) {
            nlohmann::json j = jsonOf(laidOutChain());
            damages[k](j["layout"]);
            GraphicalHypergraph read("r");
            ASSERT_NO_THROW(read = GraphicalHypergraph::fromJSON(j)) << "damage " << k;
            EXPECT_TRUE(read.getNodeLayout().empty()) << "damage " << k;
            read.computeLayout();
            EXPECT_EQ(read.getNodeLayout().size(), read.getAllNodes().size()) << "damage " << k;
        }
    }

    // ── A saved drawing must follow the drawing rules ─────────────────────────
    //
    // A drawing that breaks one is not refused: it is dropped, and the diagram
    // is laid out again (see layoutIsComplete).

    static nlohmann::json& placeOf(nlohmann::json& j, const std::string& name) {
        int id = -1;
        for (const auto& n : j["nodes"]) if (n.value("name", "") == name) id = n["id"].get<int>();
        for (auto& p : j["layout"]["node_layout"]) if (p["node_id"].get<int>() == id) return p;
        throw std::logic_error("no box " + name);
    }

    // Moves a box with its ports, as a drawing would.
    static void shift(nlohmann::json& place, double dx) {
        place["x"] = place["x"].get<double>() + dx;
        for (const char* side : { "source_ports", "target_ports" })
            for (auto& port : place[side]) port["x"] = port["x"].get<double>() + dx;
    }

    static bool keepsItsDrawing(const nlohmann::json& j, const LayoutSettings& settings = {}) {
        return !GraphicalHypergraph::fromJSON(j, settings).getNodeLayout().empty();
    }

    // Two boxes side by side, with no lines.
    static GraphicalHypergraph laidOutPair(const LayoutSettings& settings = {}) {
        GraphicalHypergraph g("g");
        g.setLayoutSettings(settings);
        g.createNode("a", 0, 0, nullptr);
        g.createNode("b", 0, 1, nullptr);
        g.computeLayout();
        return g;
    }

    TEST(SavedDrawing, TheDrawingTheAppMadeIsKept) {
        EXPECT_TRUE(keepsItsDrawing(jsonOf(laidOutChain())));
        EXPECT_TRUE(keepsItsDrawing(jsonOf(laidOutPair())));
    }

    TEST(SavedDrawing, BoxesOutOfTheirRowOrderAreLaidOutAgain) {
        nlohmann::json j = jsonOf(laidOutPair());
        const double xa = placeOf(j, "a")["x"].get<double>(), xb = placeOf(j, "b")["x"].get<double>();
        shift(placeOf(j, "a"), xb - xa);
        shift(placeOf(j, "b"), xa - xb);
        EXPECT_FALSE(keepsItsDrawing(j));
    }

    TEST(SavedDrawing, BoxesCloserThanTheSeparationAreLaidOutAgain) {
        GraphicalHypergraph g = laidOutPair();
        const auto& nodes = g.getLayers().at(0).nodes;
        const double need = (nodes[0]->getWidth() + nodes[1]->getWidth()) / 2.0 + g.getLayoutSettings().block_sep;
        nlohmann::json j = jsonOf(g);
        const double xa = placeOf(j, "a")["x"].get<double>(), xb = placeOf(j, "b")["x"].get<double>();
        // Exactly the separation is fine; any closer is not.
        shift(placeOf(j, "b"), xa + need - xb);
        EXPECT_TRUE(keepsItsDrawing(j));
        shift(placeOf(j, "b"), -1.0);
        EXPECT_FALSE(keepsItsDrawing(j));
    }

    TEST(SavedDrawing, IsMeasuredByTheSettingsItIsOpenedWith) {
        LayoutSettings wide;
        wide.block_sep = 150;
        // Drawn with wider gaps than asked for: still a good drawing.
        EXPECT_TRUE(keepsItsDrawing(jsonOf(laidOutPair(wide))));
        // Drawn with narrower gaps than the project has: drawn again.
        EXPECT_FALSE(keepsItsDrawing(jsonOf(laidOutPair()), wide));
        // Bigger default boxes need more room too.
        LayoutSettings big;
        big.box_sizes.rectangle.width = MAX_NODE_WIDTH;
        EXPECT_FALSE(keepsItsDrawing(jsonOf(laidOutPair()), big));
    }

    TEST(SavedDrawing, AnOpenedDiagramTakesTheSettingsItWasCheckedWith) {
        LayoutSettings wide;
        wide.block_sep = 150;
        GraphicalHypergraph read = GraphicalHypergraph::fromJSON(jsonOf(laidOutPair(wide)), wide);
        EXPECT_EQ(read.getLayoutSettings(), wide.clamped());
        const auto before = read.getNodeLayout().begin()->second.x;
        read.setLayoutSettings(wide); // the same: nothing is laid out again
        EXPECT_EQ(read.getNodeLayout().begin()->second.x, before);
    }

    TEST(SavedDrawing, APortOutsideItsBoxIsLaidOutAgain) {
        GraphicalHypergraph g = laidOutChain();
        nlohmann::json j = jsonOf(g);
        auto& ports = placeOf(j, "a")["source_ports"];
        ASSERT_FALSE(ports.empty());
        ports[0]["x"] = placeOf(j, "a")["x"].get<double>() + MAX_NODE_WIDTH;
        EXPECT_FALSE(keepsItsDrawing(j));
    }

    TEST(SavedDrawing, AFarAwayBoxIsLaidOutAgain) {
        nlohmann::json j = jsonOf(laidOutPair());
        shift(placeOf(j, "b"), 1e12);
        EXPECT_FALSE(keepsItsDrawing(j));
    }

    // ── The two rules about neighbouring lines ────────────────────────────────
    //
    // Each test starts from a drawing the app made, which follows every rule,
    // breaks one rule only, and checks that layoutProblem names that rule; a
    // change just short of breaking it must still pass. Then a file carrying
    // the broken drawing must open without it.

    // Two lines from boxes a and b to the same boxes c and d: c and d each
    // receive both lines (two ports on their top side), and the two bars both
    // reach from c to d, so they overlap and are stacked.
    class SharedTargets : public GraphicalHypergraph {
    public:
        SharedTargets() : GraphicalHypergraph("g") {
            a = createNode("a", 0, 0, nullptr);
            b = createNode("b", 0, 1, nullptr);
            c = createNode("c", 1, 0, nullptr);
            d = createNode("d", 1, 1, nullptr);
            left = createHyperedge({ a }, { c, d }, 0);
            right = createHyperedge({ b }, { c, d }, 0);
            computeLayout();
        }
        using GraphicalHypergraph::layoutProblem;
        std::string problem() const { return layoutProblem().value_or(""); }
        std::vector<Port>& targetPorts(const NodePtr& n) { return node_layout_.at(n.get()).target_ports; }
        std::vector<Port>& sourcePorts(const NodePtr& n) { return node_layout_.at(n.get()).source_ports; }
        void moveBox(const NodePtr& n, double x) { node_layout_.at(n.get()).x = x; }
        double& barOf(const HyperedgePtr& e) { return edge_layout_.at(e.get()); }
        double& heightOf(int layer) { return layer_layout_.at(layer); }
        bool fileOpensWithoutTheDrawing() const {
            return GraphicalHypergraph::fromJSON(jsonOf(*this)).getNodeLayout().empty();
        }
        NodePtr a, b, c, d;
        HyperedgePtr left, right;
    };

    TEST(DrawingRules, TheSharedTargetsDrawingFollowsEveryRule) {
        SharedTargets g;
        ASSERT_EQ(g.a->getLayer(), 0);
        ASSERT_EQ(g.c->getLayer(), 1);
        ASSERT_EQ(g.d->getLayer(), 1);
        ASSERT_NO_THROW(GraphicalHypergraph::fromJSON(jsonOf(g))); // well formed
        EXPECT_EQ(g.problem(), "");
        EXPECT_FALSE(g.fileOpensWithoutTheDrawing());
        // What the next tests break.
        EXPECT_EQ(g.targetPorts(g.c).size(), 2u);
        EXPECT_GE(std::abs(g.barOf(g.left) - g.barOf(g.right)), g.getLayoutSettings().horizontal_sep - 1e-9);
    }

    TEST(DrawingRules, TwoLinesReachingABoxAtOneXAreRefused) {
        SharedTargets g;
        auto& ports = g.targetPorts(g.c);
        ASSERT_EQ(ports.size(), 2u);
        const double first = ports[0].x;
        // On top of each other: the two lines would be drawn as one.
        ports[1].x = first;
        EXPECT_EQ(g.problem(), "two ports at the same place");
        EXPECT_TRUE(g.fileOpensWithoutTheDrawing());
    }

    TEST(DrawingRules, OverlappingBarsCloserThanTheSeparationAreRefused) {
        SharedTargets g;
        const double sep = g.getLayoutSettings().horizontal_sep;
        const bool left_higher = g.barOf(g.left) > g.barOf(g.right);
        const double upper = left_higher ? g.barOf(g.left) : g.barOf(g.right);
        double& lower = left_higher ? g.barOf(g.right) : g.barOf(g.left);
        // Exactly horizontal_sep apart: fine.
        lower = upper - sep;
        EXPECT_EQ(g.problem(), "");
        // One pixel closer: the two bars would touch.
        lower = upper - sep + 1.0;
        EXPECT_EQ(g.problem(), "bars on top of each other in layer gap 0");
        // At the same height: drawn as one bar.
        lower = upper;
        EXPECT_EQ(g.problem(), "bars on top of each other in layer gap 0");
        // In a file, the heights are worked out again (see SavedDrawing).
        EXPECT_FALSE(g.fileOpensWithoutTheDrawing());
    }

    TEST(DrawingRules, LayersTooCloseAreRefused) {
        SharedTargets g;
        g.heightOf(1) = g.heightOf(0) - 1.0;
        EXPECT_EQ(g.problem(), "layer 1 too close to the one above");
    }

    TEST(DrawingRules, BarsTouchingTheBoxesAreRefused) {
        SharedTargets g;
        g.barOf(g.left) += g.getLayoutSettings().horizontal_sep + 5.0;
        g.barOf(g.right) += g.getLayoutSettings().horizontal_sep + 5.0;
        EXPECT_EQ(g.problem(), "bar too close to the boxes in layer gap 0");
    }

    // Two lines side by side, {a}->{c,d} and {b}->{e,f}: their bars are far
    // apart sideways, so they may (and do) share a height.
    class SideBySide : public GraphicalHypergraph {
    public:
        SideBySide() : GraphicalHypergraph("g") {
            a = createNode("a", 0, 0, nullptr);
            b = createNode("b", 0, 1, nullptr);
            c = createNode("c", 1, 0, nullptr);
            d = createNode("d", 1, 1, nullptr);
            e = createNode("e", 1, 2, nullptr);
            f = createNode("f", 1, 3, nullptr);
            left = createHyperedge({ a }, { c, d }, 0);
            right = createHyperedge({ b }, { e, f }, 0);
            computeLayout();
        }
        std::string problem() const { return layoutProblem().value_or(""); }
        // The x's a line's bar reaches between (its ports'), as assignYCoordinates.
        std::pair<double, double> spanOf(const HyperedgePtr& line) const {
            double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
            for (const auto& [node, layout] : node_layout_)
                for (const auto* ports : { &layout.source_ports, &layout.target_ports })
                    for (const auto& port : *ports)
                        if (port.edge == line.get()) { lo = std::min(lo, port.x); hi = std::max(hi, port.x); }
            return { lo, hi };
        }
        double& barOf(const HyperedgePtr& line) { return edge_layout_.at(line.get()); }
        NodePtr a, b, c, d, e, f;
        HyperedgePtr left, right;
    };

    TEST(DrawingRules, BarsFarApartSidewaysMayShareAHeight) {
        SideBySide g;
        const auto [left_lo, left_hi] = g.spanOf(g.left);
        const auto [right_lo, right_hi] = g.spanOf(g.right);
        ASSERT_LT(left_lo, left_hi);   // real bars, not straight lines
        ASSERT_LT(right_lo, right_hi);
        ASSERT_GT(right_lo - left_hi, MIN_VERTICAL_SEP); // apart sideways
        EXPECT_EQ(g.barOf(g.left), g.barOf(g.right));
        EXPECT_EQ(g.problem(), "");
    }

    // ── A saved diagram is a proper layered poset ─────────────────────────────

    static int idOf(const nlohmann::json& j, const std::string& name) {
        for (const auto& n : j["nodes"]) if (n.value("name", "") == name) return n["id"].get<int>();
        return -1;
    }
    static std::set<std::pair<std::string, std::string>> connectionsOf(const GraphicalHypergraph& g) {
        std::set<std::pair<std::string, std::string>> out;
        for (const auto& e : g.getAllHyperedges())
            if (!e->isSegment())
                for (const auto& s : e->getSources())
                    for (const auto& t : e->getTargets()) out.emplace(s->getName(), t->getName());
        return out;
    }

    // a -> b -> c with a -> c as well, which the path through b implies. Versions
    // 1.0.0 and 1.0.1 could save one. It is taken out on reading: nothing is lost,
    // and the graph is a partial order's diagram again.
    TEST(SavedDiagram, AnImpliedConnectionIsTakenOut) {
        // a -> c is long: it needs a dummy in b's layer. A file with it is made
        // from the diagram where a and c are only joined that way, plus a -> b -> c.
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto b = g.createNode("b", 1, 0, nullptr);
        auto c = g.createNode("c", 2, 0, nullptr);
        auto d = g.createNode("d", 2, 1, nullptr);
        g.addConnection(a, c);
        g.addTargetToEdge(g.getAllHyperedges().front()->isSegment() ? g.getAllHyperedges().front()->getOrigin().lock()
                                                                    : g.getAllHyperedges().front(), d);
        g.computeLayout();
        nlohmann::json j = jsonOf(g);
        ASSERT_EQ(b->getLayer(), 1);
        int next_id = 0;
        for (const auto& e : j["edges"]) next_id = std::max(next_id, e["id"].get<int>() + 1);
        for (const auto& [from, to, layer] : { std::tuple{ "a", "b", 0 }, std::tuple{ "b", "c", 1 } }) {
            j["edges"].push_back({ { "id", next_id }, { "layer", layer }, { "segment", false }, { "origin", nullptr },
                                   { "continuous", true }, { "sources", { idOf(j, from) } }, { "targets", { idOf(j, to) } } });
            for (auto& l : j["layers"]) if (l["index"] == layer) l["outgoing_edges"].push_back(next_id);
            ++next_id;
        }

        const GraphicalHypergraph read = GraphicalHypergraph::fromJSON(j);
        using Pairs = std::set<std::pair<std::string, std::string>>;
        EXPECT_EQ(connectionsOf(read), (Pairs{ { "a", "b" }, { "b", "c" }, { "a", "d" } }));
        for (const auto& n : read.getAllNodes())
            if (!n->isDummy()) EXPECT_EQ(n->getLayer(), n->getName() == "a" ? 0 : n->getName() == "b" ? 1 : 2) << n->getName();
        // What was read is well formed, and reads back the same.
        GraphicalHypergraph again = read.clone();
        again.computeLayout();
        EXPECT_EQ(connectionsOf(GraphicalHypergraph::fromJSON(jsonOf(again))), connectionsOf(read));
    }

    // The boxes of a joint diagram keep the diagrams they came from when a
    // connection (and its dummies) is taken out on reading.
    TEST(SavedDiagram, TakingOutAConnectionKeepsWhereTheJointsBoxesCameFrom) {
        nlohmann::json j;
        {
            const auto joint = JointGraphicalHypergraph::create("joint");
            GraphicalHypergraph one("one"), two("two");
            auto a = one.createNode("a", 0, 0, nullptr);
            auto b = one.createNode("b", 1, 0, a);
            auto c = one.createNode("c", 2, 0, b);
            auto x = one.createNode("x", 0, 1, nullptr);
            one.addConnection(x, c); // long: a dummy among the boxes
            two.createNode("p", 0, 0, nullptr);
            one.computeLayout();
            two.computeLayout();
            joint->addHypergraph(one, 0.0);
            joint->addHypergraph(two, 900.0);
            joint->toJSON(j);
        }
        // a -> c, through the layers x's line already has a dummy in.
        for (auto& e : j["edges"]) {
            const int x = idOf(j, "x"), a = idOf(j, "a");
            const auto sources = e["sources"].get<std::vector<int>>();
            if (std::find(sources.begin(), sources.end(), x) != sources.end()) e["sources"].push_back(a);
        }
        const auto joint = JointGraphicalHypergraph::fromJSON(j);
        std::string p_from, x_from;
        for (const auto& n : joint->getAllNodes()) {
            if (n->isDummy()) continue;
            const auto from = joint->graphsOf(n.get());
            ASSERT_EQ(from.size(), 1u) << n->getName();
            if (n->getName() == "p") p_from = *from.begin();
            if (n->getName() == "x") x_from = *from.begin();
        }
        for (const auto& n : joint->getAllNodes())
            if (!n->isDummy() && n->getName() != "p") EXPECT_EQ(*joint->graphsOf(n.get()).begin(), x_from) << n->getName();
        EXPECT_NE(p_from, x_from);
        EXPECT_FALSE(connectionsOf(*joint).count({ "a", "c" }));
        EXPECT_TRUE(connectionsOf(*joint).count({ "x", "c" }));
    }

    // A long line is one segment per layer gap, through one dummy per layer:
    // with a segment missing one of its boxes, that box's line was not drawn.
    TEST(SavedDiagram, ALongLineMustReachEveryBoxOfIts) {
        GraphicalHypergraph g("g");
        auto a = g.createNode("a", 0, 0, nullptr);
        auto b = g.createNode("b", 1, 0, a);
        auto c = g.createNode("c", 2, 0, b);
        auto d = g.createNode("d", 2, 1, b);
        auto x = g.createNode("x", 0, 1, nullptr);
        HyperedgePtr line = g.addConnection(x, c);
        g.addTargetToEdge(line, d);
        g.computeLayout();
        const nlohmann::json whole = jsonOf(g);
        ASSERT_NO_THROW(GraphicalHypergraph::fromJSON(whole));
        nlohmann::json j = whole;
        const int id = idOf(j, "d");
        int cut = 0;
        for (auto& e : j["edges"]) {
            if (!e["segment"].get<bool>()) continue;
            auto targets = e["targets"].get<std::vector<int>>();
            const auto at = std::find(targets.begin(), targets.end(), id);
            if (at == targets.end() || targets.size() < 2) continue;
            targets.erase(at);
            e["targets"] = targets;
            ++cut;
        }
        ASSERT_EQ(cut, 1);
        EXPECT_THROW(GraphicalHypergraph::fromJSON(j), std::runtime_error);
    }

    // ── The drawing's spaces ──────────────────────────────────────────────────

    TEST(DrawingRules, PortsCrowdedTogetherAreRefused) {
        SharedTargets g;
        auto& ports = g.targetPorts(g.c);
        ASSERT_EQ(ports.size(), 2u);
        const double even = g.c->getWidth() / 3.0;
        ports[1].x = ports[0].x + even / 2.0; // half the even spacing: as the layout may leave them
        EXPECT_EQ(g.problem(), "");
        ports[1].x = ports[0].x + even / 50.0;
        EXPECT_EQ(g.problem(), "ports too close together");
        EXPECT_TRUE(g.fileOpensWithoutTheDrawing());
    }

    TEST(DrawingRules, APortAtTheCornerOfItsBoxIsRefused) {
        SharedTargets g;
        auto& ports = g.targetPorts(g.c);
        const double corner = g.getNodeLayout().at(g.c.get()).x - g.c->getWidth() / 2.0;
        (ports[0].x < ports[1].x ? ports[0] : ports[1]).x = corner + 0.1;
        EXPECT_EQ(g.problem(), "port at the corner of its box");
        EXPECT_TRUE(g.fileOpensWithoutTheDrawing());
    }

    // {a}->{c,d} and {b}->{e,f}, side by side: b's line, moved so that it comes
    // down where a's goes down to d, would be drawn on top of it.
    TEST(DrawingRules, TwoLinesOnOneVerticalAreRefused) {
        SharedTargets g;
        // The line whose bar is lower comes down from its box through the
        // height at which the other's goes down to c and d.
        const bool left_lower = g.barOf(g.left) < g.barOf(g.right);
        const NodePtr from = left_lower ? g.a : g.b;
        const HyperedgePtr other = left_lower ? g.right : g.left;
        double& source = g.sourcePorts(from).front().x;
        for (const auto& target : { g.c, g.d })
            for (const auto& port : g.targetPorts(target)) {
                if (port.edge != other.get()) continue;
                g.moveBox(from, port.x);
                source = port.x;
                if (g.problem() == "boxes of layer 0 out of order or too close") continue; // not this one
                EXPECT_EQ(g.problem(), "two lines on top of each other in layer gap 0");
                return;
            }
        FAIL() << "the box could not be put there";
    }

    // Many boxes joined to many others by lines of their own: there is no room
    // for the usual spaces, and port assignment draws what it can. That drawing
    // is the app's: it is kept, or it would be made again at every opening.
    TEST(DrawingRules, ACrowdedDrawingTheAppMadeIsKept) {
        for (int k : { 7, 8, 9 }) {
            GraphicalHypergraph g("g");
            std::vector<NodePtr> top, low;
            for (int i = 0; i < k; ++i) top.push_back(g.createNode("t" + std::to_string(i), 0, -1, nullptr));
            for (int i = 0; i < k; ++i) low.push_back(g.createNode("l" + std::to_string(i), 1, -1, top[i]));
            for (int i = 0; i < k; i += k == 7 ? 1 : 2)
                for (int l = 0; l < k; ++l) if (l != i) g.addConnection(top[i], low[l]);
            g.computeLayout();
            EXPECT_TRUE(keepsItsDrawing(jsonOf(g))) << k;
        }
    }

    // A box is drawn as wide as its lines need: spread evenly, the ports of a side
    // stay MIN_EVEN_PORT_SPACING apart. The size the user chose is kept, and comes
    // back when the lines go.
    TEST(DrawingRules, ABoxIsAsWideAsItsLinesNeed) {
        for (const auto shape : { NodeShape::Rectangle, NodeShape::Circle, NodeShape::Rhombus }) {
            GraphicalHypergraph g("g");
            NodeAttributes chosen("hub");
            chosen.shape = shape;
            chosen.width = 60.0;
            const NodePtr hub = g.createNode(chosen, 0, -1, nullptr);
            std::vector<NodePtr> low;
            for (int i = 0; i < 30; ++i) low.push_back(g.createNode("l" + std::to_string(i), 1, -1, hub));
            g.computeLayout();
            ASSERT_EQ(g.getNodeLayout().at(hub.get()).source_ports.size(), 30u);
            EXPECT_DOUBLE_EQ(hub->getWidth(), MIN_EVEN_PORT_SPACING * 31);
            EXPECT_EQ(hub->getAttributes().width, 60.0);
            EXPECT_DOUBLE_EQ(low[0]->getWidth(), NODE_WIDTH);
            EXPECT_TRUE(keepsItsDrawing(jsonOf(g)));

            const GraphicalHypergraph copy = g.clone();
            EXPECT_DOUBLE_EQ(copy.getAllNodes().front()->getWidth(), hub->getWidth());
            const GraphicalHypergraph read = GraphicalHypergraph::fromJSON(jsonOf(g));
            EXPECT_DOUBLE_EQ(read.getAllNodes().front()->getWidth(), hub->getWidth());

            for (int i = 5; i < 30; ++i) g.removeNode(low[i]);
            g.computeLayout();
            EXPECT_DOUBLE_EQ(hub->getWidth(), 60.0);
        }
    }

    // However crowded, two lines never leave or reach a box closer than
    // MIN_PORT_SPACING, with the optimiser or without it.
    TEST(DrawingRules, PortsStayApartInCrowdedDrawings) {
        for (const bool mip : { true, false }) {
            port_assignment_mip::setEnabled(mip);
            for (const auto& [k, every] : { std::pair{ 9, 3 }, { 12, 2 }, { 15, 3 }, { 21, 2 } }) {
                GraphicalHypergraph g("g");
                std::vector<NodePtr> top, low;
                for (int i = 0; i < k; ++i) top.push_back(g.createNode("t" + std::to_string(i), 0, -1, nullptr));
                for (int i = 0; i < k; ++i) low.push_back(g.createNode("l" + std::to_string(i), 1, -1, top[i]));
                for (int i = 0; i < k; i += every)
                    for (int l = 0; l < k; ++l) if (l != i) g.addConnection(top[i], low[l]);
                g.computeLayout({}, SolveBudget::quick());
                double least = MIN_PORT_SPACING;
                for (const auto& [n, layout] : g.getNodeLayout()) {
                    if (n->isDummy()) continue;
                    for (const auto* ports : { &layout.source_ports, &layout.target_ports })
                        for (size_t i = 1; i < ports->size(); ++i)
                            least = std::min(least, (*ports)[i].x - (*ports)[i - 1].x);
                }
                EXPECT_GE(least, MIN_PORT_SPACING - 1e-6) << k << " boxes, one in " << every << (mip ? "" : ", greedy");
                EXPECT_TRUE(keepsItsDrawing(jsonOf(g))) << k;
            }
        }
        port_assignment_mip::setEnabled(true);
    }

    // A dummy's line keeps clear of the boxes beside it.
    class LineBesideABox : public GraphicalHypergraph {
    public:
        LineBesideABox() : GraphicalHypergraph("g") {
            a = createNode("a", 0, 0, nullptr);
            b = createNode("b", 1, 0, a);
            c = createNode("c", 2, 0, b);
            x = createNode("x", 0, 1, nullptr);
            addConnection(x, c);
            computeLayout();
            for (const auto& n : getAllNodes()) if (n->isDummy()) dummy = n;
        }
        std::string problem() const { return layoutProblem().value_or(""); }
        NodeLayout& at(const NodePtr& n) { return node_layout_.at(n.get()); }
        NodePtr a, b, c, x, dummy;
    };

    TEST(DrawingRules, ALineThroughTheNextBoxIsRefused) {
        LineBesideABox g;
        ASSERT_TRUE(g.dummy);
        ASSERT_EQ(g.problem(), "");
        const double b = g.at(g.b).x;
        for (auto* ports : { &g.at(g.dummy).source_ports, &g.at(g.dummy).target_ports })
            for (auto& port : *ports) port.x = b; // the bend point stays; its line goes through b
        EXPECT_EQ(g.problem(), "line too close to a box in layer 1");
        EXPECT_TRUE(GraphicalHypergraph::fromJSON(jsonOf(g)).getNodeLayout().empty());
    }

    // The heights follow from where the boxes and ports are across: they are
    // worked out on reading, so a file with others (an older version spaced the
    // bars differently) opens with its drawing, at the right heights.
    TEST(SavedDrawing, TheHeightsAreWorkedOutOnReading) {
        const nlohmann::json whole = jsonOf(laidOutChain());
        const auto damages = std::vector<std::function<void(nlohmann::json&)>>{
            [](nlohmann::json& l) { for (auto& bar : l["edge_layout"]) bar["y"] = bar["y"].get<double>() + 5.0; },
            [](nlohmann::json& l) { l["layer_layout"]["1"] = l["layer_layout"]["0"]; },
            [](nlohmann::json& l) { l["layer_layout"]["2"] = l["layer_layout"]["2"].get<double>() - 40.0; },
            [](nlohmann::json& l) { l["edge_layout"].erase(0); },
            [](nlohmann::json& l) { l["layer_layout"].erase("1"); },
        };
        for (size_t i = 0; i < damages.size(); ++i) {
            nlohmann::json j = whole;
            damages[i](j["layout"]);
            const GraphicalHypergraph read = GraphicalHypergraph::fromJSON(j);
            EXPECT_FALSE(read.getNodeLayout().empty()) << i;
            EXPECT_EQ(jsonOf(read)["layout"].dump(), whole["layout"].dump()) << i;
        }
    }

    // ── saveLayout / restoreLayout ────────────────────────────────────────────

    TEST(SavedLayout, PutsBackTheSameDrawingEvenInACopy) {
        GraphicalHypergraph g = laidOutChain();
        const auto saved = g.saveLayout();
        const std::string drawn = jsonOf(g)["layout"].dump();

        GraphicalHypergraph copy = g.clone();
        copy.computeLayout({}, SolveBudget::quick());
        ASSERT_TRUE(copy.restoreLayout(saved));
        EXPECT_EQ(jsonOf(copy)["layout"].dump(), drawn);
    }

    TEST(SavedLayout, IsRefusedByAnotherGraph) {
        GraphicalHypergraph g = laidOutChain();
        const auto saved = g.saveLayout();
        GraphicalHypergraph other = laidOutChain();
        other.createNode("extra", 0, 2, nullptr);
        other.computeLayout();
        const std::string before = jsonOf(other)["layout"].dump();
        EXPECT_FALSE(other.restoreLayout(saved));
        EXPECT_EQ(jsonOf(other)["layout"].dump(), before);
    }

} // namespace hypergraph_logic::edit_consistency_tests
