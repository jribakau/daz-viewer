# The engine: a GPU-free core, scene and file formats, and the renderer on nvpro_core2's Vulkan
# helpers. Each module is a library of its own (fv_module, cmake/FvTargets.cmake) with its tests
# beside it (fv_test).

# Threads and files: what every other module may use
fv_module(core
  SOURCES
    core/command_queue.hpp
    core/mapped_file.cpp core/mapped_file.hpp
    core/parallel.cpp core/parallel.hpp
    core/worker.hpp)
fv_test(core
  SOURCES core/tests/command_queue_test.cpp core/tests/mapped_file_test.cpp core/tests/parallel_test.cpp core/tests/worker_test.cpp
  DEPS fv_core)

# The scene, Vulkan-free and knowing no file format: parts, materials, placements, the camera, the look
fv_module(scene
  SOURCES
    scene/camera.cpp scene/camera.hpp
    scene/color.cpp scene/color.hpp
    scene/lighting.cpp scene/lighting.hpp
    scene/look.hpp
    scene/math.hpp
    scene/scene.cpp scene/scene.hpp
  DEPS glm)
fv_test(scene SOURCES scene/tests/camera_test.cpp scene/tests/lighting_test.cpp scene/tests/look_test.cpp DEPS fv_scene)

# File formats in and out of the scene, each format's library private to it (fastgltf for glTF,
# nvpro_core2's nlohmann_json for scene files)
fv_module(io
  SOURCES
    io/gltf_import.cpp io/gltf_import.hpp
    io/scene_file.cpp io/scene_file.hpp
  DEPS fv_scene
  PRIVATE_DEPS fv_core fastgltf nlohmann_json)
fv_test(io SOURCES io/tests/gltf_import_test.cpp io/tests/scene_file_test.cpp DEPS fv_io)

# Shaders, compiled at build time; each becomes <name>.slang.h with its SPIR-V
set(FV_SHADERS render/shaders/first_hit.slang)
set(FV_SHADER_HEADERS_IN render/shaders/display.h.slang render/shaders/first_hit_io.h)
list(TRANSFORM FV_SHADERS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/" OUTPUT_VARIABLE _shader_paths)
compile_slang("${_shader_paths}" "${CMAKE_CURRENT_BINARY_DIR}/shaders"
  HEADERS_VAR FV_SPIRV_HEADERS
  CAPABILITIES spvRayQueryKHR  # rays traced from compute
  EXTRA_FLAGS "-I${CMAKE_CURRENT_SOURCE_DIR}/render/shaders" "-I${nvpro_core2_SOURCE_DIR}")  # nvpro's nvshaders/
source_group("Shaders" FILES ${FV_SHADERS} ${FV_SHADER_HEADERS_IN})
source_group("Shaders/SPIR-V" FILES ${FV_SPIRV_HEADERS})

# The renderer: the device, the viewport's render thread, scenes on the GPU and the passes
fv_module(render
  SOURCES
    render/blas_layout.cpp render/blas_layout.hpp
    render/device.cpp render/device.hpp
    render/environment.cpp render/environment.hpp
    render/gpu_scene.cpp render/gpu_scene.hpp
    render/renderer.cpp render/renderer.hpp
    render/scene_builder.cpp render/scene_builder.hpp
    render/studio.cpp render/studio.hpp
    render/test_pattern.cpp render/test_pattern.hpp
    render/viewport.cpp render/viewport.hpp
    render/vma.cpp
    ${FV_SHADERS} ${FV_SHADER_HEADERS_IN} ${FV_SPIRV_HEADERS}
  DEPS fv_core fv_scene nvpro2::nvvk
  PRIVATE_DEPS fv_io)  # the viewport loads files
target_include_directories(fv_render PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
fv_test(render SOURCES render/tests/blas_layout_test.cpp render/tests/studio_test.cpp render/tests/test_pattern_test.cpp
  DEPS fv_render)
