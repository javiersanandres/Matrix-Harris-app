// ============================================================================
// horizontalOrderWarmStartResults.cpp
//
// How the heuristic warm start of the horizontal order (horizontalOrder.cpp)
// behaves, against the MIP alone (horizontalOrderMIP.cpp, warm-started with
// the bars' current order, as before the heuristic existed).
//
// Every measurement runs with BOTH backends, HiGHS and Gurobi (Gurobi when it
// is usable on this machine; N/A otherwise), and with three pipelines
// (HorizontalOrderBackendTestHook.h):
//   - MIP only            one block per layer, every bar, current order as start;
//   - heuristic + MIP     production: components, heuristic, bound, MIP on the
//                         components left;
//   - heuristic only      what the MIP is handed (backend-independent).
// Crossings are counted as the model counts them (the cost table), so the
// three are comparable.
//
// ── Part 1: stress (random two-layer graphs) ─────────────────────────────────
//
//   The generator of horizontalOrderResults.cpp at larger sizes: n upper and n
//   lower boxes, e = n, 2n, 3n hyperedges. One layer gap, the layout's full
//   budget (SolveBudget::full(): the MIP gets 1 s for one layer).
//   Results -> results_warm_start_stress.csv
//
// ── Part 2: real drawings ────────────────────────────────────────────────────
//
//   The CSV benchmark (benchmarkAnalysis/benchmark), the everyday drawings
//   (portAssignment/simple) and the public Harris matrices
//   (portAssignment/harris). Not the North DAGs. Every layer ordered at once,
//   as computeLayout does, under both budgets: quick() (0.35 s, an edit) and
//   full() (4 s).
//   Results -> results_warm_start_instances.csv
//
// Times are the best of REPEATS runs on fresh copies.
//
// Command line: horizontalOrderWarmStartResults   (no options)
// ============================================================================

#include "HorizontalOrder.h"
#include "HorizontalOrderBackendTestHook.h"
#include "GraphicalHypergraph.h"
#include "BenchmarkInstances.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef BENCHMARK_DIR
#define BENCHMARK_DIR "benchmark"
#endif
#ifndef SIMPLE_BENCHMARK_DIR
#define SIMPLE_BENCHMARK_DIR "simple"
#endif
#ifndef HARRIS_BENCHMARK_DIR
#define HARRIS_BENCHMARK_DIR "harris"
#endif

namespace fs = std::filesystem;
namespace bi = benchmark_instances;
using namespace hypergraph_logic;
using namespace horizontal_overlapping_internal;

static constexpr unsigned int RNG_SEED = 42;
static constexpr int REPEATS = 3;
static const fs::path SOURCE_DIR = fs::path(__FILE__).parent_path();

// ============================================================================
// Graph with the steps this tool drives
// ============================================================================

class ResultsGraph : public GraphicalHypergraph {
public:
    explicit ResultsGraph(const std::string& name) : GraphicalHypergraph(name) {}
    void assignXCoordinates() { GraphicalHypergraph::assignXCoordinates(); }
    void setBudget(const SolveBudget& budget) { solve_budget_ = budget; }
    void orderAllLayers() {
        std::set<int> all;
        for (const auto& [layer, _] : getLayers()) all.insert(layer);
        GraphicalHypergraph::orderHyperedges(all);
    }
};

using Builder = std::function<void(ResultsGraph&)>;

// ============================================================================
// Random two-layer hypergraph generator (as in horizontalOrderResults.cpp)
// ============================================================================

