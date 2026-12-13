# ============================================================================
# Node library
# ============================================================================
add_library(node)

target_sources(node
    PRIVATE
        Node.cpp
        Text.cpp
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/../include
        FILES ../include/Node.h ../include/Text.h)

target_include_directories(node
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
        $<INSTALL_INTERFACE:include>
)

# ============================================================================
# Hyperedge library
# ============================================================================
add_library(hyperedge)

target_sources(hyperedge
    PRIVATE
        Hyperedge.cpp
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/../include
        FILES ../include/Hyperedge.h)

target_include_directories(hyperedge
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(hyperedge
    PUBLIC node
)

# ============================================================================
# HiGHS (MIT licensed MIP/LP solver) - header+source fetched, used privately
# by GlobalSiftingMIP.cpp for the exact crossing-minimization MIP. Kept
# separate from the Gurobi setup below: that one is an optional, license-
# gated dependency for horizontalOrderMIP.cpp; this one is always available and
# free, so minimizeCrossingsMIP() never needs a license to build or run.
# ============================================================================
include(FetchContent)

FetchContent_Declare(
    highs
    GIT_REPOSITORY https://github.com/ERGO-Code/HiGHS.git
    GIT_TAG        v1.16.1  # chosen by timing 1.7.2 to 1.16.1 on the benchmarks;
                            # 1.10 or later needed (see the time limit below)
)

# FAST_BUILD skips HiGHS' own docs/tests/extra binaries so this doesn't slow
# down your configure step. Belt-and-suspenders: also shield HiGHS from
# picking up this project's BUILD_TESTING=ON (used below for
# graphical_hypergraph) so it doesn't try to build its own test suite too.
set(FAST_BUILD ON CACHE BOOL "" FORCE)
# No zlib: HiGHS only uses it to read compressed (.gz) model files, which this
# project never does, and any zlib it found on the build machine (e.g.
# Strawberry Perl's, whose libz.a is the import library of zlib1__.dll) would
# make the app need that DLL on every user's computer.
set(ZLIB OFF CACHE BOOL "" FORCE)
# No shared "extras" library (HiGHS 1.11+): it would be one more DLL to ship.
set(BUILD_SHARED_EXTRAS_LIB OFF CACHE BOOL "" FORCE)
set(_saved_build_testing ${BUILD_TESTING})
set(BUILD_TESTING OFF)
FetchContent_MakeAvailable(highs)
set(BUILD_TESTING ${_saved_build_testing})

# HiGHS 1.10 or later: up to 1.9 each LP of a MIP got "time_limit = MIP
# limit - time used", which, once negative, the option refused -- leaving the
# LP with no limit at all (a 1 s solve of a layer of 120 bars ran for minutes).
# test_horizontal_order's Pipeline.HighsKeepsItsTimeLimitOnAHugeLayer guards it.

# ============================================================================
# Hypergraph library
# ============================================================================
add_library(hypergraph)

target_sources(hypergraph
    PRIVATE
        Hypergraph.cpp
        HypergraphEquivalences.cpp
        minimizeCrossings.cpp
        minimizeCrossingsMIP.cpp
        GurobiRuntime.cpp
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/../include
        FILES ../include/Hypergraph.h ../include/GurobiRuntime.h)

target_include_directories(hypergraph
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(hypergraph
    PUBLIC node hyperedge
    PRIVATE highs::highs
)


# Gurobi is not linked: GurobiRuntime.cpp finds whatever version is installed
# at run time and loads it (see GurobiRuntime.h), so building needs no Gurobi
# SDK and the program runs, and falls back to HiGHS, without Gurobi. Loading
# it needs the platform's dynamic-loading library (none on Windows). Checking
# the library's signature before loading it needs WinTrust and Crypt32 on
# Windows, and the Security and CoreFoundation frameworks on macOS.
target_link_libraries(hypergraph PRIVATE ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(hypergraph PRIVATE wintrust crypt32)
elseif(APPLE)
    target_link_libraries(hypergraph PRIVATE "-framework Security" "-framework CoreFoundation")
endif()


# ============================================================================
# JSON (nlohmann) - header-only, fetched from official release tarball
# ============================================================================
FetchContent_Declare(
    json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
)
FetchContent_MakeAvailable(json)

# ============================================================================
# graphical hypergraph library
# ============================================================================
add_library(graphical_hypergraph)

# portAssignment.cpp, the files of portAssignment/ and portAssignmentMIP.cpp.
include(${CMAKE_CURRENT_SOURCE_DIR}/portAssignment/sources.cmake)

target_sources(graphical_hypergraph
    PRIVATE
        horizontalCoordinates.cpp
        ${PORT_ASSIGNMENT_SOURCES}
        MipBackend.cpp
        GraphicalHypergraph.cpp
        GraphicalHypergraphBlocks.cpp
        GraphicalHypergraphPersistence.cpp
        JointGraphicalHypergraph.cpp
        LayoutTimePrediction.cpp
        horizontalOrder.cpp
        horizontalOrderMIP.cpp
    PUBLIC
        FILE_SET HEADERS
        BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/../include
        FILES ../include/GraphicalHypergraph.h ../include/LayoutTimePrediction.h)

target_include_directories(graphical_hypergraph
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
)

target_link_libraries(graphical_hypergraph
    PUBLIC
        hypergraph
        nlohmann_json::nlohmann_json
    PRIVATE
        highs::highs
)


# Keep the analysis separate from the core libraries.
add_subdirectory(implementationAnalysis/minimizeCrossings)
add_subdirectory(implementationAnalysis/horizontalCoordinates)
add_subdirectory(implementationAnalysis/horizontalOrder)
add_subdirectory(implementationAnalysis/benchmarkAnalysis)
add_subdirectory(implementationAnalysis/portAssignment)