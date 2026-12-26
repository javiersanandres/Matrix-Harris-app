# ============================================================================
# Unit Tests for app layer
# ============================================================================

add_executable(app_logic_tests
    test_editors.cpp
    test_project.cpp
    test_uncertain_connections.cpp
    test_equivalence_lines.cpp
    test_history.cpp
    test_gurobi_notice.cpp
    test_first_run.cpp
    test_options_help.cpp
    test_copy_paste.cpp
    test_app_icon.cpp
    test_app_defaults.cpp
    test_layout_preview.cpp
    test_project_history_window.cpp
    test_fuse_dialog.cpp
    test_translation.cpp
    test_diagram_view.cpp
    test_progress_dialog.cpp
    test_robustness.cpp
    test_export.cpp
    test_shown_names.cpp
    test_window_details.cpp
    test_update_flow.cpp
)

target_include_directories(app_logic_tests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../editors/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../ui/include
)

target_link_libraries(app_logic_tests
    PRIVATE
        editors
        ui_lib
        GTest::gtest
        GTest::gtest_main
)

# The English translation, checked for untranslated texts.
target_compile_definitions(app_logic_tests PRIVATE
    TRANSLATIONS_TS="${CMAKE_CURRENT_SOURCE_DIR}/../translations/matrix_harris_en.ts")

# Discover and register all tests
include(GoogleTest)
gtest_discover_tests(app_logic_tests
    DISCOVERY_MODE PRE_TEST
)