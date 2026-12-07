#pragma once

// ============================================================================
// BenchmarkInstances.h
//
// The benchmark loaders and the post-layout crossing counter of
// benchmarkAnalysis (fullPipelineResults.cpp, northDagsPipelineResults.cpp),
// gathered here so that other analyses can run on the same instances:
//
//   - parseBenchmarkCsv / buildFromCsvRecords   the CSV hypergraphs of
//                                               benchmarkAnalysis/benchmark
//   - parseGraphML / prepareInstance /
//     buildFromPrepared                         the North DAGs (GraphML), turned
//                                               into hypergraphs the same way
//   - findGraphFiles                            the GraphML files of a folder,
//                                               in natural order
//   - countLayoutCrossings                      crossings of a laid-out graph,
//                                               as those benchmarks count them
//
// The code is the same as in those two files (see there for its comments on
// how instances are built); the builders fill a graph the caller owns, so that
// it can be a subclass.
// ============================================================================

#include "GraphicalHypergraph.h"
#include "LayoutTypes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace benchmark_instances {

namespace fs = std::filesystem;
using namespace hypergraph_logic;

struct HyperedgeRecord {
    std::vector<std::string> sources;
    std::vector<std::string> targets;
};

inline std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

inline std::vector<std::string> splitSemi(const std::string& line) {
    std::vector<std::string> parts;
    std::istringstream ss(line);
    std::string tok;
    while (std::getline(ss, tok, ';'))
        parts.push_back(trim(tok));
    return parts;
}

inline std::vector<std::pair<int, HyperedgeRecord>>
parseBenchmarkCsv(const fs::path& path)
{
    std::ifstream f(path);
    if (!f) throw std::runtime_error("Cannot open: " + path.string());

    std::map<int, HyperedgeRecord> edges;
    std::string line;
    bool header = true;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (header) { header = false; continue; }

        auto cols = splitSemi(line);
        if (cols.size() < 3) continue;

        int  id = std::stoi(cols[0]);
        char type = cols[1].empty() ? '?' : cols[1][0];
        const std::string& node = cols[2];

        if (type == 's') edges[id].sources.push_back(node);
        else if (type == 't') edges[id].targets.push_back(node);
    }

    return { edges.begin(), edges.end() };
}

// ============================================================================
// Hypergraph builder
//
// Only the following three calls are used:
//   createNode(label, 0, pos, nullptr)
//   addConnection(source, target)
//   addSourceToEdge(edge, source)
//   addTargetToEdge(edge, target)
//
// WHY we do NOT use addSourceToEdge / addTargetToEdge for multi-endpoint edges
// ---------------------------------------------------------------------------
// addSourceToEdge and addTargetToEdge call removeTransitiveConnections
// internally. If the new source (or target) being added is an ancestor of an
// existing source (or all sources are ancestors of the new target), that call
// strips existing sources/targets off the edge to avoid redundancy. The edge
// then enters splitLongEdge with an empty sources_by_layer map, which tries
// to dereference begin() on an empty std::map → assertion crash.
//
// The safe construction is: for each (source, target) pair inside a logical
// hyperedge, issue one addConnection call. The Hypergraph groups edges that
// share endpoints naturally via its Hasse invariant, so the resulting graph
// correctly represents the benchmark structure without violating any internal
// invariants.
// ============================================================================

