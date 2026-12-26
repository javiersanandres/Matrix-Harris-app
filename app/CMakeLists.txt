# ============================================================================
# app — application layer
#
# Contains three sub-libraries:
#   editors/        — HypergraphEditor, JointHypergraphEditor, Project
#   graphical_engine/ — HypergraphRenderer (layout -> QGraphicsScene)
#   ui/             — Qt MainWindow and all Qt widgets (added later)
# ============================================================================

add_subdirectory(editors/src)
add_subdirectory(ui/src)
add_subdirectory(tools)


# ── Main executable ───────────────────────────────────────────────────────────
add_executable(TallerMatrixHarris main.cpp)
target_link_libraries(TallerMatrixHarris PRIVATE ui_lib)
set_target_properties(TallerMatrixHarris PROPERTIES
    WIN32_EXECUTABLE TRUE
    AUTOMOC ON
)
# The version is only written in the root CMakeLists.txt (project VERSION):
# the app reads it from here, so "Acerca de" and the installer always agree.
target_compile_definitions(TallerMatrixHarris PRIVATE APP_VERSION="${PROJECT_VERSION}")

# ── Updates (WinSparkle) ──────────────────────────────────────────────────────
# WinSparkle's code without its windows, built with the app (see
# third_party/winsparkle/README.md). Only the executable uses it (see
# Updates.h): the UI library, which has the update windows, and its tests never
# load its DLL, which is copied next to the executable.
add_subdirectory(../third_party/winsparkle third_party/winsparkle)
target_sources(TallerMatrixHarris PRIVATE Updates.cpp Updates.h)
target_link_libraries(TallerMatrixHarris PRIVATE WinSparkle)
add_custom_command(TARGET TallerMatrixHarris POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinSparkle>" "$<TARGET_FILE_DIR:TallerMatrixHarris>"
    COMMENT "Copying WinSparkle.dll next to the executable"
)

# The executable's icon (Explorer, taskbar): ui/resources/app/app.ico, the
# same file the windows take theirs from (":/app/app.ico").
if(WIN32)
    target_sources(TallerMatrixHarris PRIVATE app.rc)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()