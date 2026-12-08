# ============================================================================
# JSON (nlohmann) - header-only, fetched from official release tarball
# ============================================================================
include(FetchContent)

FetchContent_Declare(
    json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
)
FetchContent_MakeAvailable(json)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../portAssignment/sources.cmake) # PORT_ASSIGNMENT_SOURCES

# The layout's sources both tools below compile.
set(HORIZONTAL_ORDER_LAYOUT_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../../horizontalOrder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../horizontalOrderMIP.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../GurobiRuntime.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../horizontalCoordinates.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../minimizeCrossings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Node.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Hyperedge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Hypergraph.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../HypergraphEquivalences.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../GraphicalHypergraph.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../GraphicalHypergraphBlocks.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../GraphicalHypergraphPersistence.cpp
    ${PORT_ASSIGNMENT_SOURCES}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../MipBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Text.cpp
)

# horizontalOrderResults: the MIP alone (stress, brute force, model scope).
# horizontalOrderWarmStartResults: the heuristic warm start against the MIP
# alone, with both backends (see the source's header).
foreach(tool horizontalOrderResults horizontalOrderWarmStartResults)
    add_executable(${tool}
        ${tool}.cpp
        ${HORIZONTAL_ORDER_LAYOUT_SOURCES}
    )

    target_include_directories(${tool}
        PRIVATE
            ${CMAKE_SOURCE_DIR}/hypergraph_logic/include
            ${CMAKE_CURRENT_SOURCE_DIR}/..   # BenchmarkInstances.h
    )

    # The benchmarks' instances (see BenchmarkInstances.h).
    target_compile_definitions(${tool}
        PRIVATE
            BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../benchmarkAnalysis/benchmark"
            NORTH_BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../benchmarkAnalysis/north"
            SIMPLE_BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../portAssignment/simple"
            HARRIS_BENCHMARK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../portAssignment/harris"
    )

    # HiGHS -- the highs::highs target already exists at this point in the build
    # (fetched once, near the top level, by the same FetchContent block the
    # "hypergraph" and "graphical_hypergraph" libraries link against), so this is
    # just linking to it, not fetching it again. Always linked: it's the always-
    # available fallback backend for horizontalOrderMIP.cpp's MIP, and the
    # HiGHS benchmark columns always exercise it.
    target_link_libraries(${tool}
        PUBLIC
            nlohmann_json::nlohmann_json
        PRIVATE
            highs::highs
    )

    # Gurobi needs nothing here: GurobiRuntime.cpp loads whatever version is
    # installed at run time, so the Gurobi columns work wherever Gurobi is
    # installed and licensed.
    target_link_libraries(${tool} PRIVATE ${CMAKE_DL_LIBS})

    if(MSVC)
        target_compile_options(${tool} PRIVATE
            $<IF:$<CONFIG:Debug>,/MDd,/MD>
        )
    else()
        target_compile_options(${tool} PRIVATE -O2)
    endif()
endforeach()
