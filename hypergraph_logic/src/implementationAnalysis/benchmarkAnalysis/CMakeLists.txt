# ============================================================================
# benchmarkAnalysis — CMakeLists.txt
#
# Two benchmark executables share the same libraries, renderer and
# dependencies:
#
#   fullPipelineResults        — the CSV benchmark in ./benchmark
#   northDagsPipelineResults   — the public North DAGs suite (GraphML)
#
# Both run the console benchmark first and then open the Qt viewer showing
# the MH and MH+GS layouts of every instance (HypergraphRenderer).
# ============================================================================

# ── Qt Widgets ────────────────────────────────────────────────────────────
# Needed by the post-run viewer (HypergraphRenderer is Qt Widgets code).
# Prefer Qt6, fall back to Qt5 — if your project already pins one version
# elsewhere, reuse that find_package call and target name instead.
find_package(Qt6 QUIET COMPONENTS Widgets)
if (Qt6_FOUND)
    set(BENCHMARK_QT_WIDGETS_TARGET Qt6::Widgets)
else()
    find_package(Qt5 REQUIRED COMPONENTS Widgets)
    set(BENCHMARK_QT_WIDGETS_TARGET Qt5::Widgets)
endif()

# ── app/ui location ──────────────────────────────────────────────────────
# The viewer's sources, from app/ui (HypergraphRenderer.h, NodeVisuals.h).
set(UI_DIR "${CMAKE_SOURCE_DIR}/app/ui")
set(UI_INCLUDE_DIR "${UI_DIR}/include")

# ── add_benchmark_executable(<name> <main .cpp>) ─────────────────────────
# Creates one benchmark executable: its own source and the viewer's, linked
# to the layout as the app builds it (the "graphical_hypergraph" library,
# with "hypergraph" under it, which brings nlohmann_json, HiGHS and what
# GurobiRuntime.cpp needs). Dataset locations are added per target below
# with target_compile_definitions.
#
# No AUTOMOC/AUTORCC: the viewer classes don't declare Q_OBJECT and only use
# lambda-based QObject::connect. If you add a Q_OBJECT class, set
#   set_target_properties(<name> PROPERTIES AUTOMOC ON)
function(add_benchmark_executable name main_source)
    add_executable(${name}
        ${main_source}
        ${UI_DIR}/src/HypergraphRenderer.cpp
        ${UI_DIR}/src/NodeVisuals.cpp
    )

    target_include_directories(${name}
        PRIVATE
            ${UI_INCLUDE_DIR}
    )

    target_link_libraries(${name}
        PRIVATE
            graphical_hypergraph
            ${BENCHMARK_QT_WIDGETS_TARGET}
    )
endfunction()

# ============================================================================
# fullPipelineResults — CSV benchmark
# ============================================================================

add_benchmark_executable(fullPipelineResults fullPipelineResults.cpp)

# Default: <this folder>/benchmark. Override with -DBENCHMARK_DIR=<path>.
if(NOT DEFINED BENCHMARK_DIR)
    set(BENCHMARK_DIR "${CMAKE_SOURCE_DIR}/hypergraph_logic/src/implementationAnalysis/benchmarkAnalysis/benchmark")
endif()

target_compile_definitions(fullPipelineResults
    PRIVATE
        BENCHMARK_DIR="${BENCHMARK_DIR}"
)

# ============================================================================
# northDagsPipelineResults — North DAGs (GraphML, graphdrawing.org)
# ============================================================================

add_benchmark_executable(northDagsPipelineResults northDagsPipelineResults.cpp)

# Default: <this folder>/north — extract the North DAGs GraphML archive there.
# Override with -DNORTH_BENCHMARK_DIR=<path>, or pass the folder as argv[1].
if(NOT DEFINED NORTH_BENCHMARK_DIR)
    set(NORTH_BENCHMARK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/north")
endif()

target_compile_definitions(northDagsPipelineResults
    PRIVATE
        NORTH_BENCHMARK_DIR="${NORTH_BENCHMARK_DIR}"
)

if(NOT EXISTS "${NORTH_BENCHMARK_DIR}")
    message(STATUS
        "northDagsPipelineResults: dataset folder not found at ${NORTH_BENCHMARK_DIR}. "
        "Download the North DAGs (GraphML) from http://www.graphdrawing.org/data.html "
        "and extract them there, or pass the folder as the first program argument.")
endif()