inline void buildFromCsvRecords(GraphicalHypergraph& g,
    const std::vector<std::pair<int, HyperedgeRecord>>& records)
{
    std::unordered_map<std::string, NodePtr> node_map;

    // Ensure a node exists, creating it on first encounter (all at layer 0).
    auto ensure_node = [&](const std::string& id) -> const NodePtr& {
        auto [it, inserted] = node_map.emplace(id, NodePtr{});
        if (inserted)
            it->second = g.createNode(id, 0, static_cast<int>(node_map.size() - 1), nullptr);
        return it->second;
        };

    // Pre-create all nodes: sources first, then any target-only nodes.
    for (const auto& [id, rec] : records)
        for (const auto& s : rec.sources) ensure_node(s);
    for (const auto& [id, rec] : records)
        for (const auto& t : rec.targets) ensure_node(t);


    for (const auto& [he_id, rec] : records) {
        if (rec.sources.empty() || rec.targets.empty()) continue;

        HyperedgePtr edge = nullptr;
        size_t anchor_i = 0, anchor_j = 0;

        for (size_t i = 0; i < rec.sources.size() && edge == nullptr; ++i) {
            for (size_t j = 0; j < rec.targets.size() && edge == nullptr; ++j) {
                try {
                    edge = g.addConnection(
                        node_map.at(rec.sources[i]),
                        node_map.at(rec.targets[j]));
                    anchor_i = i;
                    anchor_j = j;
                }
                catch (const std::exception& ex) {
                    std::cout << "    [edge " << he_id << " skip "
                        << rec.sources[i] << "->" << rec.targets[j]
                        << "]: " << ex.what() << "\n";
                }
            }
        }

        if (edge != nullptr) {
            for (size_t i = anchor_i + 1; i < rec.sources.size(); ++i) {
                try {
                    g.addSourceToEdge(edge, node_map.at(rec.sources[i]));
                }
                catch (const std::exception& ex) {
                    std::cout << "    [edge " << he_id << " skip src "
                        << rec.sources[i] << "]: " << ex.what() << "\n";
                }
            }

            for (size_t j = 0; j < rec.targets.size(); ++j) {
                if (j == anchor_j) continue;
                try {
                    g.addTargetToEdge(edge, node_map.at(rec.targets[j]));
                }
                catch (const std::exception& ex) {
                    std::cout << "    [edge " << he_id << " skip tgt "
                        << rec.targets[j] << "]: " << ex.what() << "\n";
                }
            }
        }
        else {
            std::cout << "    [edge " << he_id << ": Skipped ]" << "\n";
        }
    }
}

inline double findPortX(const std::vector<Port>& ports, const Hyperedge* edge_ptr)
{
    for (const auto& p : ports)
        if (p.edge == edge_ptr) return p.x;
    return std::numeric_limits<double>::quiet_NaN();
}

struct VerticalOccupancy {
    double y_lo = 0.0;  // more-negative (bottom) end
    double y_hi = 0.0;  // less-negative (top) end
};

