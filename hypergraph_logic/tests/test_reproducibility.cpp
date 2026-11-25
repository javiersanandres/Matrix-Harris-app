#include "GraphicalHypergraph.h"
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

// ============================================================================
// The same edits give the same drawing. Nothing before the MIPs may depend on
// where the nodes and hyperedges happen to live in memory: whatever the graph
// walks in "no particular order" it walks in creation order (see
// Node::creationOrder). Two graphs built side by side from the same matrix
// live at different addresses, so they must agree edit after edit (layer
// orders, from global sifting) and on Brandes-Köpf's x coordinates.
//
// The matrices are the ones that did not agree before (and a few others).
// ============================================================================

namespace hypergraph_logic {
    namespace reproducibility_tests {

        class TestGraph : public GraphicalHypergraph {
        public:
            using GraphicalHypergraph::GraphicalHypergraph;
            void layOutX() { assignXCoordinates(); }
            const std::unordered_map<Node*, NodeLayout>& layout() const { return node_layout_; }
        };

        // he_id;type;v_id rows: one hyperedge per id, its sources (s) and targets (t).
        struct Record { std::vector<std::string> sources, targets; };
        static std::vector<Record> readMatrix(const std::filesystem::path& path) {
            std::ifstream in(path);
            std::map<int, Record> by_id;
            std::string line;
            std::getline(in, line); // header
            while (std::getline(in, line)) {
                std::stringstream ss(line);
                std::string id, type, node;
                if (!std::getline(ss, id, ';') || !std::getline(ss, type, ';') || !std::getline(ss, node, ';')) continue;
                while (!node.empty() && (node.back() == '\r' || node.back() == ' ')) node.pop_back();
                Record& r = by_id[std::stoi(id)];
                (type == "s" ? r.sources : r.targets).push_back(node);
            }
            std::vector<Record> records;
            for (auto& [id, r] : by_id) records.push_back(std::move(r));
            return records;
        }

        // A name for a node that does not depend on its address: a box's own; a
        // dummy's real ends above and below, and its layer.
        static std::string ends(Node* n, bool up) {
            std::vector<std::string> names;
            std::vector<Node*> frontier{ n };
            while (!frontier.empty()) {
                std::vector<Node*> next;
                for (Node* m : frontier)
                    for (const auto& o : up ? m->getParents() : m->getChildren()) {
                        if (o->isDummy()) next.push_back(o.get());
                        else names.push_back(o->getName());
                    }
                frontier = std::move(next);
            }
            std::sort(names.begin(), names.end());
            names.erase(std::unique(names.begin(), names.end()), names.end());
            std::string s;
            for (const auto& x : names) s += x + ",";
            return s;
        }
        static std::string id(Node* n) {
            return n->isDummy() ? "~[" + ends(n, true) + "|" + ends(n, false) + "]@" + std::to_string(n->getLayer()) : n->getName();
        }
        static std::string orders(const Hypergraph& g) {
            std::ostringstream os;
            for (const auto& [layer, data] : g.getLayers()) {
                os << layer << ":";
                for (const auto& n : data.nodes) os << " " << id(n.get());
                os << "\n";
            }
            return os.str();
        }
        static std::string xs(const TestGraph& g) {
            std::ostringstream os;
            for (const auto& [layer, data] : g.getLayers())
                for (const auto& n : data.nodes) os << id(n.get()) << "=" << std::llround(g.layout().at(n.get()).x * 1000) << "\n";
            return os.str();
        }

