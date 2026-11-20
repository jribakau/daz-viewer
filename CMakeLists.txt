# Figure Viewer, native: the Qt app and the engine it runs in-process (branch fv-native).
# The Tauri app (src/, src-tauri/) and the renderer it drives (native/vk_gltf_renderer) build on their
# own, as before, and keep working until this one replaces them.
#
#   cmake --preset windows && cmake --build --preset windows-release && ctest --preset windows-release
cmake_minimum_required(VERSION 3.28)
project(figure_viewer LANGUAGES C CXX)

if(NOT WIN32)
  message(FATAL_ERROR "Figure Viewer builds for Windows only.")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")
include(FvTargets)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
option(FV_BUILD_TESTS "Build the engine's unit tests (ctest runs them)" ON)

# Qt, by version, from the folder its installer put it in
set(FV_QT_DIR "C:/Qt/6.10.3/msvc2022_64" CACHE PATH "Qt 6 for MSVC x64 (the folder holding bin/ and lib/cmake/)")
list(APPEND CMAKE_PREFIX_PATH "${FV_QT_DIR}")
find_package(Qt6 6.10 REQUIRED COMPONENTS Widgets)
qt_standard_project_setup()

# nvpro_core2 (the submodule, tracked from NVIDIA's upstream): only the libraries the engine uses.
# SYSTEM keeps its headers out of our warnings; EXCLUDE_FROM_ALL builds only what is linked.
set(NVPRO2_ENABLE_DEFAULT OFF CACHE BOOL "" FORCE)
set(NVPRO2_ENABLE_nvutils ON CACHE BOOL "" FORCE)
set(NVPRO2_ENABLE_nvvk ON CACHE BOOL "" FORCE)
add_subdirectory(native/nvpro_core2 "${CMAKE_BINARY_DIR}/nvpro_core2" EXCLUDE_FROM_ALL SYSTEM)

if(FV_BUILD_TESTS)
  enable_testing()
  include(FetchContent)
  FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.14.0
    GIT_SHALLOW TRUE
    SYSTEM)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
  include(GoogleTest)
endif()

add_subdirectory(engine)
add_subdirectory(app)

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT figure_viewer)
