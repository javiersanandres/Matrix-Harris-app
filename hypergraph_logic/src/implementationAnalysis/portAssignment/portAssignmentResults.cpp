// ============================================================================
// portAssignmentResults.cpp
//
// Greedy port assignment vs greedy + MIP refinement (portAssignmentMIP.cpp),
// on the benchmarks of benchmarkAnalysis.
//
// Every instance is laid out once, with the MIP as the last step of the
// pipeline, keeping a copy of the greedy drawing the MIP started from
// (port_assignment_mip::setKeepGreedyLayout): the two drawings compared are
// then exactly the MIP's input and output. (Laying the graph out twice, with
// and without the MIP, would not do: two builds of one instance need not get
// the same Brandes-Köpf x's.) A second layout with the MIP switched off only
// gives the time of the current pipeline.
//
// The MIP's report describes both drawings with the model's own terms: jogs, vertical overlaps, asymmetry,
// boxes off-centre, lone roots/leaves off their hyperedge's middle, distance
// to Brandes-Köpf, crossings, and the objective the MIP minimises. The
// crossings are also counted on both final graphs with the benchmarks'
// renderer-based counter, so that they compare with results_benchmark.csv.
//
// Command line
// -------------------------------------------------------------------------
//   portAssignmentResults [dir] [--north[=dir]] [--simple] [--gs] [--highs]
//                         [--min-nodes=N] [--max-nodes=N] [--stride=K]
//                         [--limit=N] [--no-gui]
//
//   dir            the CSV benchmark folder (default: benchmarkAnalysis/benchmark)
//   --north[=dir]  run the North DAGs (GraphML) instead (default folder:
//                  benchmarkAnalysis/north)
//   --simple       run the small everyday drawings of portAssignment/simple
//                  instead (chains, forks, joins, trees, diamonds, long edges:
//                  what users draw most), same CSV format as the benchmark
//   --harris       run the public Harris matrices of portAssignment/harris,
//                  each in two forms: <name>_pairs (one hyperedge per
//                  stratigraphic relation) and <name>_forks (one hyperedge per
//                  unit, to all the units directly below it). "Equal to" /
//                  "same as" units are merged into one. Sources:
//                    - T. S. Dye's hm package (github.com/tsdye/harris-matrix,
//                      examples/): harris_fig12 (Harris 1979, figure 12),
//                      herzog_hs95a (Herzog & Scollar 1991, fig. 9.5a),
//                      roskams_h, roskams_jumps (Roskams 2001) and
//                      catalhoyuk_bldg_1_5 (a real excavation, 690 units);
//                    - MOLA's ArkMatrix tests (gitlab.com/arklab/ArkMatrix,
//                      tests/harris/): mola_pre14 (a real MOLA site, 208
//                      units after merging), arkmatrix_bonn, arkmatrix_reduce
//   --gs           run Global Sifting (minimizeCrossings) before each layout,
//                  as the MH+GS column of the benchmarks
//   --highs        solve every MIP with HiGHS, even with Gurobi installed and
//                  licensed
//   --min-nodes / --max-nodes / --stride / --limit
//                  only run some instances (as northDagsPipelineResults)
//   --no-gui       skip the viewer
//
// Results go to results_port_assignment[_north|_simple][_gs][_highs].csv next
// to this file. The viewer then shows, for the instance picked, the greedy
// drawing on top and the greedy + MIP one below; Previous / Next (or the arrow
// keys, PageUp / PageDown) go through the instances one by one.
// ============================================================================

#include "BenchmarkInstances.h"
#include "GraphicalHypergraph.h"
#include "GurobiRuntime.h"
#include "HypergraphRenderer.h"
#include "LayoutTypes.h"
#include "PortAssignmentMIP.h"

#include <QApplication>
#include <QComboBox>
#include <QGraphicsPathItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QShortcut>
#include <QMainWindow>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QSplitter>
#include <QTransform>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#ifndef BENCHMARK_DIR
#define BENCHMARK_DIR "benchmark"
#endif
#ifndef NORTH_BENCHMARK_DIR
#define NORTH_BENCHMARK_DIR "north"
#endif
#ifndef SIMPLE_BENCHMARK_DIR
#define SIMPLE_BENCHMARK_DIR "simple"
#endif
#ifndef HARRIS_BENCHMARK_DIR
#define HARRIS_BENCHMARK_DIR "harris"
#endif

namespace fs = std::filesystem;
namespace pa_mip = hypergraph_logic::port_assignment_mip;
namespace bi = benchmark_instances;
using namespace hypergraph_logic;
using namespace ui;   // HypergraphRenderer lives in namespace ui

// The CSV is written next to this source file, regardless of where the
// binary is run from (same convention as the other analyses).
static const fs::path SOURCE_DIR = fs::path(__FILE__).parent_path();

// ============================================================================
// Command-line options
// ============================================================================

struct Options {
    fs::path dir = BENCHMARK_DIR;
    bool     north = false;
    bool     simple = false;  // the small everyday drawings of portAssignment/simple
    bool     harris = false;  // the public Harris matrices of portAssignment/harris
    bool     gs = false;
    bool     highs = false;
    bool     gui = true;
    int      min_nodes = 0;   // 0 = no lower bound
    int      max_nodes = 0;   // 0 = no upper bound
    int      stride = 1;
    int      limit = 0;       // 0 = run everything
};

