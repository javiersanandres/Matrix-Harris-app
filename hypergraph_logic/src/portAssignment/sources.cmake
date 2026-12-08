# ============================================================================
# The source files of the port assignment, for every target that compiles
# the layout itself (the library and the analysis tools). Include this file,
# then add ${PORT_ASSIGNMENT_SOURCES} to the target's sources.
# ============================================================================

set(PORT_ASSIGNMENT_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/../portAssignment.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gapPorts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/chains.cpp
    ${CMAKE_CURRENT_LIST_DIR}/postprocessing.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../portAssignmentMIP.cpp
)