inline int countLayoutCrossings(const GraphicalHypergraph& g)
{
    if (g.getLayers().empty()) return 0;

    const auto& node_layout = g.getNodeLayout();
    const auto& edge_layout = g.getEdgeLayout();
    const auto& layer_layout = g.getLayerLayout();

    int total = 0;

    std::vector<HyperedgePtr> incoming_edges;
    std::vector<NodePtr>      nodes_in_prev_layer;

    for (const auto& [layer_idx, layer_data] : g.getLayers()) {

        // No gap above the first layer.
        if (incoming_edges.empty() || nodes_in_prev_layer.empty()) {
            incoming_edges = layer_data.outgoing_edges;
            nodes_in_prev_layer = layer_data.nodes;
            continue;
        }

        double layer_y = layer_layout.at(layer_idx);
        double layer_y_prev = layer_layout.at(layer_idx - 1);

        // ── Step 1: book vertical occupancy ─────────────────────────────────
        std::map<double, std::vector<VerticalOccupancy>> vertical_occupancy;

        // Always construct a VerticalOccupancy from raw endpoints with this
        // helper instead of aggregate-initialising {a, b} directly — which
        // endpoint is numerically smaller depends on the layout's y-axis
        // convention and on which of (bar_y, node boundary) happens to be
        // "the bottom" for a given wire, and getting that backwards produces
        // an inverted interval that the y_lo < bar_y < y_hi straddle test
        // can never satisfy, silently dropping every crossing through it.
        auto makeRange = [](double a, double b) -> VerticalOccupancy {
            return { std::min(a, b), std::max(a, b) };
            };

        struct PortXY { double x; bool is_dummy; };

        // Per-segment data, computed once and reused in Step 2 below.
        // is_trivial means what it draws as: exactly one source, one
        // target, and they sit at the same x — i.e. the wire really is a
        // single straight vertical line with no horizontal offset to bridge.
        struct SegmentInfo {
            std::vector<PortXY> src_ports, tgt_ports;
            bool   is_trivial = false;
            double bar_y = 0.0;
        };
        std::vector<SegmentInfo> segments;
        segments.reserve(incoming_edges.size());

        for (const auto& edge : incoming_edges) {
            SegmentInfo info;

            for (const auto& src_node : edge->getSources()) {
                auto nl_it = node_layout.find(src_node.get());
                if (nl_it == node_layout.end()) continue;
                double px = findPortX(nl_it->second.source_ports, edge.get());
                if (!std::isnan(px)) info.src_ports.push_back({ px, src_node->isDummy() });
            }
            for (const auto& tgt_node : edge->getTargets()) {
                auto nl_it = node_layout.find(tgt_node.get());
                if (nl_it == node_layout.end()) continue;
                double px = findPortX(nl_it->second.target_ports, edge.get());
                if (!std::isnan(px)) info.tgt_ports.push_back({ px, tgt_node->isDummy() });
            }

            info.is_trivial = (info.src_ports.size() == 1 && info.tgt_ports.size() == 1 &&
                std::abs(info.src_ports.front().x - info.tgt_ports.front().x) < 1e-9);

            auto it_bar = edge_layout.find(edge.get());
            info.bar_y = (it_bar != edge_layout.end())
                ? it_bar->second
                : (layer_y_prev - NODE_HEIGHT / 2.0);

            if (info.is_trivial) {
                // Single straight wire occupying the whole gap at one x.
                double x = info.src_ports.front().x;
                double y_top = info.src_ports.front().is_dummy
                    ? layer_y_prev
                    : layer_y_prev - NODE_HEIGHT / 2.0;
                double y_bot = info.tgt_ports.front().is_dummy
                    ? layer_y
                    : layer_y + NODE_HEIGHT / 2.0;
                vertical_occupancy[x].push_back(makeRange(y_bot, y_top));
            }
            else {
                // Source wires: upper-node-bottom ↔ bar_y.
                for (const auto& pi : info.src_ports) {
                    double y_top = pi.is_dummy ? layer_y_prev
                        : layer_y_prev - NODE_HEIGHT / 2.0;
                    vertical_occupancy[pi.x].push_back(makeRange(info.bar_y, y_top));
                }
                // Target wires: bar_y ↔ lower-node-top.
                for (const auto& pi : info.tgt_ports) {
                    double y_bot = pi.is_dummy ? layer_y
                        : layer_y + NODE_HEIGHT / 2.0;
                    vertical_occupancy[pi.x].push_back(makeRange(info.bar_y, y_bot));
                }
            }

            segments.push_back(std::move(info));
        }

        // ── Step 2: count hops on non-trivial horizontal bars ─────────────────
        for (const auto& seg : segments) {
            if (seg.is_trivial) continue;

            double x_min = std::numeric_limits<double>::max();
            double x_max = -std::numeric_limits<double>::max();
            for (const auto& pi : seg.src_ports) { x_min = std::min(x_min, pi.x); x_max = std::max(x_max, pi.x); }
            for (const auto& pi : seg.tgt_ports) { x_min = std::min(x_min, pi.x); x_max = std::max(x_max, pi.x); }
            if (x_min >= x_max) continue;

            // Each booked vertical at x ∈ (x_min, x_max) whose y-interval
            // straddles bar_y is a hop (= a crossing).
            for (const auto& [x, ranges] : vertical_occupancy) {
                if (x <= x_min || x >= x_max) continue;
                for (const auto& r : ranges) {
                    if (seg.bar_y > r.y_lo && seg.bar_y < r.y_hi) {
                        ++total;
                        break;
                    }
                }
            }
        }

        incoming_edges = layer_data.outgoing_edges;
        nodes_in_prev_layer = layer_data.nodes;
    }

    return total;
}

struct DirectedGraph {
    std::vector<std::string>                         node_ids;  // file order
    std::vector<std::pair<std::string, std::string>> edges;     // file order
};

inline std::string decodeEntities(const std::string& s)
{
    if (s.find('&') == std::string::npos) return s;
    static const std::pair<const char*, char> table[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''} };
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        bool replaced = false;
        if (s[i] == '&') {
            for (const auto& [ent, ch] : table) {
                size_t len = std::char_traits<char>::length(ent);
                if (s.compare(i, len, ent) == 0) { out += ch; i += len; replaced = true; break; }
            }
        }
        if (!replaced) out += s[i++];
    }
    return out;
}