static Options parseOptions(int argc, char* argv[])
{
    Options o;
    bool dir_given = false;
    auto intValue = [](const std::string& arg, const std::string& key) {
        return std::stoi(arg.substr(key.size()));
        };
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--north")                       o.north = true;
        else if (a.rfind("--north=", 0) == 0)     { o.north = true; o.dir = a.substr(8); dir_given = true; }
        else if (a == "--simple")                 o.simple = true;
        else if (a == "--harris")                 o.harris = true;
        else if (a == "--gs")                     o.gs = true;
        else if (a == "--highs")                  o.highs = true;
        else if (a == "--no-gui")                 o.gui = false;
        else if (a.rfind("--min-nodes=", 0) == 0) o.min_nodes = intValue(a, "--min-nodes=");
        else if (a.rfind("--max-nodes=", 0) == 0) o.max_nodes = intValue(a, "--max-nodes=");
        else if (a.rfind("--stride=", 0) == 0)    o.stride = std::max(1, intValue(a, "--stride="));
        else if (a.rfind("--limit=", 0) == 0)     o.limit = intValue(a, "--limit=");
        else if (a.rfind("--", 0) == 0)           throw std::runtime_error("Unknown option: " + a);
        else                                      { o.dir = a; dir_given = true; }
    }
    if (int(o.north) + int(o.simple) + int(o.harris) > 1)
        throw std::runtime_error("--north, --simple and --harris cannot be combined");
    if (o.north && !dir_given) o.dir = NORTH_BENCHMARK_DIR;
    if (o.simple && !dir_given) o.dir = SIMPLE_BENCHMARK_DIR;
    if (o.harris && !dir_given) o.dir = HARRIS_BENCHMARK_DIR;
    return o;
}

static fs::path csvPath(const Options& o) {
    std::string name = "results_port_assignment";
    if (o.north) name += "_north";
    if (o.simple) name += "_simple";
    if (o.harris) name += "_harris";
    if (o.gs) name += "_gs";
    if (o.highs) name += "_highs";
    return SOURCE_DIR / (name + ".csv");
}

// Which solver the MIPs will use, for the header.
static std::string solverInUse() {
    if (gurobiInUse()) return "Gurobi " + gurobiVersion();
    switch (gurobiStatus()) {
    case GurobiStatus::Ready:     return "HiGHS (Gurobi turned off by --highs)";
    case GurobiStatus::NoLicense: return "HiGHS (Gurobi installed, no license)";
    default:                      return "HiGHS (Gurobi not installed)";
    }
}

// ============================================================================
// Instances
// ============================================================================

// One instance, ready to be built as many times as needed.
struct Instance {
    std::string name;
    int nodes = 0;
    bool csv = true;
    std::vector<std::pair<int, bi::HyperedgeRecord>> records; // CSV
    bi::PreparedInstance prepared;                             // GraphML
};

static void build(GraphicalHypergraph& g, const Instance& inst) {
    if (inst.csv) {
        bi::buildFromCsvRecords(g, inst.records);
    }
    else {
        bi::BuildStats stats;
        bi::buildFromPrepared(g, inst.prepared, stats, false);
    }
}

static std::vector<Instance> loadInstances(const Options& o) {
    std::vector<Instance> instances;
    if (o.north) {
        int eligible = 0;
        for (const auto& path : bi::findGraphFiles(o.dir)) {
            try {
                Instance inst;
                inst.csv = false;
                inst.name = path.stem().string();
                inst.prepared = bi::prepareInstance(inst.name, bi::parseGraphML(path));
                inst.nodes = inst.prepared.nodes;
                if (o.min_nodes > 0 && inst.nodes < o.min_nodes) continue;
                if (o.max_nodes > 0 && inst.nodes > o.max_nodes) continue;
                if (eligible++ % o.stride != 0) continue;
                instances.push_back(std::move(inst));
                if (o.limit > 0 && static_cast<int>(instances.size()) >= o.limit) break;
            }
            catch (const std::exception& ex) {
                std::cerr << "  [SKIP] " << path.stem().string() << ": " << ex.what() << "\n";
            }
        }
        return instances;
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(o.dir))
        if (entry.path().extension() == ".csv") files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        Instance inst;
        inst.name = path.stem().string();
        inst.records = bi::parseBenchmarkCsv(path);
        std::unordered_set<std::string> labels;
        for (const auto& [id, rec] : inst.records) {
            labels.insert(rec.sources.begin(), rec.sources.end());
            labels.insert(rec.targets.begin(), rec.targets.end());
        }
        inst.nodes = static_cast<int>(labels.size());
        instances.push_back(std::move(inst));
        if (o.limit > 0 && static_cast<int>(instances.size()) >= o.limit) break;
    }
    return instances;
}

// ============================================================================
// Run one instance
// ============================================================================

struct Result {
    std::string name;
    int         nodes = 0;
    double      greedy_sec = 0.0;      // whole layout, MIP off
    double      mip_sec = 0.0;         // whole layout, MIP on
    pa_mip::Report report;                // what the MIP did (its greedy terms are the greedy drawing's)
    int         greedy_crossings = 0;  // renderer-based counter (as the benchmarks)
    int         mip_crossings = 0;
    int         greedy_bar_overlaps = 0; // bars sharing a level and meeting (see countBarOverlaps)
    int         mip_bar_overlaps = 0;

    // The terms of the drawing the MIP run ended with: the MIP's when it was
    // accepted, the greedy's otherwise.
    const pa_mip::LayoutTerms& finalTerms() const { return report.accepted ? report.mip : report.greedy; }
};

