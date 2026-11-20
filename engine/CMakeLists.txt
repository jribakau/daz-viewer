# The engine: a GPU-free core, scene and file formats, and the renderer on nvpro_core2's Vulkan helpers. Includes
# from the repository root: #include "engine/core/command_queue.hpp".

add_library(fv_core STATIC
  core/command_queue.hpp
  core/mapped_file.cpp core/mapped_file.hpp
  core/worker.hpp)
fv_target_defaults(fv_core)
target_include_directories(fv_core PUBLIC "${PROJECT_SOURCE_DIR}")

# The scene, Vulkan-free and knowing no file format: parts, materials, placements, the camera
add_library(fv_scene STATIC
  scene/camera.cpp scene/camera.hpp
  scene/scene.cpp scene/scene.hpp)
fv_target_defaults(fv_scene)
target_include_directories(fv_scene PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(fv_scene PUBLIC glm)

# File formats in and out of the scene, each format's library private to it (fastgltf for glTF)
add_library(fv_io STATIC
  io/gltf_import.cpp io/gltf_import.hpp)
fv_target_defaults(fv_io)
target_include_directories(fv_io PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(fv_io PUBLIC fv_scene PRIVATE fv_core fastgltf)

# Shaders, compiled at build time; each becomes <name>.slang.h with its SPIR-V
set(FV_SHADERS render/shaders/first_hit.slang)
set(FV_SHADER_HEADERS_IN render/shaders/first_hit_io.h)
list(TRANSFORM FV_SHADERS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/" OUTPUT_VARIABLE _shader_paths)
compile_slang("${_shader_paths}" "${CMAKE_CURRENT_BINARY_DIR}/shaders"
  HEADERS_VAR FV_SPIRV_HEADERS
  CAPABILITIES spvRayQueryKHR  # rays traced from compute
  EXTRA_FLAGS "-I${CMAKE_CURRENT_SOURCE_DIR}/render/shaders")
source_group("Shaders" FILES ${FV_SHADERS} ${FV_SHADER_HEADERS_IN})
source_group("Shaders/SPIR-V" FILES ${FV_SPIRV_HEADERS})

add_library(fv_render STATIC
  render/blas_layout.cpp render/blas_layout.hpp
  render/device.cpp render/device.hpp
  render/gpu_scene.cpp render/gpu_scene.hpp
  render/renderer.cpp render/renderer.hpp
  render/scene_builder.cpp render/scene_builder.hpp
  render/test_pattern.cpp render/test_pattern.hpp
  render/viewport.cpp render/viewport.hpp
  render/vma.cpp
  ${FV_SHADERS} ${FV_SHADER_HEADERS_IN} ${FV_SPIRV_HEADERS})
fv_target_defaults(fv_render)
target_include_directories(fv_render PUBLIC "${PROJECT_SOURCE_DIR}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
target_link_libraries(fv_render PUBLIC fv_core fv_scene nvpro2::nvvk PRIVATE fv_io)  # the viewport loads files

if(FV_BUILD_TESTS)
  fv_test(fv_engine_tests
    core/tests/command_queue_test.cpp
    core/tests/mapped_file_test.cpp
    core/tests/worker_test.cpp
    io/tests/gltf_import_test.cpp
    scene/tests/camera_test.cpp
    render/tests/blas_layout_test.cpp
    render/tests/test_pattern_test.cpp)
  target_link_libraries(fv_engine_tests PRIVATE fv_core fv_scene fv_io fv_render)
endif()
