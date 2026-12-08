#pragma once

// ============================================================================
// Test-only hooks of the horizontal order (horizontalOrder.cpp): which MIP
// backend runs, how the models are grouped, which steps of the pipeline run,
// and what the last call did. Mirrors MIPBackendTestHook.h for the
// crossing-minimisation MIP.
//
// Production never calls the setters: by default (kAuto) the MIP picks Gurobi
// when this build has it and a valid license is usable on this machine right
// now, and HiGHS otherwise. These hooks exist so a test or a benchmark can pin
// ONE call to a backend or a pipeline, to measure them separately on the very
// same instance.
//
// Included only by horizontalOrder.cpp / horizontalOrderMIP.cpp (which define
// these) and by test/benchmark code (horizontalOrderResults.cpp,
// horizontalOrderWarmStartResults.cpp, test_horizontal_order.cpp).
// ============================================================================

namespace horizontal_overlapping_internal {

	enum class MIPBackendOverride {
		kAuto,        // default: Gurobi if usable, else HiGHS -- unchanged production behavior
		kForceHighs,  // always use HiGHS for the next orderHyperedges() call, even if Gurobi is usable
		kForceGurobi, // always use Gurobi for the next orderHyperedges() call; its MIP fails
		// if Gurobi wasn't compiled in or isn't licensed on this machine (it does
		// NOT silently fall back to HiGHS -- that would defeat the point of forcing it)
	};

	// Not thread-safe by design: this is a single-threaded benchmarking hook, not
	// a runtime feature toggle. Set it immediately before the one
	// orderHyperedges() call it should apply to; that call takes it and puts
	// kAuto back as it starts (whether or not a MIP ends up running), so it can
	// never leak into a later, unrelated call.
	void setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride mode);

	// Lets test/benchmark code check, up front, whether a forced-Gurobi call is
	// even worth attempting on this machine (compiled in AND currently
	// licensed), so it can report "N/A" instead of a failed solve for a
	// Gurobi column when Gurobi just isn't available here.
	bool isGurobiUsableForHorizontalOrderTesting();

	// ── One model per layer, or one for all of them ──────────────────────────
	//
	// How the bars left for the MIP are solved: kPerLayer solves one model per
	// layer (its blocks stacked), one after another; kSingleModel stacks every
	// layer's blocks into a single block-diagonal model and solves it once.
	// Both reach the same optimum (the blocks are independent). The default
	// is the one measured faster on the benchmarks (horizontalOrderResults.cpp,
	// Part 3), which keeps both so they can be measured again. Unlike the
	// backend override above, this stays set until changed.
	enum class HorizontalOrderScope {
		kPerLayer,
		kSingleModel,
	};

	void setHorizontalOrderScopeForTesting(HorizontalOrderScope scope);
	HorizontalOrderScope horizontalOrderScope();

	// ── Which steps run ───────────────────────────────────────────────────────
	//
	//   kHeuristicThenMip  production: split each layer into the components of
	//                      its preference graph, order each with the heuristic,
	//                      and send to the MIP (warm-started with that order)
	//                      only the components the heuristic cannot prove
	//                      optimal;
	//   kMipOnly           the MIP alone, as before the heuristic existed: one
	//                      block per layer with every bar, warm-started with the
	//                      layer's current order;
	//   kHeuristicOnly     the heuristic without the MIP (what the MIP would
	//                      start from).
	//
	// Stays set until changed.
	enum class HorizontalOrderPipeline {
		kHeuristicThenMip,
		kMipOnly,
		kHeuristicOnly,
	};

	void setHorizontalOrderPipelineForTesting(HorizontalOrderPipeline pipeline);
	HorizontalOrderPipeline horizontalOrderPipeline();

	// ── What the last orderHyperedges() call did ──────────────────────────────
	//
	// Crossings are counted as the model counts them (the cost matrix), summed
	// over the layers of the call.
	struct HorizontalOrderStats {
		int layers = 0;              // layers with at least two bars
		int bars = 0;                // bars on those layers
		int components = 0;          // cyclic components (3+ bars) of the preference graphs
		int largest_component = 0;   // bars in the largest of them
		int proven_by_bound = 0;     // cyclic components the heuristic matched the lower bound on
		int mip_blocks = 0;          // blocks handed to the MIP
		int mip_columns = 0;
		int mip_rows = 0;
		bool mip_ran = false;        // a model was solved
		bool mip_success = false;    // ... and every solve gave a usable solution
		int mip_improved_blocks = 0; // blocks the MIP left with fewer crossings than its start
		long long crossings_before = 0;    // the order the call started from
		long long crossings_heuristic = 0; // the order handed to the MIP (the start, with kMipOnly)
		long long crossings_after = 0;     // the order written back
		double prepare_ms = 0.0;     // cost matrices and components
		double heuristic_ms = 0.0;
		double mip_ms = 0.0;         // building and solving the models
		double total_ms = 0.0;
	};

	const HorizontalOrderStats& lastHorizontalOrderStats();

} // namespace horizontal_overlapping_internal