static void generateTwoLayer(ResultsGraph& g, int upper_nodes, int lower_nodes, int num_edges,
    int min_src, int max_src, int min_tgt, int max_tgt, unsigned int seed)
{
    std::mt19937 rng(seed);
    std::vector<NodePtr> upper(upper_nodes), lower(lower_nodes);
    for (int i = 0; i < upper_nodes; ++i) upper[i] = g.createNode("U" + std::to_string(i), 0, i, nullptr);
    for (int j = 0; j < lower_nodes; ++j) lower[j] = g.createNode("L" + std::to_string(j), 0, j, nullptr);

    std::vector<std::set<int>> connected(upper_nodes);
    using IndexVec = std::vector<int>;
    std::set<std::pair<IndexVec, IndexVec>> used;
    std::uniform_int_distribution<int> sdist(min_src, max_src);
    std::vector<int> up_pool(upper_nodes);
    std::iota(up_pool.begin(), up_pool.end(), 0);

    int created = 0, attempts = 0;
    const int MAX_ATTEMPTS = std::min(num_edges * 500, 20000);
    while (created < num_edges && attempts < MAX_ATTEMPTS) {
        ++attempts;
        const int ns = sdist(rng);
        std::shuffle(up_pool.begin(), up_pool.end(), rng);
        IndexVec si(up_pool.begin(), up_pool.begin() + ns);
        std::sort(si.begin(), si.end());

        std::set<int> forbidden;
        for (int u : si) forbidden.insert(connected[u].begin(), connected[u].end());
        std::vector<int> avail_lo;
        for (int j = 0; j < lower_nodes; ++j) if (!forbidden.count(j)) avail_lo.push_back(j);
        if (static_cast<int>(avail_lo.size()) < min_tgt) continue;

        const int nt = std::uniform_int_distribution<int>(
            min_tgt, std::min(max_tgt, static_cast<int>(avail_lo.size())))(rng);
        std::shuffle(avail_lo.begin(), avail_lo.end(), rng);
        IndexVec ti(avail_lo.begin(), avail_lo.begin() + nt);
        std::sort(ti.begin(), ti.end());
        if (!used.insert({ si, ti }).second) continue;
        for (int u : si) for (int v : ti) connected[u].insert(v);

        HyperedgePtr edge = g.addConnection(upper[si[0]], lower[ti[0]]);
        for (int i = 1; i < ns; ++i) g.addSourceToEdge(edge, upper[si[i]]);
        for (int j = 1; j < nt; ++j) g.addTargetToEdge(edge, lower[ti[j]]);
        ++created;
    }
    if (created < num_edges)
        throw std::runtime_error("generateTwoLayer: could only place " + std::to_string(created) +
            " / " + std::to_string(num_edges) + " unique edges");
}

// ============================================================================
// One measurement
// ============================================================================

enum Pipeline { kMipOnly = 0, kWarm = 1, kHeuristic = 2 };

struct Run {
    bool   done = false;
    double ms = 0.0;               // best of REPEATS
    HorizontalOrderStats stats;    // of the fastest run
};

static Run measure(const Builder& build, const SolveBudget& budget, int pipeline, MIPBackendOverride backend) {
    Run run;
    run.ms = std::numeric_limits<double>::max();
    for (int rep = 0; rep < REPEATS; ++rep) {
        ResultsGraph g("instance");
        { // the CSV builder reports every connection it skips: silence it
            // (restored even when the build throws: a generator that cannot
            // place its edges must not leave std::cout on a dead buffer)
            std::ostringstream quiet;
            struct Restore {
                std::streambuf* old;
                ~Restore() { std::cout.rdbuf(old); }
            } restore{ std::cout.rdbuf(quiet.rdbuf()) };
            build(g);
        }
        g.setBudget(budget);
        g.assignXCoordinates();
        setHorizontalOrderPipelineForTesting(pipeline == kMipOnly ? HorizontalOrderPipeline::kMipOnly
            : pipeline == kWarm ? HorizontalOrderPipeline::kHeuristicThenMip
            : HorizontalOrderPipeline::kHeuristicOnly);
        setHorizontalOrderBackendOverrideForTesting(backend);
        const auto t0 = std::chrono::steady_clock::now();
        g.orderAllLayers();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms < run.ms) { run.ms = ms; run.stats = lastHorizontalOrderStats(); }
    }
    setHorizontalOrderPipelineForTesting(HorizontalOrderPipeline::kHeuristicThenMip);
    run.done = true;
    return run;
}