// A graph whose drawing can be swapped for another one of its own (the
// greedy one the MIP started from, or the final one).
class PortGraph : public GraphicalHypergraph {
public:
    explicit PortGraph(const std::string& name) : GraphicalHypergraph(name) {}
    const std::unordered_map<Node*, NodeLayout>& nodeLayout() const { return node_layout_; }
    // Every y depends on the ports' x (which bars are straight lines, which
    // bars can share a level, how deep each layer gap is), so all of them are
    // computed again for the drawing swapped in.
    void useLayout(const std::unordered_map<Node*, NodeLayout>& layout) {
        node_layout_ = layout;
        assignYCoordinates();
    }
};

// Pairs of horizontal bars of one layer gap at the same height whose spans
// (from their ports) meet: drawn as one line, they cannot be told apart.
static int countBarOverlaps(const GraphicalHypergraph& g) {
    const auto& nl = g.getNodeLayout();
    const auto& bar_y = g.getEdgeLayout();
    int total = 0;
    for (const auto& [layer, data] : g.getLayers()) {
        auto next = g.getLayers().find(layer + 1);
        if (next == g.getLayers().end()) continue;
        struct Bar { double lo, hi, y; };
        std::vector<Bar> bars;
        for (const auto& e : data.outgoing_edges) {
            double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
            for (const auto& n : data.nodes)
                for (const Port& p : nl.at(n.get()).source_ports)
                    if (p.edge == e.get()) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
            for (const auto& n : next->second.nodes)
                for (const Port& p : nl.at(n.get()).target_ports)
                    if (p.edge == e.get()) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
            auto y = bar_y.find(e.get());
            if (lo >= hi || y == bar_y.end()) continue; // a straight line: no bar
            bars.push_back({ lo, hi, y->second });
        }
        for (size_t i = 0; i < bars.size(); ++i)
            for (size_t j = i + 1; j < bars.size(); ++j)
                if (std::abs(bars[i].y - bars[j].y) < 1e-6 && bars[i].lo <= bars[j].hi && bars[j].lo <= bars[i].hi) ++total;
    }
    return total;
}

struct Run {
    Result                                result;
    PortGraph                             graph;
    std::unordered_map<Node*, NodeLayout> greedy_layout;  // the MIP's input
    std::unordered_map<Node*, NodeLayout> final_layout;   // what the pipeline ended with
};

static Run runInstance(const Instance& inst, bool gs) {
    Result r;
    r.name = inst.name;
    r.nodes = inst.nodes;

    auto layout = [&](GraphicalHypergraph& g, bool with_mip) {
        build(g, inst);
        pa_mip::setEnabled(with_mip);
        const auto t0 = std::chrono::high_resolution_clock::now();
        if (gs) g.minimizeCrossings();
        g.computeLayout();
        const auto t1 = std::chrono::high_resolution_clock::now();
        pa_mip::setEnabled(true);
        return std::chrono::duration<double>(t1 - t0).count();
    };

    // The current pipeline's time.
    {
        GraphicalHypergraph greedy(inst.name);
        r.greedy_sec = layout(greedy, false);
    }

    PortGraph graph(inst.name);
    pa_mip::setKeepGreedyLayout(true);
    r.mip_sec = layout(graph, true);
    pa_mip::setKeepGreedyLayout(false);
    r.report = pa_mip::lastReport();

    std::unordered_map<Node*, NodeLayout> final_layout = graph.nodeLayout();
    std::unordered_map<Node*, NodeLayout> greedy_layout = std::move(r.report.greedy_layout);
    r.report.greedy_layout.clear();
    if (greedy_layout.empty()) greedy_layout = final_layout; // the MIP did not run

    r.mip_crossings = bi::countLayoutCrossings(graph);
    r.mip_bar_overlaps = countBarOverlaps(graph);
    graph.useLayout(greedy_layout);
    r.greedy_crossings = bi::countLayoutCrossings(graph);
    r.greedy_bar_overlaps = countBarOverlaps(graph);
    graph.useLayout(final_layout);

    return Run{ std::move(r), std::move(graph), std::move(greedy_layout), std::move(final_layout) };
}

// ============================================================================
// Output
// ============================================================================

static constexpr int TABLE_WIDTH = 150;

static std::string arrow(double a, double b, int precision = 0) {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(precision) << a << ">" << b;
    return ss.str();
}

static void printTableHeader() {
    std::cout << "\n" << std::string(TABLE_WIDTH, '=') << "\n"
        << std::left << std::setw(18) << "Instance"
        << std::right << std::setw(6) << "Nodes"
        << std::right << std::setw(9) << "Cols"
        << std::right << std::setw(7) << "Bins"
        << std::right << std::setw(9) << "Solve s"
        << std::right << std::setw(8) << "Gap"
        << "  " << std::left << std::setw(26) << "Outcome"
        << std::right << std::setw(11) << "Jogs G>I"
        << std::right << std::setw(12) << "Overl G>I"
        << std::right << std::setw(12) << "Cross G>I"
        << std::right << std::setw(14) << "Asym G>I"
        << std::right << std::setw(16) << "Objective G>I"
        << "\n" << std::string(TABLE_WIDTH, '-') << "\n";
}

