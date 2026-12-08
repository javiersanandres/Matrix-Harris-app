#include "LayoutTimePrediction.h"

#include "GraphicalHypergraph.h"
#include "GurobiRuntime.h"
#include "LayoutTypes.h"

#include <algorithm>
#include <cmath>

namespace hypergraph_logic {

	namespace {
		// ms = k * ends^a * segments^b (see LayoutTimePrediction.h). Least squares
		// on the logarithms of the edits that stayed under 0.9 s, then raised to
		// the 75th percentile of what was left (so k is the cautious one).
		struct PowerLaw {
			double k, a, b;
		};
		constexpr PowerLaw kGurobi{ 0.986, 0.676, 0.558 };
		constexpr PowerLaw kHighs{ 0.0263, 2.381, 0.196 };

		// The MIP stops at the budget's limit; the rest of the layout adds about
		// a quarter of a millisecond per box or dummy.
		constexpr double kMsPerNodeBeyondTheLimit = 0.25;
	}

	double predictedFullLayoutSeconds(const GraphicalHypergraph& g) {
		double ends = 0.0, segments = 0.0;
		for (const auto& e : g.getAllHyperedges()) {
			segments += 1.0;
			if (!e->isSegment())
				ends += static_cast<double>(e->getSources().size() + e->getTargets().size());
		}
		if (segments == 0.0) return 0.0;

		const PowerLaw& law = gurobiInUse() ? kGurobi : kHighs;
		const double ms = law.k * std::pow(std::max(ends, 1.0), law.a) * std::pow(segments, law.b);
		const double limit_ms = 1000.0 * SolveBudget::full().port_assignment_seconds
			+ kMsPerNodeBeyondTheLimit * static_cast<double>(g.getAllNodes().size());
		return std::min(ms, limit_ms) / 1000.0;
	}

} // namespace hypergraph_logic
