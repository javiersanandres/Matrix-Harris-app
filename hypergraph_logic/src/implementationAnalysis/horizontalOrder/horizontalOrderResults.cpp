// ============================================================================
// horizontalOrderResults.cpp
//
// Efficiency measurements for the horizontal-order MIP (equations 26-30,
// Fridman et al. 2021), run alone (HorizontalOrderPipeline::kMipOnly).
//
// Two-layer random hypergraphs are generated inline. All tests are performed
// on the single layer boundary of a two-layer graph, since the MIP is solved
// independently per layer pair.
//
// Both solver backends are measured side by side wherever the MIP runs, via
// HorizontalOrderBackendTestHook.h forcing orderHyperedges()
// onto one backend at a time (HiGHS is always available; Gurobi only if this
// build has it AND a valid license is usable on this machine right now --
// checked once up front, and the Gurobi columns are reported as N/A if not).
//
// ── Part 1: Stress test (MIP only) ──────────────────────────────────────────
//
//   For each configuration (n, e) where n = upper_nodes = lower_nodes and e
//   grows linearly:
//     • Generate one random two-layer hypergraph with RNG_SEED.
//     • Run assignXCoordinates() + orderHyperedges(0), once per backend (on
//       a fresh copy of the same seeded graph each time, so both backends
//       see an identical instance).
//     • Record: crossings after MIP, elapsed time -- per backend.
//   Results → results_stress.csv
//
// ── Part 2: MIP vs brute-force comparison ───────────────────────────────────
//
//   For a smaller range of (n, e) where brute-force over all n! orderings is
//   still tractable:
//     • Run brute-force once (it doesn't depend on which MIP backend is
//       later compared against it).
//     • Run MIP with each backend on a fresh copy of the same hypergraph.
//     • Record: per-backend MIP crossings, MIP time, optimal flag; BF
//       crossings, BF time.
//   Results → results_comparison.csv
//
// ── Part 3: one model per layer vs a single model ──────────────────────────
//
//   On the benchmarks' multi-layer instances (the CSV hypergraphs and the
//   North DAGs of benchmarkAnalysis, see BenchmarkInstances.h):
//     • Run assignXCoordinates(), then order the bars of every layer, once
//       with one model per layer and once with a single model for all of
//       them (HorizontalOrderScope), per backend, on fresh copies.
//     • Record: time of the ordering (best of SCOPE_REPEATS runs) and total
//       crossings left, per scope and backend.
//   Results → results_scope.csv
//
// Command line: horizontalOrderResults [--scope-only]   (Part 3 alone)
// ============================================================================

#include "HorizontalOrder.h"
#include "GraphicalHypergraph.h"
#include "HorizontalOrderBackendTestHook.h"
#include "GurobiRuntime.h"
#include "BenchmarkInstances.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace hypergraph_logic;
using namespace horizontal_overlapping_internal;

static constexpr unsigned int RNG_SEED = 42;
static const fs::path SOURCE_DIR = fs::path(__FILE__).parent_path();

// ============================================================================
// Thin subclass — exposes node_layout_ for crossing helpers
// ============================================================================

class ResultsGraph : public GraphicalHypergraph {
public:
    explicit ResultsGraph(const std::string& name) : GraphicalHypergraph(name) {}
    const std::unordered_map<Node*, NodeLayout>& nodeLayout() const {
        return node_layout_;
    }
    void assignXCoordinates() { GraphicalHypergraph::assignXCoordinates(); }
    void orderHyperedges(int layer) { GraphicalHypergraph::orderHyperedges(layer); }
    void orderAllLayers() {
        std::set<int> all;
        for (const auto& [layer, _] : getLayers()) all.insert(layer);
        GraphicalHypergraph::orderHyperedges(all);
    }
};