static void printRow(const Result& r) {
    const pa_mip::Report& rep = r.report;
    const pa_mip::LayoutTerms& g = rep.greedy;
    const pa_mip::LayoutTerms& f = r.finalTerms();
    std::ostringstream gap;
    if (rep.optimal) gap << "opt";
    else if (rep.mip_gap >= 0) gap << std::fixed << std::setprecision(1) << rep.mip_gap * 100.0 << "%";
    else gap << "-";
    std::cout
        << std::left << std::setw(18) << r.name
        << std::right << std::setw(6) << r.nodes
        << std::right << std::setw(9) << rep.columns
        << std::right << std::setw(7) << rep.binaries
        << std::right << std::setw(9) << std::fixed << std::setprecision(3) << rep.solve_seconds
        << std::right << std::setw(8) << gap.str()
        << "  " << std::left << std::setw(26) << (rep.outcome + (rep.warm_start || !rep.ran ? "" : " (cold)"))
        << std::right << std::setw(11) << arrow(g.jogs() + g.chain_jogs, f.jogs() + f.chain_jogs)
        << std::right << std::setw(12) << arrow(g.overlaps, f.overlaps)
        << std::right << std::setw(12) << arrow(r.greedy_crossings, r.mip_crossings)
        << std::right << std::setw(14) << arrow(g.asymmetry, f.asymmetry, 2)
        << std::right << std::setw(16) << arrow(g.objective, f.objective, 2)
        << "\n";
}

