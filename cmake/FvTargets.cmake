# What every Figure Viewer target of ours is built with (third-party code is not): C++20, warnings as
# errors, UTF-8 sources, and windows.h without its min/max macros.
function(fv_target_defaults target)
  target_compile_features(${target} PUBLIC cxx_std_20)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
  endif()
  target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endfunction()

# A GoogleTest executable: discovered when ctest runs, never as a build step, so a build never runs
# test code.
function(fv_test target)
  add_executable(${target} ${ARGN})
  fv_target_defaults(${target})
  target_link_libraries(${target} PRIVATE GTest::gtest_main)
  gtest_discover_tests(${target} DISCOVERY_MODE PRE_TEST)
  set_property(TARGET ${target} PROPERTY FOLDER "Tests")
endfunction()