// Parses key="value" / key='value' pairs from the inside of a tag
// (everything between '<' and '>', tag name included).
inline std::unordered_map<std::string, std::string> parseAttributes(const std::string& tag)
{
    std::unordered_map<std::string, std::string> attrs;
    const size_t n = tag.size();
    size_t i = 0;
    auto isSpace = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };

    while (i < n && !isSpace(tag[i])) ++i;              // skip the tag name
    while (i < n) {
        while (i < n && isSpace(tag[i])) ++i;
        size_t key_start = i;
        while (i < n && tag[i] != '=' && tag[i] != '/' && !isSpace(tag[i])) ++i;
        std::string key = tag.substr(key_start, i - key_start);
        while (i < n && isSpace(tag[i])) ++i;
        if (i >= n || tag[i] != '=') { if (key.empty()) ++i; continue; }
        ++i;                                            // skip '='
        while (i < n && isSpace(tag[i])) ++i;
        if (i >= n) break;
        char quote = tag[i];
        if (quote != '"' && quote != '\'') { ++i; continue; }
        size_t value_start = ++i;
        size_t value_end = tag.find(quote, value_start);
        if (value_end == std::string::npos) break;
        attrs[key] = decodeEntities(tag.substr(value_start, value_end - value_start));
        i = value_end + 1;
    }
    return attrs;
}

// "y:ShapeNode" -> "ShapeNode", "node/" -> "node"
inline std::string localTagName(const std::string& tag, bool closing)
{
    size_t start = closing ? 1 : 0;
    size_t end = start;
    while (end < tag.size() && tag[end] != '/' &&
        !std::isspace(static_cast<unsigned char>(tag[end]))) ++end;
    std::string name = tag.substr(start, end - start);
    size_t colon = name.find(':');
    return colon == std::string::npos ? name : name.substr(colon + 1);
}

inline DirectedGraph parseGraphML(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot open: " + path.string());
    const std::string xml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    DirectedGraph g;
    std::unordered_set<std::string> known_nodes;
    auto addNode = [&](const std::string& id) {
        if (known_nodes.insert(id).second) g.node_ids.push_back(id);
        };

    int  graph_depth = 0;
    bool first_graph_done = false;
    size_t pos = 0;

    while ((pos = xml.find('<', pos)) != std::string::npos) {
        if (xml.compare(pos, 4, "<!--") == 0) {
            size_t e = xml.find("-->", pos + 4);
            if (e == std::string::npos) break;
            pos = e + 3;
            continue;
        }
        if (xml.compare(pos, 9, "<![CDATA[") == 0) {
            size_t e = xml.find("]]>", pos + 9);
            if (e == std::string::npos) break;
            pos = e + 3;
            continue;
        }
        size_t end = xml.find('>', pos);
        if (end == std::string::npos) break;
        std::string tag = xml.substr(pos + 1, end - pos - 1);
        pos = end + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;

        const bool closing = tag[0] == '/';
        const bool self_closing = !closing && tag.back() == '/';
        const std::string name = localTagName(tag, closing);

        if (name == "graph") {
            if (closing) {
                if (--graph_depth == 0) first_graph_done = true;
            }
            else if (!self_closing) {
                ++graph_depth;
            }
            continue;
        }
        if (first_graph_done) break;                 // only the first top-level graph
        if (closing || graph_depth != 1) continue;   // skip nested graphs

        if (name == "node") {
            auto attrs = parseAttributes(tag);
            auto it = attrs.find("id");
            if (it == attrs.end())
                throw std::runtime_error("<node> without id in " + path.string());
            addNode(it->second);
        }
        else if (name == "edge") {
            auto attrs = parseAttributes(tag);
            auto s = attrs.find("source");
            auto t = attrs.find("target");
            if (s == attrs.end() || t == attrs.end())
                throw std::runtime_error("<edge> without source/target in " + path.string());
            addNode(s->second);   // lenient: tolerate undeclared endpoints
            addNode(t->second);
            g.edges.emplace_back(s->second, t->second);
        }
    }

    if (g.node_ids.empty())
        throw std::runtime_error("No nodes found in " + path.string());
    return g;
}

// ============================================================================
// DAG -> hyperedge records
// ============================================================================

