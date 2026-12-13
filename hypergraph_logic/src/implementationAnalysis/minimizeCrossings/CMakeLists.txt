add_executable(minimizeCrossingsResults
    minimizeCrossingsResults.cpp
)

# The crossing minimisation as the app builds it: the "hypergraph" library
# (minimizeCrossings, its MIP, GurobiRuntime, with node and hyperedge), which
# brings HiGHS and, on Windows, what GurobiRuntime.cpp needs.
target_link_libraries(minimizeCrossingsResults PRIVATE hypergraph)

# GS_TEST only adds GlobalSifter's no-op constructor to GlobalSifting.h, for
# this tool's own sources: the library is built without it.
target_compile_definitions(minimizeCrossingsResults
    PRIVATE
        INSTANCES_DIR="${CMAKE_SOURCE_DIR}/hypergraph_logic/src/implementationAnalysis/minimizeCrossings/AllInstances"
        GS_TEST
)