// ============================================================================
// Random two-layer hypergraph generator
//
// upper_nodes nodes at positions 0..upper_nodes-1 in layer 0.
// lower_nodes nodes at positions 0..lower_nodes-1 in layer 1.
// num_edges   hyperedges, each with 1..max_src sources and 1..max_tgt targets,
//             sampled without replacement from the respective layers.
// ============================================================================
static ResultsGraph generateTwoLayer(
    int upper_nodes, int lower_nodes, int num_edges,
    int min_src, int max_src, int min_tgt, int max_tgt,
    unsigned int seed)
{
    ResultsGraph g("random");
    std::mt19937 rng(seed);

    std::vector<NodePtr> upper(upper_nodes), lower(lower_nodes);
    for (int i = 0; i < upper_nodes; ++i)
        upper[i] = g.createNode("U" + std::to_string(i), 0, i, nullptr);
    for (int j = 0; j < lower_nodes; ++j)
        lower[j] = g.createNode("L" + std::to_string(j), 0, j, nullptr);

    // For each upper node, track which lower indices are already connected to it
    // across all existing hyperedges.
    // connected[u] = set of lower indices reachable from upper node u.
    std::vector<std::set<int>> connected(upper_nodes);

    using IndexVec = std::vector<int>;
    using EdgeKey = std::pair<IndexVec, IndexVec>;
    std::set<EdgeKey> used;

    std::uniform_int_distribution<int> sdist(min_src, max_src);
    std::uniform_int_distribution<int> tdist(min_tgt, max_tgt);

    std::vector<int> up_pool(upper_nodes), lo_pool(lower_nodes);
    std::iota(up_pool.begin(), up_pool.end(), 0);
    std::iota(lo_pool.begin(), lo_pool.end(), 0);

    int created = 0, attempts = 0;
    const int MAX_ATTEMPTS = num_edges * 500;

    while (created < num_edges && attempts < MAX_ATTEMPTS) {
        ++attempts;

        // Sample source indices.
        int ns = sdist(rng);
        std::shuffle(up_pool.begin(), up_pool.end(), rng);
        IndexVec si(up_pool.begin(), up_pool.begin() + ns);
        std::sort(si.begin(), si.end());

        // Compute the union of all lower indices already connected to any
        // of the sampled sources — these are forbidden for this edge.
        std::set<int> forbidden;
        for (int u : si)
            forbidden.insert(connected[u].begin(), connected[u].end());

        // Build the available target pool (lower indices not forbidden).
        std::vector<int> avail_lo;
        avail_lo.reserve(lower_nodes);
        for (int j = 0; j < lower_nodes; ++j)
            if (!forbidden.count(j)) avail_lo.push_back(j);

        // Need at least min_tgt targets available.
        if (static_cast<int>(avail_lo.size()) < min_tgt) continue;

        // Sample target indices from the available pool.
        int nt = std::uniform_int_distribution<int>(
            min_tgt, std::min(max_tgt, static_cast<int>(avail_lo.size())))(rng);
        std::shuffle(avail_lo.begin(), avail_lo.end(), rng);
        IndexVec ti(avail_lo.begin(), avail_lo.begin() + nt);
        std::sort(ti.begin(), ti.end());

        EdgeKey key{ si, ti };
        if (used.count(key)) continue;
        used.insert(key);

        // Register the new (source, target) connections.
        for (int u : si)
            for (int v : ti)
                connected[u].insert(v);

        HyperedgePtr edge = g.addConnection(upper[si[0]], lower[ti[0]]);
        for (int i = 1; i < ns; ++i) g.addSourceToEdge(edge, upper[si[i]]);
        for (int j = 1; j < nt; ++j) g.addTargetToEdge(edge, lower[ti[j]]);
        ++created;
    }

    if (created < num_edges)
        throw std::runtime_error(
            "generateTwoLayer: could only place " + std::to_string(created) +
            " / " + std::to_string(num_edges) + " unique edges after " +
            std::to_string(MAX_ATTEMPTS) + " attempts");

    return g;
}

// ============================================================================
// Formatting helper
// ============================================================================

