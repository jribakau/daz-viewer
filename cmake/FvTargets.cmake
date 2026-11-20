# How every target of Figure Viewer's own code is declared (third-party code is not): through
# fv_module, fv_test or fv_target_defaults.

# C++23, warnings as errors, UTF-8 sources, includes from the repository root
# (#include "engine/core/worker.hpp"), and on Windows an executable's code page UTF-8.
function(fv_target_defaults target)
  get_target_property(_type ${target} TYPE)
  if(_type STREQUAL "INTERFACE_LIBRARY")
    set(_scope INTERFACE)
  else()
    set(_scope PUBLIC)
  endif()

  # C++23 as a property of the target, so third-party code keeps the standard it asks for
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
  )
  target_include_directories(${target} ${_scope} "${PROJECT_SOURCE_DIR}")

  if(_type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()

  # Windows executables run with UTF-8 as their code page (cmake/utf8.manifest): a path outside the
  # system's code page then reaches std::filesystem's narrow strings and fastgltf as the UTF-8 it is
  # (without it, path::string() throws on one)
  if(WIN32 AND _type STREQUAL "EXECUTABLE")
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/utf8.manifest")
  endif()

  if(MSVC)
    # warnings in headers included with <> (Qt, nvpro_core2, fastgltf, the SDKs) are theirs, not ours
    target_compile_options(${target} PRIVATE
      /W4 /WX /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /MP
      /external:anglebrackets /external:W0
    )
  endif()
  target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endfunction()

# A module: the static library fv_<name>, linking DEPS publicly and PRIVATE_DEPS privately. A module
# of headers alone is an interface library, its DEPS passed on to what links it.
function(fv_module name)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;PRIVATE_DEPS" ${ARGN})
  set(_compiled ${ARG_SOURCES})
  list(FILTER _compiled INCLUDE REGEX "\\.(cpp|cc|c)$")
  if(NOT _compiled)
    add_library(fv_${name} INTERFACE ${ARG_SOURCES})
    fv_target_defaults(fv_${name})
    if(ARG_DEPS)
      target_link_libraries(fv_${name} INTERFACE ${ARG_DEPS})
    endif()
    set_property(TARGET fv_${name} PROPERTY FOLDER "Engine")
    return()
  endif()
  add_library(fv_${name} STATIC ${ARG_SOURCES})
  fv_target_defaults(fv_${name})
  if(ARG_DEPS)
    target_link_libraries(fv_${name} PUBLIC ${ARG_DEPS})
  endif()
  if(ARG_PRIVATE_DEPS)
    target_link_libraries(fv_${name} PRIVATE ${ARG_PRIVATE_DEPS})
  endif()
  set_property(TARGET fv_${name} PROPERTY FOLDER "Engine")
endfunction()

# A module's tests: the GoogleTest executable fv_<module>_tests, one per module, so a module's tests
# link only it and what it depends on. Its tests are discovered when ctest runs, never as a build
# step, so a build never runs test code; the module is in the exe's name (ctest -R).
function(fv_test module)
  if(NOT FV_BUILD_TESTS)
    return()
  endif()
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
  set(_exe fv_${module}_tests)
  add_executable(${_exe} ${ARG_SOURCES})
  fv_target_defaults(${_exe})
  target_link_libraries(${_exe} PRIVATE ${ARG_DEPS} GTest::gtest_main)
  set_property(TARGET ${_exe} PROPERTY FOLDER "Tests")
  gtest_discover_tests(${_exe} DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 60)
endfunction()