struct PreparedInstance {
    std::string                                  name;
    std::vector<std::string>                     nodes_topo;   // labels in topological order
    std::vector<std::pair<int, HyperedgeRecord>> records;

    int nodes = 0;
    int input_edges = 0;   // distinct, non-loop edges in the file
    int dropped_duplicates = 0;
    int dropped_self_loops = 0;
    int reduced_edges = 0;   // edges left after transitive reduction
    int hyperedges = 0;
    int multi_source = 0;   // hyperedges with more than one source
};

inline PreparedInstance prepareInstance(const std::string& name, const DirectedGraph& dg)
{
    PreparedInstance inst;
    inst.name = name;

    const int n = static_cast<int>(dg.node_ids.size());
    inst.nodes = n;

    std::unordered_map<std::string, int> index;
    for (int i = 0; i < n; ++i) index.emplace(dg.node_ids[i], i);

    // ── adjacency without duplicates / self-loops ────────────────────────────
    std::vector<std::vector<int>> children(n);
    std::vector<int> indegree(n, 0);
    {
        std::vector<std::unordered_set<int>> seen(n);
        for (const auto& [s, t] : dg.edges) {
            int u = index.at(s), v = index.at(t);
            if (u == v) { ++inst.dropped_self_loops; continue; }
            if (!seen[u].insert(v).second) { ++inst.dropped_duplicates; continue; }
            children[u].push_back(v);
            ++indegree[v];
            ++inst.input_edges;
        }
    }

    // ── topological order (Kahn, ties broken by file order) ─────────────────
    std::vector<int> topo;
    topo.reserve(n);
    {
        std::priority_queue<int, std::vector<int>, std::greater<int>> ready;
        std::vector<int> deg = indegree;
        for (int i = 0; i < n; ++i) if (deg[i] == 0) ready.push(i);
        while (!ready.empty()) {
            int u = ready.top(); ready.pop();
            topo.push_back(u);
            for (int v : children[u]) if (--deg[v] == 0) ready.push(v);
        }
        if (static_cast<int>(topo.size()) != n)
            throw std::runtime_error("graph contains a cycle");
    }
    std::vector<int> topo_pos(n);
    for (int i = 0; i < n; ++i) topo_pos[topo[i]] = i;

    for (int u : topo) inst.nodes_topo.push_back(dg.node_ids[u]);

    // ── descendant sets, computed in reverse topological order ──────────────
    std::vector<std::vector<char>> desc(n, std::vector<char>(n, 0));
    for (auto it = topo.rbegin(); it != topo.rend(); ++it) {
        int u = *it;
        for (int c : children[u]) {
            desc[u][c] = 1;
            for (int k = 0; k < n; ++k) if (desc[c][k]) desc[u][k] = 1;
        }
    }

    // ── transitive reduction: u->v is redundant if another child reaches v ──
    std::vector<std::vector<int>> reduced(n);
    for (int u = 0; u < n; ++u) {
        for (int v : children[u]) {
            bool redundant = false;
            for (int w : children[u])
                if (w != v && desc[w][v]) { redundant = true; break; }
            if (!redundant) reduced[u].push_back(v);
        }
        std::sort(reduced[u].begin(), reduced[u].end(),
            [&](int a, int b) { return topo_pos[a] < topo_pos[b]; });
        inst.reduced_edges += static_cast<int>(reduced[u].size());
    }

    // ── group sources by identical child set ─────────────────────────────────
    std::map<std::vector<int>, size_t> group_of;   // child set -> group index
    std::vector<std::pair<std::vector<int>, std::vector<int>>> groups;  // (sources, targets)
    for (int u : topo) {
        if (reduced[u].empty()) continue;
        auto [it, inserted] = group_of.emplace(reduced[u], groups.size());
        if (inserted) groups.push_back({ {u}, reduced[u] });
        else          groups[it->second].first.push_back(u);
    }

    int id = 0;
    for (const auto& [srcs, tgts] : groups) {
        HyperedgeRecord rec;
        for (int s : srcs) rec.sources.push_back(dg.node_ids[s]);
        for (int t : tgts) rec.targets.push_back(dg.node_ids[t]);
        if (rec.sources.size() > 1) ++inst.multi_source;
        inst.records.emplace_back(id++, std::move(rec));
    }
    inst.hyperedges = static_cast<int>(inst.records.size());
    return inst;
}

