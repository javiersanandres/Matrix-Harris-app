# ============================================================================
# Unit Tests
# ============================================================================

add_executable(hypergraph_logic_tests
    test_node.cpp
    test_hyperedge.cpp
    test_connection_management.cpp
    test_hypergraph_internals.cpp 
    test_reproducibility.cpp
    test_minimize_crossings.cpp 
    test_minimize_crossings_hypergraph.cpp 
    test_horizontal_coordinates.cpp
    test_port_assignment.cpp
    test_port_assignment_mip.cpp
    test_port_assignment_rules.cpp
    test_horizontal_order.cpp
    test_graphicalhypergraph_persistence.cpp
    test_graphicalhypergraph.cpp
    test_jointgraphicalhypergraph.cpp
    test_operation_feasibility.cpp
    test_highs_outcome.cpp
    test_gurobi_runtime.cpp
    test_layout_time_prediction.cpp
    test_relocation_sifting.cpp
    test_line_style.cpp
    test_joint_diagrams.cpp
    test_graph_blocks.cpp
    test_copy_paste.cpp
    test_equivalences.cpp
    test_layout_settings.cpp
    test_edit_consistency.cpp
)

target_include_directories(hypergraph_logic_tests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../include
        ${CMAKE_CURRENT_SOURCE_DIR}/../src  # portAssignment/PortAssignmentInternal.h (test_port_assignment_rules.cpp)
)

target_link_libraries(hypergraph_logic_tests
    PRIVATE
        hypergraph_logic
        GTest::gtest
        GTest::gtest_main
        highs::highs  # test_highs_outcome.cpp checks the shared HiGHS outcome rule directly
)

# Header-only test access, for the tests' own sources (the libraries are built
# without them): GS_TEST adds GlobalSifter's no-op constructor, JGH_TEST makes
# TestableJoint a friend of JointGraphicalHypergraph.
target_compile_definitions(hypergraph_logic_tests PRIVATE GS_TEST JGH_TEST
    TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

# Discover and register all tests
include(GoogleTest)
gtest_discover_tests(hypergraph_logic_tests
    DISCOVERY_MODE PRE_TEST
)