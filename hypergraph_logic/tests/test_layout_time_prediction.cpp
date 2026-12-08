#include "LayoutTimePrediction.h"
#include "GraphicalHypergraph.h"
#include "GurobiRuntime.h"
#include <gtest/gtest.h>
#include <string>
#include <vector>

// ============================================================================
// predictedFullLayoutSeconds: the estimate the UI uses to decide whether an
// edit with the full solve budget runs behind the progress dialog.
// ============================================================================

namespace hypergraph_logic {
    namespace layout_time_prediction_tests {

        // Back to what the process had, whatever a test turned off.
        struct AllowGurobiAgain {
            ~AllowGurobiAgain() { setGurobiAllowed(true); }
        };

        // rows x width boxes, each joined to two boxes of the row below.
        void buildMesh(GraphicalHypergraph& g, int rows, int width) {
            std::vector<NodePtr> above;
            for (int i = 0; i < width; ++i) above.push_back(g.createNode("r0_" + std::to_string(i), 0, i, nullptr));
            for (int r = 1; r < rows; ++r) {
                std::vector<NodePtr> row;
                for (int i = 0; i < width; ++i)
                    row.push_back(g.createNode("r" + std::to_string(r) + "_" + std::to_string(i), r, i, above[i]));
                for (int i = 0; i < width; ++i)
                    g.addConnection(above[i], row[(i + 1) % width]);
                above = row;
            }
        }

        TEST(LayoutTimePrediction, EmptyGraphIsInstant) {
            GraphicalHypergraph g("empty");
            EXPECT_EQ(predictedFullLayoutSeconds(g), 0.0);
        }

        TEST(LayoutTimePrediction, SmallGraphIsFastWithEitherSolver) {
            AllowGurobiAgain restore;
            GraphicalHypergraph g("chain");
            NodePtr a = g.createNode("a", 0, 0, nullptr);
            NodePtr b = g.createNode("b", 1, 0, a);
            g.createNode("c", 2, 0, b);
            for (bool gurobi : { true, false }) {
                setGurobiAllowed(gurobi);
                EXPECT_LT(predictedFullLayoutSeconds(g), 0.05) << "gurobi allowed: " << gurobi;
            }
        }

        TEST(LayoutTimePrediction, HighsReachesTheTimeLimitOnALargeGraph) {
            AllowGurobiAgain restore;
            setGurobiAllowed(false);
            GraphicalHypergraph g("mesh");
            buildMesh(g, 12, 6);
            const double s = predictedFullLayoutSeconds(g);
            EXPECT_GE(s, 0.5);
            // Never beyond the MIP's limit plus the rest of the layout.
            EXPECT_LE(s, SolveBudget::full().port_assignment_seconds
                + 0.00025 * static_cast<double>(g.getAllNodes().size()) + 1e-9);
        }

        TEST(LayoutTimePrediction, GrowsWithTheLines) {
            AllowGurobiAgain restore;
            for (bool gurobi : { true, false }) {
                setGurobiAllowed(gurobi);
                GraphicalHypergraph small("small"), large("large");
                buildMesh(small, 4, 3);
                buildMesh(large, 8, 5);
                EXPECT_LE(predictedFullLayoutSeconds(small), predictedFullLayoutSeconds(large))
                    << "gurobi allowed: " << gurobi;
            }
        }

    } // namespace layout_time_prediction_tests
} // namespace hypergraph_logic