        // Builds the matrix in g1 and g2 at once, as the benchmark loaders do (one
        // connection per pair, then the other ends of each hyperedge), and reports
        // the first edit after which their layer orders differ.
        static void expectSameBuilds(const std::string& file) {
            SCOPED_TRACE(file);
            const auto records = readMatrix(std::filesystem::path(TEST_DATA_DIR) / "reproducibility" / file);
            ASSERT_FALSE(records.empty());
            TestGraph g1(file), g2(file);
            std::unordered_map<std::string, NodePtr> n1, n2;
            auto ensure = [&](const std::string& name) {
                if (n1.count(name)) return;
                n1[name] = g1.createNode(name, 0, static_cast<int>(n1.size()), nullptr);
                n2[name] = g2.createNode(name, 0, static_cast<int>(n2.size()), nullptr);
            };
            for (const auto& r : records) for (const auto& s : r.sources) ensure(s);
            for (const auto& r : records) for (const auto& t : r.targets) ensure(t);

            int edit = 0;
            auto same = [&](const std::string& what) {
                ++edit;
                const std::string a = orders(g1), b = orders(g2);
                EXPECT_EQ(a, b) << "layer orders differ after edit " << edit << " (" << what << ")";
                return a == b;
            };
            for (const auto& r : records) {
                if (r.sources.empty() || r.targets.empty()) continue;
                HyperedgePtr e1, e2;
                size_t ai = 0, aj = 0;
                for (size_t i = 0; i < r.sources.size() && !e1; ++i)
                    for (size_t j = 0; j < r.targets.size() && !e1; ++j) {
                        try { e1 = g1.addConnection(n1.at(r.sources[i]), n1.at(r.targets[j])); ai = i; aj = j; } catch (const std::exception&) {}
                        try { e2 = g2.addConnection(n2.at(r.sources[i]), n2.at(r.targets[j])); } catch (const std::exception&) {}
                        if (!same("addConnection " + r.sources[i] + " -> " + r.targets[j])) return;
                    }
                ASSERT_EQ(e1 == nullptr, e2 == nullptr);
                if (!e1) continue;
                for (size_t i = ai + 1; i < r.sources.size(); ++i) {
                    try { g1.addSourceToEdge(e1, n1.at(r.sources[i])); } catch (const std::exception&) {}
                    try { g2.addSourceToEdge(e2, n2.at(r.sources[i])); } catch (const std::exception&) {}
                    if (!same("addSourceToEdge " + r.sources[i])) return;
                }
                for (size_t j = 0; j < r.targets.size(); ++j) {
                    if (j == aj) continue;
                    try { g1.addTargetToEdge(e1, n1.at(r.targets[j])); } catch (const std::exception&) {}
                    try { g2.addTargetToEdge(e2, n2.at(r.targets[j])); } catch (const std::exception&) {}
                    if (!same("addTargetToEdge " + r.targets[j])) return;
                }
            }
            g1.layOutX();
            g2.layOutX();
            EXPECT_EQ(xs(g1), xs(g2)) << "Brandes-Köpf's x coordinates differ";
        }

        TEST(Reproducibility, SameEditsGiveTheSameOrdersAndCoordinates) {
            for (const char* file : { "harris_fig12_forks.csv", "harris_fig12_pairs.csv", "arkmatrix_bonn_pairs.csv",
                                      "herzog_hs95a_pairs.csv", "roskams_jumps_pairs.csv", "ms_n18_he10.csv",
                                      "ms_n20_he11.csv", "ms_n22_he14.csv", "ss_n40_he26.csv" })
                expectSameBuilds(file);
        }

        // Creation order: copies keep it, and merging renumbers the incoming objects
        // after this graph's own, keeping their order.
        TEST(Reproducibility, CreationOrderFollowsCreation) {
            GraphicalHypergraph g("order");
            auto a = g.createNode("a", 0, 0, nullptr);
            auto b = g.createNode("b", 0, 1, nullptr);
            auto c = g.createNode("c", 1, 0, a); // a -> c: a hyperedge made after c
            EXPECT_LT(a->creationOrder(), b->creationOrder());
            EXPECT_LT(b->creationOrder(), c->creationOrder());
            const auto edges = g.getAllHyperedges();
            ASSERT_EQ(edges.size(), 1u);
            EXPECT_GT(edges.front()->creationOrder(), b->creationOrder());

            GraphicalHypergraph copy = g.clone();
            std::vector<std::uint64_t> original, copied;
            for (const auto& n : g.getAllNodes()) original.push_back(n->creationOrder());
            for (const auto& n : copy.getAllNodes()) copied.push_back(n->creationOrder());
            EXPECT_EQ(original, copied);
        }

    } // namespace reproducibility_tests
} // namespace hypergraph_logic