static std::string fmtDouble(double v, int precision = 4) {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(precision) << v;
    std::string s = ss.str();
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

// ============================================================================
// Crossing helpers
// ============================================================================

static double spanLo(const std::unordered_map<Node*, NodeLayout>& nl,
    const HyperedgePtr& e)
{
    double lo = std::numeric_limits<double>::max();
    for (const auto& s : e->getSources()) lo = std::min(lo, nl.at(s.get()).x);
    for (const auto& t : e->getTargets()) lo = std::min(lo, nl.at(t.get()).x);
    return lo;
}

static double spanHi(const std::unordered_map<Node*, NodeLayout>& nl,
    const HyperedgePtr& e)
{
    double hi = -std::numeric_limits<double>::max();
    for (const auto& s : e->getSources()) hi = std::max(hi, nl.at(s.get()).x);
    for (const auto& t : e->getTargets()) hi = std::max(hi, nl.at(t.get()).x);
    return hi;
}

// Total crossings for a given edge ordering.
// For each pair (i above j): CT += acs(e_i,e_j) + act(e_j,e_i).
static int totalCrossings(const std::vector<HyperedgePtr>& edges,
    const std::unordered_map<Node*, NodeLayout>& nl)
{
    int n = static_cast<int>(edges.size());
    int ct = 0;
    for (int i = 0; i < n; ++i) {
        double lo_i = spanLo(nl, edges[i]);
        double hi_i = spanHi(nl, edges[i]);
        for (int j = i + 1; j < n; ++j) {
            // acs(e_i, e_j): sources of e_j strictly inside span(e_i)
            for (const auto& s : edges[j]->getSources()) {
                double x = nl.at(s.get()).x;
                if (x > lo_i && x < hi_i) ++ct;
            }
            // act(e_j, e_i): targets of e_i strictly inside span(e_j)
            double lo_j = spanLo(nl, edges[j]);
            double hi_j = spanHi(nl, edges[j]);
            for (const auto& t : edges[i]->getTargets()) {
                double x = nl.at(t.get()).x;
                if (x > lo_j && x < hi_j) ++ct;
            }
        }
    }
    return ct;
}

// ============================================================================
// Brute-force: minimum crossings over all n! orderings
// ============================================================================

static std::pair<int, double> bruteForce(
    std::vector<HyperedgePtr> edges,
    const std::unordered_map<Node*, NodeLayout>& nl)
{
    int n = static_cast<int>(edges.size());
    std::vector<int> perm(n);
    std::iota(perm.begin(), perm.end(), 0);
    int best = std::numeric_limits<int>::max();

    auto t0 = std::chrono::high_resolution_clock::now();
    do {
        std::vector<HyperedgePtr> ordered(n);
        for (int i = 0; i < n; ++i) ordered[i] = edges[perm[i]];
        best = std::min(best, totalCrossings(ordered, nl));
    } while (std::next_permutation(perm.begin(), perm.end()));
    auto t1 = std::chrono::high_resolution_clock::now();

    return { best, std::chrono::duration<double, std::milli>(t1 - t0).count() };
}

// ============================================================================
// Configuration tables
// ============================================================================

struct StressConfig { int n; int e; };
struct CompConfig { int n; int e; };

// Part 1: n from 3 to 25 (step 2).
// For each node count we test four edge densities: low, medium, high, and max.
// The maximum number of distinct edges given the uniqueness rule is bounded by
// upper_nodes * lower_nodes (each source-target pair can appear in at most one
// edge). We cap the high density at 80% of that to leave a comfortable margin
// for the generator, and we use max_src = max_tgt = min(4, n/2) to allow
// multi-source/target edges while keeping the pool large enough.
static std::vector<StressConfig> buildStressConfigs() {
    std::vector<StressConfig> cfgs;
    for (int n = 3; n <= 25; n += 2) {
        int theoretical_max = n * n; // loose upper bound
        int low = std::max(2, n / 3);
        int mid = std::max(4, n);
        int high = std::max(8, n * 2);
        int stress = std::max(10, static_cast<int>(theoretical_max * 0.4));
        cfgs.push_back({ n, low });
        cfgs.push_back({ n, mid });
        cfgs.push_back({ n, high });
        cfgs.push_back({ n, stress });
    }
    return cfgs;
}

// Part 2: n from 3 to 10 (step 1), e from 2 to 7 (brute-force tractable).
static std::vector<CompConfig> buildCompConfigs() {
    std::vector<CompConfig> cfgs;
    for (int n = 3; n <= 10; ++n)
        for (int e = 2; e <= 9; ++e)
            cfgs.push_back({ n, e });
    return cfgs;
}

// ============================================================================
// Result structures
// ============================================================================

struct StressResult {
    std::string name;
    int         highs_crossings;
    double      highs_time_ms;
    bool        gurobi_available;
    int         gurobi_crossings; // meaningless if !gurobi_available
    double      gurobi_time_ms;   // meaningless if !gurobi_available
};

struct CompResult {
    std::string name;
    int         highs_crossings;
    double      highs_time_ms;
    bool        highs_optimal;
    bool        gurobi_available;
    int         gurobi_crossings; // meaningless if !gurobi_available
    double      gurobi_time_ms;   // meaningless if !gurobi_available
    bool        gurobi_optimal;   // meaningless if !gurobi_available
    int         bf_crossings;
    double      bf_time_ms;
};

// ============================================================================
// Run one stress measurement
// ============================================================================

static StressResult runStress(const StressConfig& cfg) {
    // Allow up to half the layer as sources/targets so multi-endpoint edges
    // are common and the generator can place many distinct edges.
    int max_src = std::max(1, std::min(cfg.n / 2, 4));
    std::string name = "hypergraph_(" + std::to_string(cfg.n) + "," + std::to_string(cfg.e) + ")";

    // HiGHS run: always performed.
    ResultsGraph g_highs = generateTwoLayer(
        cfg.n, cfg.n, cfg.e, 1, max_src, 1, max_src, RNG_SEED);
    g_highs.assignXCoordinates();
    setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride::kForceHighs);
    auto t0 = std::chrono::high_resolution_clock::now();
    g_highs.orderHyperedges(0);
    auto t1 = std::chrono::high_resolution_clock::now();

    StressResult r;
    r.name = name;
    r.highs_crossings = totalCrossings(g_highs.getLayers().at(0).outgoing_edges, g_highs.nodeLayout());
    r.highs_time_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // Gurobi run: only if actually usable here, on a fresh copy of the same
    // seeded graph (identical instance, since the seed is unchanged).
    if (isGurobiUsableForHorizontalOrderTesting()) {
        ResultsGraph g_gurobi = generateTwoLayer(
            cfg.n, cfg.n, cfg.e, 1, max_src, 1, max_src, RNG_SEED);
        g_gurobi.assignXCoordinates();
        setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride::kForceGurobi);
        auto t2 = std::chrono::high_resolution_clock::now();
        g_gurobi.orderHyperedges(0);
        auto t3 = std::chrono::high_resolution_clock::now();

        r.gurobi_available = true;
        r.gurobi_crossings = totalCrossings(g_gurobi.getLayers().at(0).outgoing_edges, g_gurobi.nodeLayout());
        r.gurobi_time_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
    }
    else {
        r.gurobi_available = false;
        r.gurobi_crossings = 0;
        r.gurobi_time_ms = 0.0;
    }

    return r;
}

