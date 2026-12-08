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
set(HYPERGRAPH_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(BENCHMARK_ANALYSIS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../benchmarkAnalysis")
include(${HYPERGRAPH_SRC_DIR}/portAssignment/sources.cmake) # PORT_ASSIGNMENT_SOURCES

add_executable(portAssignmentResults
    portAssignmentResults.cpp
    ${HYPERGRAPH_SRC_DIR}/minimizeCrossings.cpp
    ${HYPERGRAPH_SRC_DIR}/minimizeCrossingsMIP.cpp
    ${HYPERGRAPH_SRC_DIR}/GurobiRuntime.cpp
    ${HYPERGRAPH_SRC_DIR}/MipBackend.cpp
    ${HYPERGRAPH_SRC_DIR}/horizontalCoordinates.cpp
    ${HYPERGRAPH_SRC_DIR}/horizontalOrder.cpp
    ${HYPERGRAPH_SRC_DIR}/horizontalOrderMIP.cpp
    ${PORT_ASSIGNMENT_SOURCES}
    ${HYPERGRAPH_SRC_DIR}/Node.cpp
    ${HYPERGRAPH_SRC_DIR}/Hyperedge.cpp
    ${HYPERGRAPH_SRC_DIR}/Hypergraph.cpp
    ${HYPERGRAPH_SRC_DIR}/HypergraphEquivalences.cpp
    ${HYPERGRAPH_SRC_DIR}/GraphicalHypergraph.cpp
    ${HYPERGRAPH_SRC_DIR}/GraphicalHypergraphBlocks.cpp
    ${HYPERGRAPH_SRC_DIR}/GraphicalHypergraphPersistence.cpp
    ${HYPERGRAPH_SRC_DIR}/JointGraphicalHypergraph.cpp
    ${HYPERGRAPH_SRC_DIR}/Text.cpp
    ${UI_DIR}/src/HypergraphRenderer.cpp
    ${UI_DIR}/src/NodeVisuals.cpp
)

target_include_directories(portAssignmentResults
    PRIVATE
        ${CMAKE_SOURCE_DIR}/hypergraph_logic/include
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
        nlohmann_json::nlohmann_json
        ${PORT_ANALYSIS_QT_WIDGETS_TARGET}
        highs::highs
        ${CMAKE_DL_LIBS}
)

if(MSVC)
    target_compile_options(portAssignmentResults PRIVATE
        $<IF:$<CONFIG:Debug>,/MDd,/MD>
    )
else()
    target_compile_options(portAssignmentResults PRIVATE -O2)
endif()