static void printSummary(const std::vector<Result>& results) {
    int accepted = 0, optimal = 0, cold = 0, no_solution = 0, not_better = 0, infeasible = 0;
    int boxes_g = 0, boxes_i = 0, nonfinite = 0, bars_g = 0, bars_i = 0, crowd_g = 0, crowd_i = 0;
    int jogs_g = 0, jogs_i = 0, overl_g = 0, overl_i = 0, cross_g = 0, cross_i = 0, chain_g = 0, chain_i = 0;
    double obj_g = 0, obj_i = 0, asym_g = 0, asym_i = 0, centre_g = 0, centre_i = 0, term_g = 0, term_i = 0;
    double bk_g = 0, bk_i = 0, gapd_g = 0, gapd_i = 0, clear_g = 0, clear_i = 0;
    int near_g = 0, near_i = 0, close_g = 0, close_i = 0; double fork_g = 0, fork_i = 0, far_g = 0, far_i = 0;
    double solve_total = 0, solve_max = 0, greedy_total = 0, mip_total = 0;
    int ran = 0, relaxed = 0;
    // The free-chain pass alone, on every solved MIP drawing (accepted or not):
    // before > after it.
    int fc_runs = 0, fc_near_b = 0, fc_near_a = 0, fc_jogs_b = 0, fc_jogs_a = 0, fc_cross_b = 0, fc_cross_a = 0;
    double fc_clear_b = 0, fc_clear_a = 0, fc_obj_b = 0, fc_obj_a = 0, fc_bk_b = 0, fc_bk_a = 0;
    int fc_moved = 0;
    for (const auto& r : results) {
        const pa_mip::Report& rep = r.report;
        const pa_mip::LayoutTerms& g = rep.greedy;
        const pa_mip::LayoutTerms& f = r.finalTerms();
        if (rep.ran) ++ran;
        if (rep.accepted) relaxed += rep.relaxed_chains;
        if (rep.ran && rep.outcome != "infeasible" && rep.outcome != "no solution in time") {
            const pa_mip::LayoutTerms& b = rep.mip_solved;
            const pa_mip::LayoutTerms& a = rep.mip;
            ++fc_runs; fc_moved += rep.relaxed_chains;
            fc_near_b += b.near_misses; fc_near_a += a.near_misses;
            fc_jogs_b += b.jogs() + b.chain_jogs; fc_jogs_a += a.jogs() + a.chain_jogs;
            fc_cross_b += b.crossings; fc_cross_a += a.crossings;
            fc_clear_b += b.clearance_px; fc_clear_a += a.clearance_px;
            fc_obj_b += b.objective; fc_obj_a += a.objective;
            fc_bk_b += b.bk_shift; fc_bk_a += a.bk_shift;
        }
        if (rep.accepted) ++accepted;
        if (rep.optimal) ++optimal;
        if (rep.ran && !rep.warm_start) ++cold;
        if (rep.outcome == "no solution in time") ++no_solution;
        if (rep.outcome == "infeasible") ++infeasible;
        if (rep.outcome == "greedy drawing has a non-finite x") ++nonfinite;
        boxes_g += g.box_overlaps; boxes_i += f.box_overlaps;
        bars_g += r.greedy_bar_overlaps; bars_i += r.mip_bar_overlaps;
        crowd_g += g.crowded_sides; crowd_i += f.crowded_sides;
        if (rep.outcome == "rejected: not better") ++not_better;
        jogs_g += g.jogs(); jogs_i += f.jogs();
        chain_g += g.chain_jogs; chain_i += f.chain_jogs;
        overl_g += g.overlaps; overl_i += f.overlaps;
        cross_g += r.greedy_crossings; cross_i += r.mip_crossings;
        obj_g += g.objective; obj_i += f.objective;
        asym_g += g.asymmetry; asym_i += f.asymmetry;
        centre_g += g.off_centre; centre_i += f.off_centre; far_g += g.off_centre_far; far_i += f.off_centre_far;
        term_g += g.terminal_offset; term_i += f.terminal_offset;
        bk_g += g.bk_shift; bk_i += f.bk_shift;
        clear_g += g.clearance_px; clear_i += f.clearance_px;
        near_g += g.near_misses; near_i += f.near_misses; fork_g += g.fork_offset; fork_i += f.fork_offset;
        gapd_g += g.gap_distortion; gapd_i += f.gap_distortion;
        close_g += g.close_chains; close_i += f.close_chains;
        solve_total += rep.solve_seconds;
        solve_max = std::max(solve_max, rep.solve_seconds);
        greedy_total += r.greedy_sec;
        mip_total += r.mip_sec;
    }
    const int n = static_cast<int>(results.size());
    auto line = [](const std::string& label, const std::string& value) {
        std::cout << std::left << std::setw(46) << label << std::right << std::setw(20) << value << "\n";
        };
    auto num = [](double v, int p) { std::ostringstream s; s << std::fixed << std::setprecision(p) << v; return s.str(); };
    std::cout << std::string(TABLE_WIDTH, '=') << "\n" << "SUMMARY (greedy > greedy + MIP)\n" << std::string(66, '-') << "\n";
    line("Instances run", std::to_string(n));
    line("MIP built and solved", std::to_string(ran));
    line("  accepted", std::to_string(accepted));
    line("  rejected: not better", std::to_string(not_better));
    line("  no solution in time", std::to_string(no_solution));
    line("  infeasible", std::to_string(infeasible));
    line("Not built: greedy drawing has a non-finite x", std::to_string(nonfinite));
    line("  proven optimal", std::to_string(optimal));
    line("  greedy not a valid start (cold)", std::to_string(cold));
    line("Solve time, mean / max (s)", num(n ? solve_total / n : 0.0, 3) + " / " + num(solve_max, 3));
    line("Layout time, total (s)", num(greedy_total, 2) + " > " + num(mip_total, 2));
    line("Jogs (wished alignments unmet), total", std::to_string(jogs_g) + " > " + std::to_string(jogs_i));
    line("Bent dummy chains, total", std::to_string(chain_g) + " > " + std::to_string(chain_i));
    line("Near-misses (< block_sep/2, not aligned), total", std::to_string(near_g) + " > " + std::to_string(near_i));
    line("Dummy stems off their fork's middle (seps)", num(fork_g, 2) + " > " + num(fork_i, 2));
    line("Free chains (both ends None) moved", std::to_string(relaxed));
    line("Vertical overlaps, total", std::to_string(overl_g) + " > " + std::to_string(overl_i));
    line("Clearance short of 2*MIN_VERTICAL_SEP (px)", num(clear_g, 1) + " > " + num(clear_i, 1));
    {
        int broken_greedy = 0, broken_final = 0;
        double mirror_greedy = 0.0, mirror_final = 0.0;
        for (const auto& r : results) {
            broken_greedy += r.report.greedy.fans_broken;
            broken_final += r.finalTerms().fans_broken;
            mirror_greedy += r.report.greedy.fan_asymmetry;
            mirror_final += r.finalTerms().fan_asymmetry;
        }
        line("Fans with one mirrored line aligned only", std::to_string(broken_greedy) + " > " + std::to_string(broken_final));
        line("Fan jogs off mirror images (seps)", num(mirror_greedy, 2) + " > " + num(mirror_final, 2));
    }
    line("Neighbour chains closer than 2*MIN_VERT_SEP", std::to_string(close_g) + " > " + std::to_string(close_i));
    line("Boxes too close / out of order, total", std::to_string(boxes_g) + " > " + std::to_string(boxes_i));
    line("Bars sharing a level and meeting, total", std::to_string(bars_g) + " > " + std::to_string(bars_i));
    line("Box sides with crowded ports, total", std::to_string(crowd_g) + " > " + std::to_string(crowd_i));
    line("Crossings (renderer counter), total", std::to_string(cross_g) + " > " + std::to_string(cross_i));
    line("Asymmetry (box widths), total", num(asym_g, 2) + " > " + num(asym_i, 2));
    line("Boxes off-centre (box widths), total", num(centre_g, 2) + " > " + num(centre_i, 2));
    line("  of which beyond a tenth of the width", num(far_g, 2) + " > " + num(far_i, 2));
    line("Lone roots/leaves off-middle (seps), total", num(term_g, 2) + " > " + num(term_i, 2));
    line("BK gap distortion (seps), total", num(gapd_g, 2) + " > " + num(gapd_i, 2));
    line("Distance to BK (seps), total", num(bk_g, 2) + " > " + num(bk_i, 2));
    line("Objective, total", num(obj_g, 2) + " > " + num(obj_i, 2));
    std::cout << std::string(66, '-') << "\n"
              << "FREE-CHAIN PASS ALONE (every solved MIP drawing, before > after)\n";
    line("Solved MIP drawings", std::to_string(fc_runs));
    line("Free chains moved", std::to_string(fc_moved));
    line("Jogs incl. bent chains", std::to_string(fc_jogs_b) + " > " + std::to_string(fc_jogs_a));
    line("Near-misses", std::to_string(fc_near_b) + " > " + std::to_string(fc_near_a));
    line("Clearance short of 2*MIN_VERTICAL_SEP (px)", num(fc_clear_b, 1) + " > " + num(fc_clear_a, 1));
    line("Crossings (model counter)", std::to_string(fc_cross_b) + " > " + std::to_string(fc_cross_a));
    line("Distance to BK (seps)", num(fc_bk_b, 2) + " > " + num(fc_bk_a, 2));
    line("Objective", num(fc_obj_b, 2) + " > " + num(fc_obj_a, 2));
    std::cout << std::string(TABLE_WIDTH, '=') << "\n";
}

