#pragma once

namespace hypergraph_logic {

	class GraphicalHypergraph;

	// ============================================================================
	// How long a redraw with the full solve budget will take
	//
	// predictedFullLayoutSeconds(g): the seconds an edit of g with the full
	// budget (SolveBudget::full(): moving a box, adding an equivalence, moving a
	// block) is expected to take, its layout included. A cautious figure: about
	// three edits in four finish sooner. The UI uses it to decide, before the
	// edit starts, whether to show the progress dialog.
	//
	// Almost all of that time is the port-assignment MIP, which grows with the
	// lines rather than with the boxes, and stops at the budget's time limit.
	// So the estimate is a power law in two counts of the lines,
	//
	//   ms = k * ends^a * segments^b,  at most the MIP's limit plus a little
	//
	// (ends: the sources and targets of every connection; segments: every
	// hyperedge, dummy segments included), with one set of constants per
	// solver: Gurobi when it is in use (gurobiInUse), HiGHS otherwise, which
	// is far slower and reaches the limit from about 50 segments.
	//
	// Fitted on 5,700 timed edits (relocations in and across layers, new
	// equivalences, block moves, full layouts) of 112 graphs from 4 to 378
	// boxes, the Harris and benchmark examples among them, with each solver.
	// Shown above 0.5 s, the dialog then appears for all but 5 (Gurobi) and 2
	// (HiGHS) of the edits that took a second or more.
	// ============================================================================
	double predictedFullLayoutSeconds(const GraphicalHypergraph& g);

} // namespace hypergraph_logic