// One instance under one budget: [backend: 0 HiGHS, 1 Gurobi][pipeline: MIP only, heuristic + MIP],
// plus the heuristic alone.
struct Result {
    std::string name;
    std::string suite;
    std::string budget;
    Run runs[2][2];
    Run heuristic;
};

static Result measureAll(const std::string& name, const std::string& suite, const std::string& budget_name,
    const SolveBudget& budget, const Builder& build, bool gurobi)
{
    Result r;
    r.name = name;
    r.suite = suite;
    r.budget = budget_name;
    for (int b = 0; b < 2; ++b) {
        if (b == 1 && !gurobi) continue;
        const MIPBackendOverride backend = b == 0 ? MIPBackendOverride::kForceHighs : MIPBackendOverride::kForceGurobi;
        for (int p = kMipOnly; p <= kWarm; ++p) r.runs[b][p] = measure(build, budget, p, backend);
    }
    r.heuristic = measure(build, budget, kHeuristic, MIPBackendOverride::kAuto);
    return r;
}

// ============================================================================
// Output
// ============================================================================

static std::string fmtDouble(double v, int precision = 3) {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(precision) << v;
    std::string s = ss.str();
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

static void printLine(const Result& r) {
    const HorizontalOrderStats& h = r.heuristic.stats;
    std::cout << "  " << std::left << std::setw(30) << r.name << std::setw(6) << r.budget << std::right
        << " bars " << std::setw(4) << h.bars << " cyc " << std::setw(3) << h.components
        << " (max " << std::setw(3) << h.largest_component << ", proven " << std::setw(3) << h.proven_by_bound << ")"
        << "  start " << std::setw(5) << h.crossings_before << " heur " << std::setw(5) << h.crossings_after
        << " (" << std::fixed << std::setprecision(1) << r.heuristic.ms << " ms)";
    for (int b = 0; b < 2; ++b) {
        if (!r.runs[b][0].done) { std::cout << " | " << (b == 0 ? "HiGHS" : "Gurobi") << " N/A"; continue; }
        std::cout << " | " << (b == 0 ? "HiGHS" : "Gurobi")
            << " MIP " << std::setw(5) << r.runs[b][0].stats.crossings_after << " " << std::setw(7) << r.runs[b][0].ms << " ms"
            << ", heur+MIP " << std::setw(5) << r.runs[b][1].stats.crossings_after << " " << std::setw(7) << r.runs[b][1].ms << " ms";
    }
    std::cout << "\n";
}

static void writeCsv(const std::vector<Result>& results, const std::string& file) {
    const fs::path out = SOURCE_DIR / file;
    std::ofstream f(out);
    f << "instance;suite;budget;layers;bars;cyclic_components;largest_component;proven_by_bound;"
         "start_crossings;heuristic_crossings;heuristic_ms";
    for (const char* b : { "highs", "gurobi" })
        for (const char* p : { "mip_only", "heur_mip" })
            f << ";" << b << "_" << p << "_crossings;" << b << "_" << p << "_ms;" << b << "_" << p << "_mip_ms;"
              << b << "_" << p << "_mip_blocks;" << b << "_" << p << "_mip_columns;" << b << "_" << p << "_mip_rows;"
              << b << "_" << p << "_mip_success";
    f << "\n";
    for (const Result& r : results) {
        const HorizontalOrderStats& h = r.heuristic.stats;
        f << r.name << ";" << r.suite << ";" << r.budget << ";" << h.layers << ";" << h.bars << ";" << h.components << ";"
          << h.largest_component << ";" << h.proven_by_bound << ";" << h.crossings_before << ";" << h.crossings_after << ";"
          << fmtDouble(r.heuristic.ms);
        for (int b = 0; b < 2; ++b)
            for (int p = 0; p < 2; ++p) {
                const Run& run = r.runs[b][p];
                if (!run.done) { f << ";N/A;N/A;N/A;N/A;N/A;N/A;N/A"; continue; }
                const HorizontalOrderStats& s = run.stats;
                f << ";" << s.crossings_after << ";" << fmtDouble(run.ms) << ";" << fmtDouble(s.mip_ms) << ";"
                  << s.mip_blocks << ";" << s.mip_columns << ";" << s.mip_rows << ";"
                  << (s.mip_ran ? (s.mip_success ? "yes" : "no") : "not run");
            }
        f << "\n";
    }
    std::cout << "CSV written to " << fs::absolute(out) << "\n";
}

// Per backend and group of results: time and crossings of both pipelines,
// and how good the warm start was.
static void printSummary(const std::string& title, const std::vector<Result>& results,
    const std::function<std::string(const Result&)>& group_of)
{
    std::vector<std::string> groups;
    for (const Result& r : results)
        if (std::find(groups.begin(), groups.end(), group_of(r)) == groups.end()) groups.push_back(group_of(r));

    const int W = 128;
    std::cout << "\n" << std::string(W, '=') << "\n" << title << "\n" << std::string(W, '-') << "\n"
        << std::left << std::setw(8) << "Backend" << std::setw(16) << "Group" << std::right
        << std::setw(5) << "Inst" << std::setw(13) << "MIP-only ms" << std::setw(13) << "heur+MIP ms"
        << std::setw(9) << "Speedup" << std::setw(13) << "MIP-only ct" << std::setw(13) << "heur+MIP ct"
        << std::setw(8) << "Better" << std::setw(7) << "Worse" << std::setw(11) << "No-MIP %"
        << std::setw(10) << "Heur ct" << std::setw(11) << "Heur=final" << "\n" << std::string(W, '-') << "\n";
    for (int b = 0; b < 2; ++b)
        for (const std::string& group : groups) {
            int n = 0, better = 0, worse = 0, no_mip = 0, heur_exact = 0;
            double ms_mip = 0, ms_warm = 0;
            long long ct_mip = 0, ct_warm = 0, ct_heur = 0;
            for (const Result& r : results) {
                if (group_of(r) != group || !r.runs[b][0].done) continue;
                const HorizontalOrderStats& m = r.runs[b][0].stats;
                const HorizontalOrderStats& w = r.runs[b][1].stats;
                ++n;
                ms_mip += r.runs[b][0].ms;
                ms_warm += r.runs[b][1].ms;
                ct_mip += m.crossings_after;
                ct_warm += w.crossings_after;
                ct_heur += w.crossings_heuristic;
                if (w.crossings_after < m.crossings_after) ++better;
                if (w.crossings_after > m.crossings_after) ++worse;
                if (!w.mip_ran) ++no_mip;
                if (w.crossings_heuristic == w.crossings_after) ++heur_exact;
            }
            if (n == 0) continue;
            std::cout << std::left << std::setw(8) << (b == 0 ? "HiGHS" : "Gurobi") << std::setw(16) << group << std::right
                << std::setw(5) << n
                << std::setw(13) << std::fixed << std::setprecision(1) << ms_mip
                << std::setw(13) << std::fixed << std::setprecision(1) << ms_warm
                << std::setw(8) << std::fixed << std::setprecision(2) << (ms_warm > 0 ? ms_mip / ms_warm : 0.0) << "x"
                << std::setw(13) << ct_mip << std::setw(13) << ct_warm
                << std::setw(8) << better << std::setw(7) << worse
                << std::setw(10) << std::fixed << std::setprecision(1) << 100.0 * no_mip / n << "%"
                << std::setw(10) << ct_heur << std::setw(7) << heur_exact << "/" << std::setw(3) << n << "\n";
        }
    std::cout << std::string(W, '=') << "\n"
        << "  Better/Worse: instances where heuristic + MIP ends with fewer/more crossings than the MIP alone.\n"
        << "  No-MIP: instances heuristic + MIP solved without any model (acyclic or bound reached).\n"
        << "  Heur ct: crossings of the warm start handed to the MIP; Heur=final: instances the MIP could not improve.\n";
}

// ============================================================================
// main
// ============================================================================

int main() {
    std::cout << std::unitbuf; // progress shows as it goes, even when piped to a file
    std::cout << "Horizontal order -- heuristic warm start vs MIP only\n";
    const bool gurobi = isGurobiUsableForHorizontalOrderTesting();
    std::cout << "Gurobi: " << (gurobi ? "available -- both backends run"
                                       : "unavailable -- Gurobi columns are N/A") << "\n";
    std::cout << "Times: best of " << REPEATS << " runs.\n\n";

    // ── Part 1: stress ────────────────────────────────────────────────────────
    std::cout << "----- Part 1: stress (random two-layer graphs, full budget) -----\n";
    std::vector<Result> stress;
    for (int n : { 8, 12, 16, 20, 25, 30, 40, 50 })
        for (int mult : { 1, 2, 3 }) {
            const int e = n * mult;
            const int max_src = std::max(1, std::min(n / 2, 4));
            const std::string name = "random_(" + std::to_string(n) + "," + std::to_string(e) + ")";
            const Builder build = [=](ResultsGraph& g) {
                generateTwoLayer(g, n, n, e, 1, max_src, 1, max_src, RNG_SEED);
            };
            try {
                stress.push_back(measureAll(name, "random", "full", SolveBudget::full(), build, gurobi));
                printLine(stress.back());
            }
            catch (const std::exception& ex) {
                std::cerr << "  [SKIP] " << name << ": " << ex.what() << "\n";
            }
        }
    printSummary("SUMMARY -- Part 1 (stress)", stress, [](const Result& r) {
        return std::string(r.heuristic.stats.bars < 40 ? "< 40 bars" : r.heuristic.stats.bars < 100 ? "40-99 bars" : "100+ bars");
        });
    writeCsv(stress, "results_warm_start_stress.csv");

    // ── Part 2: real drawings ─────────────────────────────────────────────────
    std::cout << "\n----- Part 2: real drawings (CSV benchmark, simple, Harris; quick and full budgets) -----\n";
    struct Suite { const char* name; const char* dir; };
    std::vector<Result> real;
    for (const Suite& suite : { Suite{ "csv", BENCHMARK_DIR }, Suite{ "simple", SIMPLE_BENCHMARK_DIR },
                                Suite{ "harris", HARRIS_BENCHMARK_DIR } }) {
        if (!fs::exists(suite.dir)) { std::cerr << "  [SKIP] " << suite.dir << " not found\n"; continue; }
        std::vector<fs::path> files;
        for (const auto& entry : fs::directory_iterator(suite.dir))
            if (entry.path().extension() == ".csv") files.push_back(entry.path());
        std::sort(files.begin(), files.end());
        for (const fs::path& path : files) {
            const auto records = bi::parseBenchmarkCsv(path);
            const Builder build = [records](ResultsGraph& g) { bi::buildFromCsvRecords(g, records); };
            for (const auto& [budget_name, budget] : { std::pair<std::string, SolveBudget>{ "quick", SolveBudget::quick() },
                                                       std::pair<std::string, SolveBudget>{ "full", SolveBudget::full() } }) {
                try {
                    real.push_back(measureAll(path.stem().string(), suite.name, budget_name, budget, build, gurobi));
                    printLine(real.back());
                }
                catch (const std::exception& ex) {
                    std::cerr << "  [SKIP] " << path.stem().string() << ": " << ex.what() << "\n";
                }
            }
        }
    }
    printSummary("SUMMARY -- Part 2 (real drawings)", real, [](const Result& r) { return r.suite + " " + r.budget; });
    writeCsv(real, "results_warm_start_instances.csv");
    return 0;
}