static void writeCsv(const std::vector<Result>& results, const Options& o) {
    const fs::path out = csvPath(o);
    std::ofstream f(out);
    if (!f) {
        std::cerr << "WARNING: could not write CSV to " << out << "\n";
        return;
    }
    const char* terms[] = { "jogs", "chain_jogs", "overlaps", "overlap_px", "asymmetry", "off_centre",
                            "terminal_offset", "gap_distortion", "bk_shift", "model_crossings", "box_overlaps", "crowded_sides", "objective" };
    f << "instance;nodes;greedy_layout_sec;mip_layout_sec;solve_sec;backend;columns;rows;binaries;"
         "warm_start;optimal;mip_gap;outcome;greedy_crossings;mip_crossings;greedy_bar_overlaps;mip_bar_overlaps";
    for (const char* prefix : { "greedy_", "mip_" })
        for (const char* t : terms) f << ";" << prefix << t;
    f << "\n";
    auto termsOf = [&](const pa_mip::LayoutTerms& t) {
        f << ";" << t.jogs() << ";" << t.chain_jogs << ";" << t.overlaps << ";" << t.overlap_px << ";"
            << t.asymmetry << ";" << t.off_centre << ";" << t.terminal_offset << ";" << t.gap_distortion << ";"
            << t.bk_shift << ";" << t.crossings << ";" << t.box_overlaps << ";" << t.crowded_sides << ";" << t.objective;
        };
    f << std::fixed << std::setprecision(6);
    for (const auto& r : results) {
        const pa_mip::Report& rep = r.report;
        f << r.name << ";" << r.nodes << ";" << r.greedy_sec << ";" << r.mip_sec << ";" << rep.solve_seconds << ";"
            << rep.backend << ";" << rep.columns << ";" << rep.rows << ";" << rep.binaries << ";"
            << (rep.warm_start ? "yes" : "no") << ";" << (rep.optimal ? "yes" : "no") << ";" << rep.mip_gap << ";"
            << rep.outcome << ";" << r.greedy_crossings << ";" << r.mip_crossings << ";"
            << r.greedy_bar_overlaps << ";" << r.mip_bar_overlaps;
        termsOf(rep.greedy);
        termsOf(r.finalTerms());
        f << "\n";
    }
    std::cout << "\nCSV written to " << fs::absolute(out) << "\n";
}

// ============================================================================
// Post-run viewer
//
// For the selected instance, the greedy drawing (top) and the greedy + MIP one
// (bottom), both rendered by the app's own HypergraphRenderer.
// ============================================================================

// Ctrl+Wheel zooms; plain wheel/drag pans/scrolls as usual.
//
// A drawing is shown fitted: scaled to fill the view and centred, and fitted
// again whenever the view changes size (the window is maximised, the splitter
// moved), until the user zooms. fitAll() (the ⊙ button) goes back to it.
class ZoomableGraphicsView : public QGraphicsView {
public:
    explicit ZoomableGraphicsView(QWidget* parent = nullptr) : QGraphicsView(parent) {
        setRenderHint(QPainter::Antialiasing);
        setDragMode(QGraphicsView::ScrollHandDrag);
        setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    }

    // Relative to the current scale (the fitted one included).
    void zoomBy(double factor) {
        const double next = transform().m11() * factor;
        if (next < ZOOM_MIN || next > ZOOM_MAX) return;
        fitted_ = false;
        scale(factor, factor);
    }

    // The whole drawing, centred, as large as the view allows; the scene's
    // rectangle is the drawing's own (with a margin), so nothing left from an
    // earlier, larger drawing keeps it off centre.
    void fitAll() {
        fitted_ = true;
        if (!scene()) return;
        const QRectF items = scene()->itemsBoundingRect();
        if (items.isEmpty()) return;
        const double margin = 0.03 * std::max(items.width(), items.height());
        const QRectF rect = items.adjusted(-margin, -margin, margin, margin);
        scene()->setSceneRect(rect);
        setSceneRect(rect);
        resetTransform();
        fitInView(rect, Qt::KeepAspectRatio);
        centerOn(rect.center());
    }

protected:
    void wheelEvent(QWheelEvent* e) override {
        if (e->modifiers() & Qt::ControlModifier) {
            zoomBy(e->angleDelta().y() > 0 ? ZOOM_STEP : 1.0 / ZOOM_STEP);
            e->accept();
        }
        else {
            QGraphicsView::wheelEvent(e);
        }
    }

    void resizeEvent(QResizeEvent* e) override {
        QGraphicsView::resizeEvent(e);
        if (fitted_) fitAll();
    }

private:
    static constexpr double ZOOM_STEP = 1.15;
    static constexpr double ZOOM_MIN = 0.01;
    static constexpr double ZOOM_MAX = 8.0;
    bool fitted_ = true;
};