// ============================================================================
// Run one comparison measurement
// ============================================================================

static CompResult runComparison(const CompConfig& cfg) {
    int max_src = std::max(1, std::min(cfg.n / 2, 4));
    std::string name = "hypergraph_(" + std::to_string(cfg.n) + "," + std::to_string(cfg.e) + ")";

    // Brute force: computed once from a fresh, un-reordered graph (its result
    // doesn't depend on which MIP backend it's later compared against, since
    // the seed makes every generated graph below identical in topology).
    ResultsGraph g_bf = generateTwoLayer(
        cfg.n, cfg.n, cfg.e, 1, max_src, 1, max_src, RNG_SEED);
    g_bf.assignXCoordinates();
    auto [bf_ct, bf_ms] = bruteForce(g_bf.getLayers().at(0).outgoing_edges, g_bf.nodeLayout());

    CompResult r;
    r.name = name;
    r.bf_crossings = bf_ct;
    r.bf_time_ms = bf_ms;

    // HiGHS run: always performed.
    ResultsGraph g_highs = generateTwoLayer(
        cfg.n, cfg.n, cfg.e, 1, max_src, 1, max_src, RNG_SEED);
    g_highs.assignXCoordinates();
    setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride::kForceHighs);
    auto t0 = std::chrono::high_resolution_clock::now();
    g_highs.orderHyperedges(0);
    auto t1 = std::chrono::high_resolution_clock::now();
    r.highs_time_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    r.highs_crossings = totalCrossings(g_highs.getLayers().at(0).outgoing_edges, g_highs.nodeLayout());
    r.highs_optimal = (r.highs_crossings == bf_ct);

    // Gurobi run: only if actually usable here.
    if (isGurobiUsableForHorizontalOrderTesting()) {
        ResultsGraph g_gurobi = generateTwoLayer(
            cfg.n, cfg.n, cfg.e, 1, max_src, 1, max_src, RNG_SEED);
        g_gurobi.assignXCoordinates();
        setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride::kForceGurobi);
        auto t2 = std::chrono::high_resolution_clock::now();
        g_gurobi.orderHyperedges(0);
        auto t3 = std::chrono::high_resolution_clock::now();
        r.gurobi_time_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
        r.gurobi_crossings = totalCrossings(g_gurobi.getLayers().at(0).outgoing_edges, g_gurobi.nodeLayout());
        r.gurobi_available = true;
        r.gurobi_optimal = (r.gurobi_crossings == bf_ct);
    }
    else {
        r.gurobi_available = false;
        r.gurobi_crossings = 0;
        r.gurobi_time_ms = 0.0;
        r.gurobi_optimal = false;
    }

    return r;
}

// ============================================================================
// CSV writers
// ============================================================================

static void writeStressCsv(const std::vector<StressResult>& results) {
    fs::path out = SOURCE_DIR / "results_stress.csv";
    std::ofstream f(out);
    f << "instance;highs_crossings;highs_time_ms;gurobi_crossings;gurobi_time_ms\n";
    for (const auto& r : results) {
        f << r.name << ";" << r.highs_crossings << ";" << fmtDouble(r.highs_time_ms) << ";";
        if (r.gurobi_available)
            f << r.gurobi_crossings << ";" << fmtDouble(r.gurobi_time_ms) << "\n";
        else
            f << "N/A;N/A\n";
    }
    std::cout << "Stress results      -> " << fs::absolute(out) << "\n";
}

