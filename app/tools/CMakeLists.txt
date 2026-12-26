# ============================================================================
# Developer tools, left out of the normal build (build them by name).
#
#   capture_pictures   retakes the pictures of the options' help and the tour
#                      that show a box's menu or the box dialog:
#                        cmake --build <build dir> --target capture_pictures
#                        capture_pictures app/ui/resources
# ============================================================================

add_executable(capture_pictures EXCLUDE_FROM_ALL capture_pictures.cpp)
target_link_libraries(capture_pictures PRIVATE ui_lib)
set_target_properties(capture_pictures PROPERTIES AUTOMOC ON)

#   capture_showcase   takes the pictures of the README (docs/) and of the
#                      download page: capture_showcase <output folder> [--lang=en]
add_executable(capture_showcase EXCLUDE_FROM_ALL capture_showcase.cpp)
target_link_libraries(capture_showcase PRIVATE ui_lib)
set_target_properties(capture_showcase PROPERTIES AUTOMOC ON)

#   record_construction  builds the UE XI matrix step by step and writes the
#                        frames of a video of it, plus a picture per step:
#                        record_construction <output folder> [--size=WxH]
add_executable(record_construction EXCLUDE_FROM_ALL record_construction.cpp)
target_link_libraries(record_construction PRIVATE ui_lib)
set_target_properties(record_construction PROPERTIES AUTOMOC ON)
