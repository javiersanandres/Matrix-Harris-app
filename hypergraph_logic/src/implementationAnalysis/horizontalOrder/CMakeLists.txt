# horizontalOrderResults: the MIP alone (stress, brute force, model scope).
# horizontalOrderWarmStartResults: the heuristic warm start against the MIP
# alone, with both backends (see the source's header).
#
# Both link the layout as the app builds it: the "graphical_hypergraph"
# library (with "hypergraph" under it), which brings nlohmann_json, HiGHS (the
# always-available backend the HiGHS columns exercise) and what
# GurobiRuntime.cpp needs to load Gurobi at run time, if it is installed.
foreach(tool horizontalOrderResults horizontalOrderWarmStartResults)
    add_executable(${tool}
        ${tool}.cpp
    )

    target_include_directories(${tool}
        PRIVATE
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

    # HiGHS also directly: the tools include MipBackend.h, which includes
    # Highs.h, and the libraries keep HiGHS to themselves (PRIVATE).
    target_link_libraries(${tool} PRIVATE graphical_hypergraph highs::highs)
endforeach()