static void writeComparisonCsv(const std::vector<CompResult>& results) {
    fs::path out = SOURCE_DIR / "results_comparison.csv";
    std::ofstream f(out);
    f << "instance;highs_crossings;highs_time_ms;highs_optimal;"
        "gurobi_crossings;gurobi_time_ms;gurobi_optimal;bf_crossings;bf_time_ms\n";
    for (const auto& r : results) {
        f << r.name << ";"
            << r.highs_crossings << ";" << fmtDouble(r.highs_time_ms) << ";"
            << (r.highs_optimal ? "yes" : "no") << ";";
        if (r.gurobi_available) {
            f << r.gurobi_crossings << ";" << fmtDouble(r.gurobi_time_ms) << ";"
                << (r.gurobi_optimal ? "yes" : "no") << ";";
        }
        else {
            f << "N/A;N/A;N/A;";
        }
        f << r.bf_crossings << ";" << fmtDouble(r.bf_time_ms) << "\n";
    }
    std::cout << "Comparison results  -> " << fs::absolute(out) << "\n";
}

// ============================================================================
// Summary printers
// ============================================================================

static void printStressSummary(const std::vector<StressResult>& results) {
    double highs_total_ms = 0, highs_max_ms = 0;
    int highs_max_ct = 0;
    double gurobi_total_ms = 0, gurobi_max_ms = 0;
    int gurobi_max_ct = 0;
    int gurobi_available_count = 0;

    for (const auto& r : results) {
        highs_total_ms += r.highs_time_ms;
        highs_max_ms = std::max(highs_max_ms, r.highs_time_ms);
        highs_max_ct = std::max(highs_max_ct, r.highs_crossings);
        if (r.gurobi_available) {
            ++gurobi_available_count;
            gurobi_total_ms += r.gurobi_time_ms;
            gurobi_max_ms = std::max(gurobi_max_ms, r.gurobi_time_ms);
            gurobi_max_ct = std::max(gurobi_max_ct, r.gurobi_crossings);
        }
    }

    std::cout << "\n" << std::string(52, '=') << "\n";
    std::cout << "STRESS SUMMARY\n" << std::string(52, '-') << "\n";
    std::cout << std::left << std::setw(30) << "Configurations run"
        << std::right << std::setw(10) << results.size() << "\n";
    std::cout << std::left << std::setw(30) << "[HiGHS] Total MIP time (ms)"
        << std::right << std::setw(10) << std::fixed << std::setprecision(2) << highs_total_ms << "\n";
    std::cout << std::left << std::setw(30) << "[HiGHS] Max crossings"
        << std::right << std::setw(10) << highs_max_ct << "\n";
    std::cout << std::left << std::setw(30) << "[HiGHS] Slowest instance (ms)"
        << std::right << std::setw(10) << std::fixed << std::setprecision(2) << highs_max_ms << "\n";
    std::cout << std::string(52, '-') << "\n";
    if (gurobi_available_count > 0) {
        std::cout << std::left << std::setw(30) << "[Gurobi] Total MIP time (ms)"
            << std::right << std::setw(10) << std::fixed << std::setprecision(2) << gurobi_total_ms << "\n";
        std::cout << std::left << std::setw(30) << "[Gurobi] Max crossings"
            << std::right << std::setw(10) << gurobi_max_ct << "\n";
        std::cout << std::left << std::setw(30) << "[Gurobi] Slowest instance (ms)"
            << std::right << std::setw(10) << std::fixed << std::setprecision(2) << gurobi_max_ms << "\n";
        if (gurobi_available_count < static_cast<int>(results.size())) {
            std::cout << "  (Gurobi totals over " << gurobi_available_count
                << "/" << results.size() << " instances)\n";
        }
    }
    else {
        std::cout << std::left << std::setw(30) << "[Gurobi]"
            << std::right << std::setw(22) << "N/A (unavailable)" << "\n";
    }
    std::cout << std::string(52, '=') << "\n";
}

