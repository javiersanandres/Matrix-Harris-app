# ============================================================================
# portAssignment — CMakeLists.txt
#
#   portAssignmentResults — greedy port assignment vs greedy + MIP on the
#                           benchmarks of benchmarkAnalysis (CSV and North
#                           DAGs), then the Qt viewer showing both drawings
#                           of every instance (HypergraphRenderer).
# ============================================================================

# ── Qt Widgets (the viewer) ───────────────────────────────────────────────
# Same lookup as benchmarkAnalysis: Qt6, falling back to Qt5.
find_package(Qt6 QUIET COMPONENTS Widgets)
if (Qt6_FOUND)
    set(PORT_ANALYSIS_QT_WIDGETS_TARGET Qt6::Widgets)
else()
    find_package(Qt5 REQUIRED COMPONENTS Widgets)
    set(PORT_ANALYSIS_QT_WIDGETS_TARGET Qt5::Widgets)
endif()

set(UI_DIR "${CMAKE_SOURCE_DIR}/app/ui")
set(BENCHMARK_ANALYSIS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../benchmarkAnalysis")

# Its own source and the viewer's, linked to the layout as the app builds it
# (the "graphical_hypergraph" library, with "hypergraph" under it, which
# brings nlohmann_json, HiGHS and what GurobiRuntime.cpp needs).
add_executable(portAssignmentResults
    portAssignmentResults.cpp
    ${UI_DIR}/src/HypergraphRenderer.cpp
    ${UI_DIR}/src/NodeVisuals.cpp
)

target_include_directories(portAssignmentResults
    PRIVATE
        ${UI_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/..   # BenchmarkInstances.h
)

target_compile_definitions(portAssignmentResults
    PRIVATE
        BENCHMARK_DIR="${BENCHMARK_ANALYSIS_DIR}/benchmark"
        NORTH_BENCHMARK_DIR="${BENCHMARK_ANALYSIS_DIR}/north"
        SIMPLE_BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/simple"
        HARRIS_BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/harris"
)

target_link_libraries(portAssignmentResults
    PRIVATE
        graphical_hypergraph
        ${PORT_ANALYSIS_QT_WIDGETS_TARGET}
)