// ============================================================================
// Hypergraph builder
//
// Same construction strategy as fullPipelineResults.cpp:
//   createNode(label, 0, pos, nullptr)   — every node, at layer 0
//   addConnection(source, target)     — anchors each hyperedge
//   addSourceToEdge / addTargetToEdge — remaining endpoints
// Nodes are created in topological order and hyperedges are added in the
// topological order of their first source. Rejected calls are counted rather
// than printed (1277 instances would flood the console); --verbose prints them.
// ============================================================================

struct BuildStats {
    int failed_connections = 0;   // addConnection attempts that threw
    int failed_sources = 0;
    int failed_targets = 0;
    int dropped_hyperedges = 0;   // no anchor connection could be created

    int total() const { return failed_sources + failed_targets + dropped_hyperedges; }
};

inline void buildFromPrepared(GraphicalHypergraph& g, const PreparedInstance& inst,
    BuildStats& stats, bool verbose)
{
    std::unordered_map<std::string, NodePtr> node_map;

    int position = 0;
    for (const auto& label : inst.nodes_topo)
        node_map.emplace(label, g.createNode(label, 0, position++, nullptr));

    auto report = [&](int he_id, const std::string& what, const std::exception& ex) {
        if (verbose)
            std::cout << "    [" << inst.name << " edge " << he_id << " " << what
            << "]: " << ex.what() << "\n";
        };

    for (const auto& [he_id, rec] : inst.records) {
        HyperedgePtr edge = nullptr;
        size_t anchor_i = 0, anchor_j = 0;

        for (size_t i = 0; i < rec.sources.size() && edge == nullptr; ++i) {
            for (size_t j = 0; j < rec.targets.size() && edge == nullptr; ++j) {
                try {
                    edge = g.addConnection(node_map.at(rec.sources[i]),
                        node_map.at(rec.targets[j]));
                    anchor_i = i;
                    anchor_j = j;
                }
                catch (const std::exception& ex) {
                    ++stats.failed_connections;
                    report(he_id, "skip " + rec.sources[i] + "->" + rec.targets[j], ex);
                }
            }
        }

        if (edge == nullptr) {
            ++stats.dropped_hyperedges;
            if (verbose) std::cout << "    [" << inst.name << " edge " << he_id << ": skipped]\n";
            continue;
        }

        for (size_t i = anchor_i + 1; i < rec.sources.size(); ++i) {
            try { g.addSourceToEdge(edge, node_map.at(rec.sources[i])); }
            catch (const std::exception& ex) {
                ++stats.failed_sources;
                report(he_id, "skip src " + rec.sources[i], ex);
            }
        }
        for (size_t j = 0; j < rec.targets.size(); ++j) {
            if (j == anchor_j) continue;
            try { g.addTargetToEdge(edge, node_map.at(rec.targets[j])); }
            catch (const std::exception& ex) {
                ++stats.failed_targets;
                report(he_id, "skip tgt " + rec.targets[j], ex);
            }
        }
    }
}

// ============================================================================
// Instance discovery
// ============================================================================

// Natural ordering so that g.10.2 < g.10.10 < g.100.0 (North DAG file names
// encode vertex count and index).
inline bool naturalLess(const std::string& a, const std::string& b)
{
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) &&
            std::isdigit(static_cast<unsigned char>(b[j]))) {
            size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::isdigit(static_cast<unsigned char>(a[i2]))) ++i2;
            while (j2 < b.size() && std::isdigit(static_cast<unsigned char>(b[j2]))) ++j2;
            unsigned long long x = std::stoull(a.substr(i, i2 - i));
            unsigned long long y = std::stoull(b.substr(j, j2 - j));
            if (x != y) return x < y;
            i = i2; j = j2;
        }
        else {
            if (a[i] != b[j]) return a[i] < b[j];
            ++i; ++j;
        }
    }
    return a.size() - i < b.size() - j;
}

inline std::vector<fs::path> findGraphFiles(const fs::path& dir)
{
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".graphml" || ext == ".xml") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
        return naturalLess(a.filename().string(), b.filename().string());
        });
    return files;
}

} // namespace benchmark_instances
