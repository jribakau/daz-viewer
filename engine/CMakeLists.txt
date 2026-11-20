# The engine: GPU-free core, and the renderer on nvpro_core2's Vulkan helpers. Includes are from the
# repository root: #include "engine/core/command_queue.hpp".

add_library(fv_core INTERFACE
  core/command_queue.hpp)
target_include_directories(fv_core INTERFACE "${PROJECT_SOURCE_DIR}")
target_compile_features(fv_core INTERFACE cxx_std_20)

add_library(fv_render STATIC
  render/device.cpp render/device.hpp
  render/test_pattern.cpp render/test_pattern.hpp
  render/viewport.cpp render/viewport.hpp)
fv_target_defaults(fv_render)
target_include_directories(fv_render PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(fv_render PUBLIC fv_core nvpro2::nvvk)

if(FV_BUILD_TESTS)
  fv_test(fv_engine_tests
    core/tests/command_queue_test.cpp
    render/tests/test_pattern_test.cpp)
  target_link_libraries(fv_engine_tests PRIVATE fv_core fv_render)
endif()
