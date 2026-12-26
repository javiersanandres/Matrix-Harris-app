# ============================================================================
# WinSparkle, without its windows: finds, downloads, checks and starts the
# app's updates (see README.md for what is WinSparkle's and what is not).
#
# A DLL of its own, as WinSparkle's is: its checks run on threads it never
# stops, which Windows ends before a DLL is unloaded, but not before a program's
# own global objects are destroyed.
# ============================================================================

# Reads the update file (XML).
include(FetchContent)
set(EXPAT_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_PKGCONFIG OFF CACHE BOOL "" FORCE)
set(EXPAT_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    expat
    URL https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.gz
    URL_HASH SHA256=b3e3fcbb629e4d357a9cc0af5b146b85959bcf1cefe87e529d2c0a9234be737f
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(expat)

enable_language(C)

# Checks the signatures.
file(GLOB ED25519_SOURCES CONFIGURE_DEPENDS ed25519/*.c ed25519/*.h)
add_library(winsparkle_ed25519 STATIC ${ED25519_SOURCES})
target_include_directories(winsparkle_ed25519 PUBLIC ed25519)

add_library(WinSparkle SHARED
    src/appcast.cpp
    src/appcontroller.cpp
    src/dll_api.cpp
    src/dllmain.cpp
    src/download.cpp
    src/error.cpp
    src/settings.cpp
    src/signatureverifier.cpp
    src/threads.cpp
    src/updatechecker.cpp
    src/updatedownloader.cpp
    src/ui.cpp          # ours
    version.rc          # ours
)
target_include_directories(WinSparkle PUBLIC include)
target_compile_definitions(WinSparkle PRIVATE
    BUILDING_WIN_SPARKLE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(WinSparkle PRIVATE
    winsparkle_ed25519 expat crypt32 rpcrt4 shell32 version wininet)

# Signs the installers (installer/make_release.ps1 builds it).
add_executable(winsparkle-tool EXCLUDE_FROM_ALL tools/winsparkle-tool.cpp)
target_include_directories(winsparkle-tool PRIVATE include ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(winsparkle-tool PRIVATE UNICODE _UNICODE)
target_link_libraries(winsparkle-tool PRIVATE winsparkle_ed25519 crypt32)

# They are not our code: their warnings are their authors'.
if(MSVC)
    string(REGEX REPLACE "/W[0-4]" "" CMAKE_C_FLAGS "${CMAKE_C_FLAGS}")
    string(REGEX REPLACE "/W[0-4]" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    foreach(t winsparkle_ed25519 WinSparkle winsparkle-tool expat)
        set_property(TARGET ${t} PROPERTY COMPILE_OPTIONS /W0 /utf-8)
    endforeach()
endif()

if(BUILD_TESTING)
    add_executable(winsparkle_tests tests/test_updates.cpp)
    target_link_libraries(winsparkle_tests PRIVATE
        WinSparkle winsparkle_ed25519 GTest::gtest GTest::gtest_main crypt32 ws2_32)
    target_compile_definitions(winsparkle_tests PRIVATE NOMINMAX)
    add_custom_command(TARGET winsparkle_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:WinSparkle>" "$<TARGET_FILE_DIR:winsparkle_tests>")
    include(GoogleTest)
    gtest_discover_tests(winsparkle_tests DISCOVERY_MODE PRE_TEST)
endif()
