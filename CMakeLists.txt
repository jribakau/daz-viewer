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
# KTX2 images (with Basis Universal, which nvpro_core2 builds by default) and stb_image's PNG and JPEG
set(NVPRO2_ENABLE_nvimageformats ON CACHE BOOL "" FORCE)
add_subdirectory(native/nvpro_core2 "${CMAKE_BINARY_DIR}/nvpro_core2" EXCLUDE_FROM_ALL SYSTEM)

# Slang: shaders compile to SPIR-V at build time, never at run time. nvpro_core2's FindSlang downloads
# the compiler (Slang_VERSION, the version the old renderer builds with), and its compile_slang makes
# a C++ header of each shader's SPIR-V.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/native/nvpro_core2/cmake")
set(NVPRO_CORE2_DOWNLOAD_DIR "${CMAKE_BINARY_DIR}/_downloads")
find_package(Slang REQUIRED)
include(CompilerSlangShader)

# DLSS Ray Reconstruction (NVIDIA's NGX): the moving view's denoiser and upscaler. nvpro_core2's
# FindNGX downloads the SDK (1.4 GB unpacked), unless the old renderer's build already holds this
# version, which is then used in place. Only Ray Reconstruction's DLL goes beside the exe. The device
# extensions this version asks for are named in engine/render/ray_reconstruction.cpp
# (kDeviceExtensions): check them when it changes.
set(DLSS_VERSION "310.9.16" CACHE STRING "DLSS SDK version (the old renderer's)")
set(_fv_dlss_from_old_renderer "${CMAKE_CURRENT_LIST_DIR}/native/vk_gltf_renderer/build/_deps/DLSSRR-${DLSS_VERSION}/DLSS-${DLSS_VERSION}")
if(NOT DLSS_ROOT_OVERRIDE AND EXISTS "${_fv_dlss_from_old_renderer}/include/nvsdk_ngx.h")
  set(DLSS_ROOT_OVERRIDE "${_fv_dlss_from_old_renderer}")
endif()
find_package(NGX REQUIRED)
set(FV_DLSS_RR_DLLS ${DLSS_DLLS})
list(FILTER FV_DLSS_RR_DLLS INCLUDE REGEX "nvngx_dlssd\\.dll$")

include(FetchContent)
# fastgltf: glTF import (engine/scene/gltf_import.cpp). It downloads simdjson and simdutf itself, at
# versions its own CMake fixes, so the commit pins them too.
FetchContent_Declare(fastgltf
  GIT_REPOSITORY https://github.com/spnda/fastgltf.git
  GIT_TAG 87cfbceeeda127ccc9092694279437b700046119  # v1.0.1
  SYSTEM)
set(FASTGLTF_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(CMAKE_DISABLE_FIND_PACKAGE_simdjson ON)
set(CMAKE_DISABLE_FIND_PACKAGE_simdutf ON)
FetchContent_MakeAvailable(fastgltf)
# its own /W4 only floods our build with warnings in code we don't change
foreach(_quiet IN ITEMS fastgltf fastgltf_simdjson fastgltf_simdutf)
  if(TARGET ${_quiet})
    get_target_property(_options ${_quiet} COMPILE_OPTIONS)
    if(_options)
      list(REMOVE_ITEM _options /W4)
      set_property(TARGET ${_quiet} PROPERTY COMPILE_OPTIONS ${_options})
    endif()
    target_compile_options(${_quiet} PRIVATE /W0)
  endif()
endforeach()

if(FV_BUILD_TESTS)
  enable_testing()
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