class PortViewerWindow : public QMainWindow {
public:
    // Takes ownership of the runs so both graphs -- and the Node*/Hyperedge*
    // pointers HypergraphRenderer keys its item maps by -- stay alive for as
    // long as the window is open.
    explicit PortViewerWindow(std::vector<Run> runs, QWidget* parent = nullptr)
        : QMainWindow(parent), runs_(std::move(runs))
    {
        setWindowTitle("Port assignment — greedy vs greedy + MIP");
        resize(1150, 900);
        setStyleSheet("QMainWindow, QWidget { background: #f5f5f5; }");

        auto* central = new QWidget(this);
        setCentralWidget(central);
        auto* vbox = new QVBoxLayout(central);
        vbox->setContentsMargins(10, 10, 10, 10);
        vbox->setSpacing(8);

        auto* topBar = new QHBoxLayout;
        auto* lbl = new QLabel("Instance:", central);
        lbl->setStyleSheet("color:#333333; font-size:12px;");
        combo_ = new QComboBox(central);
        combo_->setStyleSheet(
            "QComboBox {"
            "  background:#ffffff; color:#111111;"
            "  border:1px solid #aaaaaa; border-radius:4px;"
            "  padding:4px 10px; font-size:13px; min-width:280px; }"
            "QComboBox::drop-down { border:none; width:20px; }"
            "QComboBox QAbstractItemView {"
            "  background:#ffffff; color:#111111;"
            "  selection-background-color:#d0e4ff; }");
        for (const auto& run : runs_) {
            const pa_mip::Report& rep = run.result.report;
            combo_->addItem(QString::fromStdString(run.result.name + "   [" + rep.outcome + "]"));
        }
        outcome_ = new QLabel(central);
        outcome_->setStyleSheet("color:#333333; font-size:12px;");

        // Going through the instances one by one: buttons, a counter, and the
        // arrow keys (or PageUp / PageDown) anywhere in the window.
        auto navButton = [&](const QString& text, const QString& tip) {
            auto* btn = new QPushButton(text, central);
            btn->setToolTip(tip);
            btn->setStyleSheet(
                "QPushButton { background:#fff; border:1px solid #aaa; border-radius:4px;"
                " padding:4px 12px; font-size:13px; }"
                "QPushButton:hover { background:#e8f0ff; }"
                "QPushButton:disabled { color:#aaaaaa; }");
            return btn;
            };
        prev_ = navButton(QString::fromUtf8("◀ Previous"), "Previous instance (Left / PageUp)");
        next_ = navButton(QString::fromUtf8("Next ▶"), "Next instance (Right / PageDown)");
        counter_ = new QLabel(central);
        counter_->setStyleSheet("color:#333333; font-size:12px;");
        counter_->setMinimumWidth(60);
        counter_->setAlignment(Qt::AlignCenter);

        topBar->addWidget(lbl);
        topBar->addWidget(prev_);
        topBar->addWidget(combo_, 1);
        topBar->addWidget(next_);
        topBar->addWidget(counter_);
        topBar->addSpacing(12);
        topBar->addWidget(outcome_);
        vbox->addLayout(topBar);

        auto step = [this](int by) {
            const int idx = combo_->currentIndex() + by;
            if (idx >= 0 && idx < combo_->count()) combo_->setCurrentIndex(idx);
            };
        QObject::connect(prev_, &QPushButton::clicked, [step] { step(-1); });
        QObject::connect(next_, &QPushButton::clicked, [step] { step(1); });
        for (const auto key : { Qt::Key_Left, Qt::Key_PageUp })
            QObject::connect(new QShortcut(QKeySequence(key), this), &QShortcut::activated, [step] { step(-1); });
        for (const auto key : { Qt::Key_Right, Qt::Key_PageDown })
            QObject::connect(new QShortcut(QKeySequence(key), this), &QShortcut::activated, [step] { step(1); });

        auto* splitter = new QSplitter(Qt::Vertical, central);
        greedy_panel_ = makePanel("Greedy  (current port assignment)", splitter);
        mip_panel_ = makePanel("Greedy + MIP", splitter);
        splitter->addWidget(greedy_panel_.container);
        splitter->addWidget(mip_panel_.container);
        splitter->setStretchFactor(0, 1);
        splitter->setStretchFactor(1, 1);
        vbox->addWidget(splitter, 1);

        QObject::connect(combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            [this](int idx) { showRun(idx); });

        if (!runs_.empty()) {
            combo_->setCurrentIndex(0);
            showRun(0);
        }
    }

protected:
    // fitInView needs real widget sizes, which aren't final until the window
    // is shown and laid out: fit both panels once that has happened (each
    // view then fits again by itself on every resize).
    void showEvent(QShowEvent* e) override {
        QMainWindow::showEvent(e);
        QTimer::singleShot(0, this, [this] { fit(greedy_panel_); fit(mip_panel_); });
    }

private:
    struct Panel {
        QWidget*                                            container = nullptr;
        QLabel*                                              info = nullptr;
        ZoomableGraphicsView*                                view = nullptr;
        QGraphicsScene*                                      scene = nullptr;
        std::unordered_map<Node*, QGraphicsPathItem*>        node_items;
        std::unordered_map<Hyperedge*, QGraphicsPathItem*>   edge_items;
    };

    Panel makePanel(const QString& title, QWidget* parent) {
        Panel p;
        p.container = new QWidget(parent);
        auto* v = new QVBoxLayout(p.container);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(4);

        auto* header = new QHBoxLayout;
        auto* titleLbl = new QLabel(title, p.container);
        titleLbl->setStyleSheet("color:#333333; font-size:12px; font-weight:bold;");
        p.info = new QLabel(p.container);
        p.info->setStyleSheet("color:#555555; font-size:11px;");

        auto makeBtn = [&](const QString& label, const QString& tip) {
            auto* btn = new QPushButton(label, p.container);
            btn->setToolTip(tip);
            btn->setFixedWidth(32);
            btn->setStyleSheet(
                "QPushButton { background:#fff; border:1px solid #aaa;"
                " border-radius:3px; font-size:14px; font-weight:bold; }"
                "QPushButton:hover { background:#e8f0ff; }");
            return btn;
            };
        auto* btnZoomIn = makeBtn("+", "Zoom in  (Ctrl+Scroll)");
        auto* btnZoomOut = makeBtn(QString::fromUtf8("−"), "Zoom out (Ctrl+Scroll)");
        auto* btnReset = makeBtn(QString::fromUtf8("⊙"), "Reset zoom / fit to view");

        header->addWidget(titleLbl);
        header->addStretch();
        header->addWidget(p.info);
        header->addSpacing(12);
        header->addWidget(btnZoomOut);
        header->addWidget(btnZoomIn);
        header->addWidget(btnReset);
        v->addLayout(header);

        p.scene = new QGraphicsScene(p.container);
        p.view = new ZoomableGraphicsView(p.container);
        p.view->setScene(p.scene);
        p.view->setStyleSheet("QGraphicsView { border:1px solid #cccccc; background:#ffffff; }");
        v->addWidget(p.view, 1);

        ZoomableGraphicsView* view = p.view;
        QObject::connect(btnZoomIn, &QPushButton::clicked, [view] { view->zoomBy(1.15); });
        QObject::connect(btnZoomOut, &QPushButton::clicked, [view] { view->zoomBy(1.0 / 1.15); });
        QObject::connect(btnReset, &QPushButton::clicked, [view] { view->fitAll(); });
        return p;
    }