static void printComparisonSummary(const std::vector<CompResult>& results) {
    int    highs_optimal_count = 0;
    double highs_ms = 0, bf_ms = 0;
    int    gurobi_optimal_count = 0, gurobi_available_count = 0;
    double gurobi_ms = 0;

    for (const auto& r : results) {
        if (r.highs_optimal) ++highs_optimal_count;
        highs_ms += r.highs_time_ms;
        bf_ms += r.bf_time_ms;
        if (r.gurobi_available) {
            ++gurobi_available_count;
            if (r.gurobi_optimal) ++gurobi_optimal_count;
            gurobi_ms += r.gurobi_time_ms;
        }
    }
    int n = static_cast<int>(results.size());

    std::cout << "\n" << std::string(52, '=') << "\n";
    std::cout << "COMPARISON SUMMARY\n" << std::string(52, '-') << "\n";
    std::cout << std::left << std::setw(30) << "Configurations run"
        << std::right << std::setw(10) << n << "\n";
    std::cout << std::left << std::setw(30) << "[HiGHS] optimal"
        << std::right << std::setw(9) << highs_optimal_count << " / " << n << "\n";
    std::cout << std::left << std::setw(30) << "[HiGHS] Avg MIP time (ms)"
        << std::right << std::setw(10) << std::fixed << std::setprecision(2)
        << (n ? highs_ms / n : 0.0) << "\n";
    std::cout << std::string(52, '-') << "\n";
    if (gurobi_available_count > 0) {
        std::cout << std::left << std::setw(30) << "[Gurobi] optimal"
            << std::right << std::setw(9) << gurobi_optimal_count << " / " << gurobi_available_count << "\n";
        std::cout << std::left << std::setw(30) << "[Gurobi] Avg MIP time (ms)"
            << std::right << std::setw(10) << std::fixed << std::setprecision(2)
            << (gurobi_available_count ? gurobi_ms / gurobi_available_count : 0.0) << "\n";
    }
    else {
        std::cout << std::left << std::setw(30) << "[Gurobi]"
            << std::right << std::setw(22) << "N/A (unavailable)" << "\n";
    }
    std::cout << std::string(52, '-') << "\n";
    std::cout << std::left << std::setw(30) << "Avg BF  time (ms)"
        << std::right << std::setw(10) << std::fixed << std::setprecision(2)
        << (n ? bf_ms / n : 0.0) << "\n";
    std::cout << std::string(52, '=') << "\n";
}

// ============================================================================
// Part 3: one model per layer vs a single model
// ============================================================================

#ifndef BENCHMARK_DIR
#define BENCHMARK_DIR "benchmark"
#endif
#ifndef NORTH_BENCHMARK_DIR
#define NORTH_BENCHMARK_DIR "north"
#endif

namespace bi = benchmark_instances;

// Each configuration is timed this many times on fresh copies; the best
// time counts, so that a one-off hiccup of the machine does not.
static constexpr int SCOPE_REPEATS = 3;

struct ScopeInstance {
    std::string name;
    bool        north = false;
    std::vector<std::pair<int, bi::HyperedgeRecord>> records; // CSV
    bi::PreparedInstance prepared;                             // GraphML
};

struct ScopeResult {
    std::string name;
    bool        north = false;
    int         mip_layers = 0;          // layers with at least two bars
    bool        gurobi_available = false;
    // [backend: 0 HiGHS, 1 Gurobi][scope: 0 one model per layer, 1 single model]
    double      ms[2][2] = {};
    int         crossings[2][2] = {};
};

static std::vector<ScopeInstance> loadScopeInstances() {
    std::vector<ScopeInstance> instances;
    std::vector<fs::path> csv_files;
    if (fs::exists(BENCHMARK_DIR))
        for (const auto& entry : fs::directory_iterator(BENCHMARK_DIR))
            if (entry.path().extension() == ".csv") csv_files.push_back(entry.path());
    std::sort(csv_files.begin(), csv_files.end());
    for (const auto& path : csv_files) {
        ScopeInstance inst;
        inst.name = path.stem().string();
        inst.records = bi::parseBenchmarkCsv(path);
        instances.push_back(std::move(inst));
    }
    if (fs::exists(NORTH_BENCHMARK_DIR))
        for (const auto& path : bi::findGraphFiles(NORTH_BENCHMARK_DIR)) {
            try {
                ScopeInstance inst;
                inst.name = path.stem().string();
                inst.north = true;
                inst.prepared = bi::prepareInstance(inst.name, bi::parseGraphML(path));
                instances.push_back(std::move(inst));
            }
            catch (const std::exception& ex) {
                std::cerr << "  [SKIP] " << path.stem().string() << ": " << ex.what() << "\n";
            }
        }
    return instances;
}

static void buildScopeGraph(ResultsGraph& g, const ScopeInstance& inst) {
    // The CSV builder reports every connection it skips; once is enough.
    std::ostringstream quiet;
    std::streambuf* old = std::cout.rdbuf(quiet.rdbuf());
    if (inst.north) {
        bi::BuildStats stats;
        bi::buildFromPrepared(g, inst.prepared, stats, false);
    }
    else {
        bi::buildFromCsvRecords(g, inst.records);
    }
    std::cout.rdbuf(old);
}

