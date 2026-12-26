cmake_minimum_required(VERSION 3.10)

project(Matrix-Harris-app 
    VERSION 1.1.0 
    LANGUAGES CXX
    DESCRIPTION "A hierarchical hypergraph visualization and manipulation tool"
)

# ============================================================================
# Global Configuration
# ============================================================================

# C++ standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


if(MSVC)
    # /utf-8: read every source as UTF-8 (with or without BOM) and keep string
    # literals in UTF-8, which is what QString::fromStdString / QString(const char*)
    # expect. Without it, a BOM file's "ó" is re-encoded to Windows-1252 and shows
    # up garbled in the UI.
    add_compile_options(/W4 /utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ============================================================================
# Project Options
# ============================================================================

option(BUILD_TESTING "Enable tests" ON)
option(BUILD_GRAPHICAL_ENGINE "Build graphical engine" OFF)

# Where Qt is (the open-source edition). Only written here: every folder that
# looks for Qt gets it, whatever the system's PATH says, and the release script
# takes Qt from wherever the build found it.
list(APPEND CMAKE_PREFIX_PATH "C:/Qt/6.12.1/msvc2022_64")

# ============================================================================
# Testing
# ============================================================================

include(CTest)
enable_testing()

if(BUILD_TESTING)
    include(FetchContent)

    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/03597a01ee50ed33e9dfd640b249b4be3799d395.zip
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
endif()

# ============================================================================
# Subdirectories
# ============================================================================

add_subdirectory(hypergraph_logic)
add_subdirectory(app)