    void renderInto(Panel& p, const GraphicalHypergraph& g, const pa_mip::LayoutTerms& t, int crossings, double sec) {
        p.node_items.clear();
        p.edge_items.clear();
        // The real renderer -- same call the interactive app makes.
        HypergraphRenderer::render(g, p.scene, p.node_items, p.edge_items);
        p.info->setText(QString("jogs: %1   overlaps: %2   crossings: %3   asymmetry: %4   objective: %5   layout: %6 s")
            .arg(t.jogs() + t.chain_jogs)
            .arg(t.overlaps)
            .arg(crossings)
            .arg(t.asymmetry, 0, 'f', 2)
            .arg(t.objective, 0, 'f', 2)
            .arg(sec, 0, 'f', 3));
        fit(p);
    }

    void fit(Panel& p) {
        if (p.view) p.view->fitAll();
    }

    void showRun(int idx) {
        if (idx < 0 || idx >= static_cast<int>(runs_.size())) return;
        Run& run = runs_[idx];
        const Result& r = run.result;
        // One graph, two drawings: each is rendered with the graph holding it.
        run.graph.useLayout(run.greedy_layout);
        renderInto(greedy_panel_, run.graph, r.report.greedy, r.greedy_crossings, r.greedy_sec);
        run.graph.useLayout(run.final_layout);
        renderInto(mip_panel_, run.graph, r.finalTerms(), r.mip_crossings, r.mip_sec);
        QString gap = r.report.optimal ? "optimal"
            : (r.report.mip_gap >= 0 ? QString("gap %1%").arg(r.report.mip_gap * 100.0, 0, 'f', 1) : "gap -");
        outcome_->setText(QString("%1   %2 in %3 s (%4)")
            .arg(QString::fromStdString(r.report.outcome))
            .arg(QString::fromStdString(r.report.backend))
            .arg(r.report.solve_seconds, 0, 'f', 3)
            .arg(gap));
        counter_->setText(QString("%1 / %2").arg(idx + 1).arg(static_cast<int>(runs_.size())));
        prev_->setEnabled(idx > 0);
        next_->setEnabled(idx + 1 < static_cast<int>(runs_.size()));
    }

    std::vector<Run> runs_;
    QPushButton* prev_ = nullptr;
    QPushButton* next_ = nullptr;
    QLabel* counter_ = nullptr;
    QComboBox* combo_ = nullptr;
    QLabel* outcome_ = nullptr;
    Panel greedy_panel_;
    Panel mip_panel_;
};

// ============================================================================
// main
// ============================================================================

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setStyle("Fusion");

    Options o;
    try { o = parseOptions(argc, argv); }
    catch (const std::exception& ex) { std::cerr << "ERROR: " << ex.what() << "\n"; return 1; }
    if (o.highs) setGurobiAllowed(false);

    std::cout << "Port assignment — greedy vs greedy + MIP\n";
    std::cout << "Instances:  " << fs::absolute(o.dir)
        << (o.north ? "  (North DAGs)" : o.simple ? "  (simple drawings)" : o.harris ? "  (public Harris matrices)" : "  (CSV benchmark)") << "\n";
    std::cout << "Sifting:    " << (o.gs ? "Global Sifting before each layout" : "none (MH)") << "\n";
    std::cout << "Solver:     " << solverInUse() << "\n";
    std::cout << "CSV output: " << fs::absolute(csvPath(o)) << "\n";

    if (!fs::exists(o.dir)) {
        std::cerr << "ERROR: instance folder not found: " << fs::absolute(o.dir) << "\n";
        return 1;
    }

    const std::vector<Instance> instances = loadInstances(o);
    if (instances.empty()) {
        std::cerr << "No instances found in " << fs::absolute(o.dir) << "\n";
        return 1;
    }

    printTableHeader();
    std::vector<Result> results;
    std::vector<Run> runs;
    for (const auto& inst : instances) {
        try {
            Run run = runInstance(inst, o.gs);
            results.push_back(run.result);
            printRow(run.result);
            runs.push_back(std::move(run));
        }
        catch (const std::exception& ex) {
            std::cerr << "  [SKIP] " << inst.name << ": " << ex.what() << "\n";
        }
    }

    printSummary(results);
    writeCsv(results, o);

    if (!o.gui) return 0;
    if (runs.empty()) {
        std::cerr << "No hypergraphs to display.\n";
        return 0;
    }
    PortViewerWindow viewer(std::move(runs));
    viewer.show();
    return app.exec();
}