static ScopeResult runScope(const ScopeInstance& inst, bool gurobi_available) {
    ScopeResult r;
    r.name = inst.name;
    r.north = inst.north;
    r.gurobi_available = gurobi_available;

    const HorizontalOrderScope previous = horizontalOrderScope();
    for (int backend = 0; backend < 2; ++backend) {
        if (backend == 1 && !gurobi_available) continue;
        setGurobiAllowed(backend == 1);
        for (int scope = 0; scope < 2; ++scope) {
            setHorizontalOrderScopeForTesting(scope == 0 ? HorizontalOrderScope::kPerLayer
                : HorizontalOrderScope::kSingleModel);
            double best = std::numeric_limits<double>::max();
            for (int rep = 0; rep < SCOPE_REPEATS; ++rep) {
                ResultsGraph g(inst.name);
                buildScopeGraph(g, inst);
                g.assignXCoordinates();
                auto t0 = std::chrono::high_resolution_clock::now();
                g.orderAllLayers();
                auto t1 = std::chrono::high_resolution_clock::now();
                best = std::min(best, std::chrono::duration<double, std::milli>(t1 - t0).count());

                int crossings = 0, mip_layers = 0;
                for (const auto& [layer, data] : g.getLayers()) {
                    crossings += totalCrossings(data.outgoing_edges, g.nodeLayout());
                    if (data.outgoing_edges.size() >= 2) ++mip_layers;
                }
                r.crossings[backend][scope] = crossings;
                r.mip_layers = mip_layers;
            }
            r.ms[backend][scope] = best;
        }
    }
    setGurobiAllowed(true);
    setHorizontalOrderScopeForTesting(previous);
    return r;
}

static void writeScopeCsv(const std::vector<ScopeResult>& results) {
    fs::path out = SOURCE_DIR / "results_scope.csv";
    std::ofstream f(out);
    f << "instance;suite;mip_layers;highs_per_layer_ms;highs_single_ms;highs_per_layer_crossings;highs_single_crossings;"
         "gurobi_per_layer_ms;gurobi_single_ms;gurobi_per_layer_crossings;gurobi_single_crossings\n";
    for (const auto& r : results) {
        f << r.name << ";" << (r.north ? "north" : "csv") << ";" << r.mip_layers << ";"
            << fmtDouble(r.ms[0][0]) << ";" << fmtDouble(r.ms[0][1]) << ";"
            << r.crossings[0][0] << ";" << r.crossings[0][1] << ";";
        if (r.gurobi_available)
            f << fmtDouble(r.ms[1][0]) << ";" << fmtDouble(r.ms[1][1]) << ";"
                << r.crossings[1][0] << ";" << r.crossings[1][1] << "\n";
        else
            f << "N/A;N/A;N/A;N/A\n";
    }
    std::cout << "\nCSV written to " << fs::absolute(out) << "\n";
}

static void printScopeSummary(const std::vector<ScopeResult>& results, bool gurobi_available) {
    std::cout << "\n" << std::string(86, '=') << "\n"
        << "SUMMARY -- Part 3 (one model per layer vs a single model, best of "
        << SCOPE_REPEATS << " runs)\n" << std::string(86, '-') << "\n"
        << std::left << std::setw(10) << "Backend" << std::setw(8) << "Suite"
        << std::right << std::setw(6) << "Inst"
        << std::setw(14) << "Per layer ms" << std::setw(12) << "Single ms"
        << std::setw(10) << "Speedup" << std::setw(14) << "Single wins"
        << std::setw(12) << "Same cross" << "\n" << std::string(86, '-') << "\n";
    for (int backend = 0; backend < 2; ++backend) {
        if (backend == 1 && !gurobi_available) continue;
        for (int suite = 0; suite < 3; ++suite) { // csv, north, all
            int n = 0, single_wins = 0, same = 0;
            double per = 0.0, single = 0.0;
            for (const auto& r : results) {
                if (suite == 0 && r.north) continue;
                if (suite == 1 && !r.north) continue;
                ++n;
                per += r.ms[backend][0];
                single += r.ms[backend][1];
                if (r.ms[backend][1] < r.ms[backend][0]) ++single_wins;
                if (r.crossings[backend][0] == r.crossings[backend][1]) ++same;
            }
            if (n == 0) continue;
            std::cout << std::left << std::setw(10) << (backend == 0 ? "HiGHS" : "Gurobi")
                << std::setw(8) << (suite == 0 ? "CSV" : suite == 1 ? "North" : "All")
                << std::right << std::setw(6) << n
                << std::setw(14) << std::fixed << std::setprecision(1) << per
                << std::setw(12) << std::fixed << std::setprecision(1) << single
                << std::setw(9) << std::fixed << std::setprecision(2) << (single > 0 ? per / single : 0.0) << "x"
                << std::setw(14) << single_wins
                << std::setw(12) << same << "\n";
        }
    }
    std::cout << std::string(86, '=') << "\n";
}

