#pragma once

#include <functional>
#include <string>
#include <vector>

namespace hypergraph_logic {

	// ============================================================================
	// Gurobi, found at run time
	//
	// Gurobi is not linked into this program: its library is looked for when
	// first needed, whatever version is installed (9.0 or later), and used
	// through its C API. So the program builds without the Gurobi SDK, starts
	// on machines without Gurobi, and keeps working when Gurobi is upgraded to
	// a new major version (gurobi130.dll, gurobi140.dll, ...).
	//
	// The library searched for is gurobi<version>.dll on Windows, and
	// libgurobi<version>.so (.dylib on macOS) elsewhere: first in
	// GUROBI_HOME's bin (lib) folder, which the Gurobi installer sets, and then
	// in the folders of the PATH (LD_LIBRARY_PATH / DYLD_LIBRARY_PATH). The
	// newest version found wins. Only absolute folders count (a relative one
	// would make the current folder a place to look), and a library is loaded
	// only if nobody else could have put it there: anyone able to write to a
	// folder of the search path could otherwise put a library there that this
	// program would run. On Windows it must carry a valid signature of Gurobi
	// Optimization. On Linux and macOS it and its folder must belong to root or
	// to this user, with no write access for anyone else, and so must every
	// folder above (or be a root-owned sticky one, such as /tmp); on macOS it
	// must also be signed with Gurobi Optimization's Developer ID.
	// ============================================================================

	// What Gurobi this process can use. HiGHS is always there as the fallback,
	// so none of these is an error: they only say whether the faster solver is
	// in play.
	enum class GurobiStatus {
		NotInstalled, // no usable Gurobi library on this machine
		NoLicense,    // Gurobi is installed, but it found no valid license
		Ready,        // Gurobi is installed and licensed
	};

	// Checked once and cached for the life of the process (thread-safe): the
	// license check can mean a round trip to a license server. Installing
	// Gurobi or a license therefore takes effect on the next start.
	GurobiStatus gurobiStatus();

	// The version of the Gurobi library in use ("13.0.1"), or empty when none
	// was found.
	std::string gurobiVersion();

	// ── Turning Gurobi off ───────────────────────────────────────────────────
	//
	// setGurobiAllowed(false) makes every solve in this process use HiGHS from
	// then on, even with Gurobi Ready (the benchmarks' --highs, to compare the
	// solvers on the same instances); true allows it again. gurobiStatus()
	// still reports what is installed. gurobiInUse() is what the solvers ask:
	// Gurobi is allowed and Ready.
	void setGurobiAllowed(bool allowed);
	bool gurobiInUse();

	// One constraint lower <= sum(value[k] * x[index[k]]) <= upper. The arrays
	// belong to the caller and must outlive the solve.
	struct GurobiRow {
		const int* index;
		const double* value;
		int size;
		double lower;
		double upper;
	};

	// A mixed-integer program to minimize, in the shape both MIP backends
	// build. Bounds at or beyond +-1e30 (HiGHS' infinity) mean "unbounded".
	struct GurobiMip {
		std::vector<double> lower, upper, cost;
		std::vector<char> binary;  // per column: binary (true) or continuous
		std::vector<double> start; // warm start, one value per column (or empty)
		std::vector<GurobiRow> rows;
		double time_limit = -1.0;  // seconds; negative: no limit
		// Polled during the search; returning true stops it, keeping the best
		// solution found so far.
		std::function<bool()> should_stop;
	};

	struct GurobiSolution {
		bool success = false;  // a feasible solution was found (optimal or not)
		std::vector<double> x; // one value per column
		double objective = 0.0;
		// No solution, but nothing went wrong: Gurobi ran and its time limit came
		// first. Another solver given the same budget would not do better, so
		// callers do not retry with one (any other failure, they may).
		bool out_of_time = false;
	};

	// Solves `mip` with Gurobi. Fails (success == false) when Gurobi is not in
	// use (see gurobiInUse), runs out of time with no solution (out_of_time) or
	// anything goes wrong on its side; never throws.
	GurobiSolution solveMipWithGurobi(const GurobiMip& mip);

} // namespace hypergraph_logic
