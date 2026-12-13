# Set CMAKE_PREFIX_PATH to help find Qt6
# Append to existing path rather than replacing it
list(APPEND CMAKE_PREFIX_PATH "C:/Qt/6.11.2/msvc2022_64")
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

# Both tools run Brandes-Koepf (horizontalCoordinates.cpp, in the
# "graphical_hypergraph" library) on graphs they build by hand, and give it
# each node's layer and width themselves (see G2 in BrandesKopf.h). GS_TEST
# only adds GlobalSifter's no-op constructor to GlobalSifting.h, for the
# tools' own sources: the libraries are built without it.

# Horizontal Coordinates Visualization
add_executable(horizontalCoordinatesVisualization
    horizontalCoordinatesVisualization.cpp
)

target_compile_definitions(horizontalCoordinatesVisualization PRIVATE GS_TEST)

# Add MSVC-specific compiler flag for __cplusplus macro
if(MSVC)
    target_compile_options(horizontalCoordinatesVisualization PRIVATE /Zc:__cplusplus)
endif()

set_target_properties(horizontalCoordinatesVisualization PROPERTIES
    AUTOMOC ON
)

target_link_libraries(horizontalCoordinatesVisualization
    PRIVATE
        graphical_hypergraph
        Qt6::Core
        Qt6::Widgets
)

# Crossing Minimization + Horizontal Coordinates Visualization
add_executable(minCrossHorizCoord
    minCrossHorizCoord.cpp
)

target_compile_definitions(minCrossHorizCoord
    PRIVATE
        GS_TEST
        INSTANCES_DIR="${CMAKE_SOURCE_DIR}/hypergraph_logic/src/implementationAnalysis/minimizeCrossings/AllInstances"
)

if(MSVC)
    target_compile_options(minCrossHorizCoord PRIVATE /Zc:__cplusplus)
endif()

set_target_properties(minCrossHorizCoord PROPERTIES
    AUTOMOC ON
)

target_link_libraries(minCrossHorizCoord
    PRIVATE
        graphical_hypergraph
        Qt6::Core
        Qt6::Widgets
)