// ============================================================================
// main
// ============================================================================

int main(int argc, char* argv[]) {
    bool scope_only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--scope-only") scope_only = true;
        else { std::cerr << "ERROR: unknown option " << a << "\n"; return 1; }
    }

    // This tool measures the MIP alone, as it always has: the heuristic
    // warm start has its own tool (horizontalOrderWarmStartResults.cpp).
    setHorizontalOrderPipelineForTesting(HorizontalOrderPipeline::kMipOnly);

    std::cout << "Horizontal Order MIP — Efficiency Measurements\n";
    std::cout << "RNG seed: " << RNG_SEED << "\n";
    const bool gurobi_available = isGurobiUsableForHorizontalOrderTesting();
    std::cout << "Gurobi  : " << (gurobi_available
        ? "available (valid license detected) -- Gurobi columns will run"
        : "unavailable -- Gurobi columns will be reported as N/A") << "\n\n";

    if (!scope_only) {

    // ── Part 1: stress ────────────────────────────────────────────────────────
    std::cout << "----- Part 1: Stress test (MIP only, nodes 3..25) --------------------- \n";
    std::vector<StressResult> stress_results;
    for (const auto& cfg : buildStressConfigs()) {
        try {
            StressResult r = runStress(cfg);
            stress_results.push_back(r);
            std::cout << "  " << std::left << std::setw(28) << r.name
                << "  HiGHS ct=" << std::setw(5) << r.highs_crossings
                << " " << std::fixed << std::setprecision(2) << r.highs_time_ms << "ms";
            if (r.gurobi_available)
                std::cout << "  |  Gurobi ct=" << std::setw(5) << r.gurobi_crossings
                << " " << std::fixed << std::setprecision(2) << r.gurobi_time_ms << "ms\n";
            else
                std::cout << "  |  Gurobi N/A\n";
        }
        catch (const std::exception& ex) {
            std::cerr << "  [SKIP] n=" << cfg.n << " e=" << cfg.e
                << ": " << ex.what() << "\n";
        }
    }
    printStressSummary(stress_results);
    writeStressCsv(stress_results);

    // ── Part 2: MIP vs brute force ────────────────────────────────────────────
    std::cout << "\n----- Part 2: MIP vs brute force (edges 2..7) ---------------------\n";
    std::vector<CompResult> comp_results;
    for (const auto& cfg : buildCompConfigs()) {
        try {
            CompResult r = runComparison(cfg);
            comp_results.push_back(r);
            std::cout << "  " << std::left << std::setw(24) << r.name
                << "  HiGHS=" << std::setw(4) << r.highs_crossings
                << " (" << std::fixed << std::setprecision(1) << r.highs_time_ms << "ms)"
                << (r.highs_optimal ? " OK" : " SUBOPT");
            if (r.gurobi_available) {
                std::cout << "  |  Gurobi=" << std::setw(4) << r.gurobi_crossings
                    << " (" << std::fixed << std::setprecision(1) << r.gurobi_time_ms << "ms)"
                    << (r.gurobi_optimal ? " OK" : " SUBOPT");
            }
            else {
                std::cout << "  |  Gurobi N/A";
            }
            std::cout << "  |  BF=" << std::setw(4) << r.bf_crossings
                << " (" << std::fixed << std::setprecision(1) << r.bf_time_ms << "ms)\n";
        }
        catch (const std::exception& ex) {
            std::cerr << "  [SKIP] n=" << cfg.n << " e=" << cfg.e
                << ": " << ex.what() << "\n";
        }
    }
    printComparisonSummary(comp_results);
    writeComparisonCsv(comp_results);
    }

    // ── Part 3: one model per layer vs a single model ─────────────────────────
    {
        std::cout << "\n----- Part 3: one model per layer vs a single model (benchmark instances) -----\n";
        const std::vector<ScopeInstance> instances = loadScopeInstances();
        std::vector<ScopeResult> scope_results;
        int done = 0;
        for (const auto& inst : instances) {
            try {
                scope_results.push_back(runScope(inst, gurobi_available));
            }
            catch (const std::exception& ex) {
                std::cerr << "  [SKIP] " << inst.name << ": " << ex.what() << "\n";
            }
            if (++done % 100 == 0) std::cout << "  " << done << " / " << instances.size() << " instances\n";
        }
        printScopeSummary(scope_results, gurobi_available);
        writeScopeCsv(scope_results);
    }

    return 0;
}