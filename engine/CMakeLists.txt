# The engine: a GPU-free core, scene and file formats, the document and the session that works on
# it, and the renderer on nvpro_core2's Vulkan helpers. Each module is a library of its own
# (fv_module, cmake/FvTargets.cmake) with its tests beside it (fv_test).

# Threads and files: what every other module may use
fv_module(core
  SOURCES
    core/cancel.hpp
    core/command_queue.hpp
    core/frame_pacer.cpp core/frame_pacer.hpp
    core/later.hpp
    core/mapped_file.cpp core/mapped_file.hpp
    core/parallel.cpp core/parallel.hpp
    core/worker.hpp)
fv_test(core
  SOURCES core/tests/command_queue_test.cpp core/tests/frame_pacer_test.cpp core/tests/later_test.cpp core/tests/mapped_file_test.cpp core/tests/parallel_test.cpp core/tests/worker_test.cpp
  DEPS fv_core)

# The scene, Vulkan-free and knowing no file format: parts, materials, placements, the camera, the
# stage (the view, the look, the light)
fv_module(scene
  SOURCES
    scene/backdrop.cpp scene/backdrop.hpp
    scene/camera.cpp scene/camera.hpp
    scene/clip.cpp scene/clip.hpp
    scene/color.cpp scene/color.hpp
    scene/fabric.cpp scene/fabric.hpp
    scene/flat_prop.cpp scene/flat_prop.hpp
    scene/gizmo.cpp scene/gizmo.hpp
    scene/light_mix.cpp scene/light_mix.hpp
    scene/markers.cpp scene/markers.hpp
    scene/moon.hpp
    scene/surroundings.cpp scene/surroundings.hpp
    scene/look.hpp
    scene/material_edits.cpp scene/material_edits.hpp
    scene/math.hpp
    scene/model.cpp scene/model.hpp
    scene/photometry.hpp
    scene/playback.hpp
    scene/scene.cpp scene/scene.hpp
    scene/shared_vector.hpp
    scene/skin_rain.cpp scene/skin_rain.hpp
    scene/skinning.cpp scene/skinning.hpp
    scene/sky.cpp scene/sky.hpp
    scene/sky_light.cpp scene/sky_light.hpp
    scene/stage.hpp
    scene/strands.cpp scene/strands.hpp
    scene/subdivision.cpp scene/subdivision.hpp
    scene/sun_dial.cpp scene/sun_dial.hpp
    scene/sun_path.cpp scene/sun_path.hpp
    scene/tangents.cpp scene/tangents.hpp
    scene/transform.hpp
    scene/weather.cpp scene/weather.hpp
    scene/world_draw.hpp
  DEPS glm
  PRIVATE_DEPS fv_core)
fv_test(scene
  SOURCES scene/tests/backdrop_test.cpp scene/tests/camera_test.cpp scene/tests/clip_test.cpp scene/tests/color_test.cpp scene/tests/fabric_test.cpp scene/tests/flat_prop_test.cpp scene/tests/gizmo_test.cpp scene/tests/light_mix_test.cpp scene/tests/markers_test.cpp scene/tests/surroundings_test.cpp scene/tests/look_test.cpp scene/tests/material_edits_test.cpp scene/tests/model_test.cpp scene/tests/skin_rain_test.cpp scene/tests/subdivision_test.cpp scene/tests/strands_test.cpp scene/tests/sun_path_test.cpp scene/tests/tangents_test.cpp
  DEPS fv_scene)

# A small planet as the backdrop (the World tab): its fields from a seed or a planet file, its base map
# (rain, wear, rivers, lakes), its ground as quads of a cube on the sphere, its map, and the light of the
# bodies in its sky. Vulkan-free; its loops on core::parallelFor's threads
fv_module(world
  SOURCES
    world/base_map.cpp world/base_map.hpp
    world/body_light.cpp world/body_light.hpp
    world/chart.cpp world/chart.hpp
    world/features.cpp world/features.hpp
    world/map_view.cpp world/map_view.hpp
    world/parallel.hpp
    world/planet.cpp world/planet.hpp
    world/stream.cpp world/stream.hpp
    world/world.cpp world/world.hpp
  DEPS glm fv_scene
  PRIVATE_DEPS fv_core nlohmann_json)
fv_test(world
  SOURCES world/tests/base_map_test.cpp world/tests/body_light_test.cpp world/tests/chart_test.cpp world/tests/features_test.cpp world/tests/map_view_test.cpp world/tests/planet_test.cpp
    world/tests/stream_test.cpp world/tests/world_test.cpp
  DEPS fv_world fv_core)

# The backdrop's plants: planted land round the scene (a meadow, a forest), what grows on a planet by its
# biomes, the kit of plant models and ground maps they are planted with (read, and fetched when the user asks)
fv_module(plants
  SOURCES
    plants/garden.cpp plants/garden.hpp
    plants/kit.cpp plants/kit.hpp
    plants/kit_fetch.cpp plants/kit_fetch.hpp plants/kit_http.cpp
    plants/land.cpp plants/land.hpp
    plants/planet_plants.cpp plants/planet_plants.hpp
  DEPS glm fv_scene fv_world
  PRIVATE_DEPS fv_core fv_io nlohmann_json nvpro2::nvimageformats winhttp)  # WinHTTP: the kit's fetch, on the system's stack
fv_test(plants
  SOURCES plants/tests/garden_test.cpp plants/tests/kit_fetch_test.cpp plants/tests/kit_fixture.hpp plants/tests/kit_test.cpp
    plants/tests/land_test.cpp plants/tests/planet_plants_test.cpp
  DEPS fv_plants fv_world fv_core fv_io nlohmann_json)

# File formats in and out of the scene, each format's library private to it (fastgltf for glTF,
# nvpro_core2's nlohmann_json for scene files)
fv_module(io
  SOURCES
    io/gltf_export.cpp io/gltf_export.hpp
    io/gltf_import.cpp io/gltf_import.hpp
    io/ies_profile.cpp io/ies_profile.hpp
    io/image_decode.cpp io/image_decode.hpp
    io/image_write.cpp io/image_write.hpp
    io/pose_names.hpp
    io/scene_animation.cpp io/scene_animation.hpp io/scene_animation_json.hpp
    io/scene_backdrop.cpp io/scene_backdrop.hpp
    io/scene_file.cpp io/scene_file.hpp
    io/scene_materials.cpp io/scene_materials.hpp
    io/scene_props.cpp io/scene_props.hpp
    io/scene_sky.cpp io/scene_sky.hpp
    io/scene_weather.cpp io/scene_weather.hpp
    io/scene_worn.cpp io/scene_worn.hpp
    io/tiff.cpp io/tiff.hpp
  DEPS fv_scene
  PRIVATE_DEPS fv_core fastgltf fastgltf::simdjson nlohmann_json nvpro2::nvimageformats stb zlibstatic)
fv_test(io SOURCES io/tests/gltf_export_test.cpp io/tests/gltf_import_test.cpp io/tests/ies_profile_test.cpp io/tests/image_decode_test.cpp io/tests/image_write_test.cpp io/tests/scene_animation_test.cpp io/tests/scene_backdrop_test.cpp io/tests/scene_file_test.cpp io/tests/scene_materials_test.cpp io/tests/scene_props_test.cpp io/tests/scene_sky_test.cpp io/tests/scene_weather_test.cpp io/tests/scene_worn_test.cpp io/tests/tiff_test.cpp
  DEPS fv_io nlohmann_json nvpro2::nvimageformats stb zlibstatic)

# Shaders, compiled at build time; each becomes <name>.slang.h with its SPIR-V
set(FV_SHADERS render/shaders/bloom.slang render/shaders/develop.slang render/shaders/hdr_compose.slang render/shaders/local_exposure.slang
  render/shaders/gizmo.slang render/shaders/path_trace.slang render/shaders/path_trace_dlss.slang render/shaders/path_trace_still.slang render/shaders/path_trace_time.slang
  render/shaders/selection.slang render/shaders/still_keep.slang render/shaders/strand_ribbons.slang render/shaders/strand_settle.slang
  render/shaders/sky/sky_bake.slang render/shaders/sky/sky_bruneton_precompute.slang render/shaders/sky/sky_clouds_bake.slang
  render/shaders/sky/sky_clouds_noise.slang render/shaders/rain.slang)
set(FV_SHADER_HEADERS_IN render/shaders/alpha_draw.h render/shaders/bloom.h render/shaders/camera_ray.h render/shaders/contribution_roulette.h render/shaders/cpp_hlsl.h render/shaders/cutout_cell.h
  render/shaders/develop_light.h.slang render/shaders/display.h.slang render/shaders/display_modes.h render/shaders/gizmo.h render/shaders/grid.h render/shaders/ground.h render/shaders/ground_water.h render/shaders/haze.h render/shaders/hdr_output.h render/shaders/local_exposure.h render/shaders/mid_grey.h render/shaders/rain.h render/shaders/rain_io.h render/shaders/selection.h render/shaders/shader_io.h
  render/shaders/shadow_ray.h render/shaders/still_keep.h render/shaders/strand_settle.h render/shaders/surface_read.h render/shaders/woven_opacity.h
  render/shaders/sky/aerial_perspective.h.slang render/shaders/sky/night_sky.h.slang render/shaders/sky/sky_bruneton_functions.h.slang
  render/shaders/sky/sky_bruneton_io.h.slang render/shaders/sky/sky_bruneton_radiance.h.slang render/shaders/sky/sky_clouds.h.slang
  render/shaders/sky/sky_clouds_air.h.slang render/shaders/sky/sky_clouds_io.h.slang render/shaders/sky/sky_clouds_noise.h.slang
  render/shaders/sky/sky_io.h.slang render/shaders/sky/sky_trace.h.slang render/shaders/water.h.slang render/shaders/water_optics.h
  render/shaders/weather_io.h render/shaders/weather_trace.h.slang
  render/shaders/world_bodies.h render/shaders/world_io.h render/shaders/world_path.h render/shaders/world_sea.h render/shaders/world_sky.h)
list(TRANSFORM FV_SHADERS PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/" OUTPUT_VARIABLE _shader_paths)
compile_slang("${_shader_paths}" "${CMAKE_CURRENT_BINARY_DIR}/shaders"
  HEADERS_VAR FV_SPIRV_HEADERS
  # rays traced from compute; NonUniformResourceIndex on the textures; the device's clock and the wave's sums (Display >
  # Time's variant)
  CAPABILITIES spvRayQueryKHR nonuniformqualifier spvShaderClockKHR spvGroupNonUniform spvGroupNonUniformBallot
    spvGroupNonUniformArithmetic
  EXTRA_FLAGS "-I${CMAKE_CURRENT_SOURCE_DIR}/render/shaders" "-I${nvpro_core2_SOURCE_DIR}")  # nvpro's nvshaders/
source_group("Shaders" FILES ${FV_SHADERS} ${FV_SHADER_HEADERS_IN})
source_group("Shaders/SPIR-V" FILES ${FV_SPIRV_HEADERS})

# The renderer: the device, the viewport's render thread, scenes on the GPU and the passes
fv_module(render
  SOURCES
    render/after_frame.hpp
    render/blas_layout.cpp render/blas_layout.hpp
    render/bloom_pass.cpp render/bloom_pass.hpp
    render/compute_pipeline.cpp render/compute_pipeline.hpp
    render/develop_pass.cpp render/develop_pass.hpp
    render/device.cpp render/device.hpp
    render/display_hdr.cpp render/display_hdr.hpp
    render/display_mode.cpp render/display_mode.hpp
    render/environment.cpp render/environment.hpp
    render/frame_history.hpp
    render/frame_profiler.cpp render/frame_profiler.hpp
    render/gizmo_pass.cpp render/gizmo_pass.hpp
    render/gpu_scene.cpp render/gpu_scene.hpp
    render/gpu_timer.cpp render/gpu_timer.hpp
    render/hdr_pass.cpp render/hdr_pass.hpp
    render/jitter.hpp
    render/local_exposure_pass.cpp render/local_exposure_pass.hpp
    render/memory_budget.hpp
    render/night_stars.cpp render/night_stars.hpp render/star_catalog.inc
    render/picture.hpp
    render/path_trace_pass.cpp render/path_trace_pass.hpp
    render/pixel_times.cpp render/pixel_times.hpp
    render/ray_reconstruction.cpp render/ray_reconstruction.hpp
    render/readback.cpp render/readback.hpp
    render/render_settings.hpp
    render/rain_cells.hpp
    render/rain_pass.cpp render/rain_pass.hpp
    render/renderer.cpp render/renderer.hpp render/renderer_display.cpp render/renderer_sky.cpp render/renderer_weather.cpp
    render/scene_builder.cpp render/scene_builder.hpp
    render/scene_lights.cpp render/scene_lights.hpp
    render/scene_textures.cpp render/scene_textures.hpp
    render/selection_pass.cpp render/selection_pass.hpp
    render/sky.cpp render/sky.hpp
    render/sky_atmosphere.cpp render/sky_atmosphere.hpp
    render/sky_clouds.cpp render/sky_clouds.hpp
    render/sky_images.cpp render/sky_images.hpp
    render/sky_tables.cpp render/sky_tables.hpp
    render/still_denoiser.cpp render/still_denoiser.hpp
    render/still_pace.hpp
    render/still_schedule.hpp
    render/surface_sample.hpp
    render/strand_settle.cpp render/strand_settle.hpp
    render/strand_settle_pass.cpp render/strand_settle_pass.hpp
    render/studio.cpp render/studio.hpp
    render/test_pattern.cpp render/test_pattern.hpp
    render/viewport.cpp render/viewport.hpp render/viewport_display.cpp
    render/vma.cpp
    render/weather.cpp render/weather.hpp
    render/world_frame.cpp render/world_frame.hpp
    ${FV_SHADERS} ${FV_SHADER_HEADERS_IN} ${FV_SPIRV_HEADERS}
  DEPS fv_core fv_scene nvpro2::nvvk
  PRIVATE_DEPS fv_world ngx dxgi)  # DXGI: the window's display, HDR or not
target_include_directories(fv_render PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
fv_test(render SOURCES render/tests/after_frame_test.cpp render/tests/alpha_draw_test.cpp render/tests/blas_layout_test.cpp render/tests/contribution_roulette_test.cpp render/tests/cutout_cell_test.cpp render/tests/environment_test.cpp render/tests/gpu_scene_test.cpp render/tests/jitter_test.cpp render/tests/render_settings_test.cpp
  render/tests/readback_test.cpp
  render/tests/still_keep_test.cpp render/tests/still_pace_test.cpp render/tests/still_schedule_test.cpp render/tests/studio_test.cpp render/tests/test_pattern_test.cpp
  render/tests/woven_opacity_test.cpp render/tests/develop_test.cpp render/tests/aperture_test.cpp render/tests/scene_lights_test.cpp
  render/tests/strand_settle_test.cpp render/tests/shadow_ray_test.cpp render/tests/bloom_test.cpp render/tests/local_exposure_test.cpp
  render/tests/selection_test.cpp render/tests/memory_budget_test.cpp render/tests/gizmo_test.cpp render/tests/frame_history_test.cpp render/tests/surface_read_test.cpp render/tests/grid_test.cpp
  render/tests/display_mode_test.cpp render/tests/hdr_output_test.cpp render/tests/picture_test.cpp render/tests/pixel_times_test.cpp
  render/tests/haze_test.cpp render/tests/ground_water_test.cpp render/tests/rain_test.cpp render/tests/weather_test.cpp
  render/tests/sky_test.cpp
  render/tests/world_bodies_test.cpp render/tests/world_frame_test.cpp render/tests/world_sea_test.cpp
  DEPS fv_render fv_world)

# DAZ content: DSON files (.duf, .dsf) read from a content library (parsed by simdjson, gzipped ones
# inflated by nvpro_core2's zlib-ng), and what they hold as the scene's models
fv_module(daz
  SOURCES
    daz/body_sliders.cpp daz/body_sliders.hpp
    daz/dhdm.cpp daz/dhdm.hpp
    daz/disk_cache.cpp daz/disk_cache.hpp
    daz/dson.cpp daz/dson.hpp
    daz/editable.cpp daz/editable.hpp
    daz/follow.cpp daz/follow.hpp
    daz/figure.cpp daz/figure.hpp
    daz/formula.cpp daz/formula.hpp
    daz/gait.cpp daz/gait.hpp
    daz/kept.hpp
    daz/layered.cpp daz/layered.hpp
    daz/library.cpp daz/library.hpp
    daz/light.cpp daz/light.hpp
    daz/material.cpp daz/material.hpp
    daz/mesh.cpp daz/mesh.hpp
    daz/morph.cpp daz/morph.hpp
    daz/pose.cpp daz/pose.hpp
    daz/pose_clip.cpp daz/pose_clip.hpp
    daz/preset.cpp daz/preset.hpp
    daz/recolour.cpp daz/recolour.hpp
    daz/restyle.cpp daz/restyle.hpp
    daz/retarget.cpp daz/retarget.hpp
    daz/rig.cpp daz/rig.hpp
    daz/script_preset.cpp daz/script_preset.hpp
    daz/shape_preset.cpp daz/shape_preset.hpp
    daz/subdivide.cpp daz/subdivide.hpp
    daz/surfaces.cpp daz/surfaces.hpp
    daz/wardrobe.cpp daz/wardrobe.hpp
  DEPS fastgltf::simdjson fv_scene
  PRIVATE_DEPS fv_core fv_io zlibstatic)
fv_test(daz
  SOURCES daz/tests/dson_test.cpp daz/tests/disk_cache_test.cpp daz/tests/figure_test.cpp daz/tests/layered_test.cpp daz/tests/library_test.cpp daz/tests/material_test.cpp daz/tests/mesh_test.cpp
    daz/tests/preset_test.cpp daz/tests/rig_test.cpp daz/tests/formula_test.cpp daz/tests/morph_test.cpp
    daz/tests/follow_test.cpp daz/tests/subdivide_test.cpp daz/tests/light_test.cpp daz/tests/editable_test.cpp daz/tests/shape_preset_test.cpp daz/tests/pose_test.cpp daz/tests/pose_clip_test.cpp daz/tests/gait_test.cpp
    daz/tests/restyle_test.cpp daz/tests/surfaces_test.cpp daz/tests/script_preset_test.cpp daz/tests/wardrobe_test.cpp
  DEPS fv_daz fv_io zlibstatic)

# The content library as the Library browses it: its products (DAZ's install manifests) and the files a
# user loads, each sorted by kind, indexed on core::parallelFor's threads and kept in daz's disk cache
fv_module(library
  SOURCES
    library/facts.cpp library/facts.hpp
    library/index.cpp library/index.hpp
    library/kind.cpp library/kind.hpp
  PRIVATE_DEPS fv_core fv_daz zlibstatic)
fv_test(library
  SOURCES library/tests/facts_test.cpp library/tests/index_test.cpp library/tests/kind_test.cpp
  DEPS fv_library zlibstatic)

# The document being worked on, as it is saved: plain data, no GPU, no files
fv_module(doc
  SOURCES doc/animation.cpp doc/animation.hpp doc/document.cpp doc/document.hpp doc/history.cpp doc/history.hpp doc/materials.cpp doc/materials.hpp
  DEPS fv_scene)
fv_test(doc SOURCES doc/tests/animation_test.cpp doc/tests/document_test.cpp doc/tests/history_test.cpp doc/tests/materials_test.cpp DEPS fv_doc)

# The session: the document on the UI thread, the files it opens (on a loader of its own) and the
# camera's controls, and what it sends a display to draw (render::Viewport, through the app). No GPU:
# its tests stand in for the display.
fv_module(session
  SOURCES
    session/gizmo_options.hpp
    session/orbit_camera.cpp session/orbit_camera.hpp
    session/pose_gizmo.cpp session/pose_gizmo.hpp
    session/session.cpp session/session.hpp session/session_animation.cpp session/session_animation.hpp session/session_cameras.cpp
    session/session_draw.cpp session/session_draw.hpp session/session_pose.cpp session/session_props.cpp session/session_props.hpp
    session/session_materials.cpp session/session_materials.hpp
    session/session_rain.cpp session/session_rain.hpp
    session/session_sky.cpp
    session/session_wardrobe.cpp session/session_wardrobe.hpp
    session/session_world.cpp session/session_world.hpp
    session/session_walk.cpp session/session_walk.hpp session/walker.cpp session/walker.hpp
    session/plants_info.hpp session/session_plants.cpp session/session_plants.hpp
    session/view_presets.cpp session/view_presets.hpp
  DEPS fv_core fv_doc fv_scene fv_world fv_plants
  PRIVATE_DEPS fv_daz fv_io nvpro2::nvutils)
fv_test(session SOURCES session/tests/animation_test.cpp session/tests/cameras_test.cpp session/tests/draw_test.cpp session/tests/materials_test.cpp session/tests/orbit_camera_test.cpp session/tests/plants_test.cpp session/tests/selection_test.cpp session/tests/session_test.cpp session/tests/sky_test.cpp session/tests/pose_test.cpp session/tests/props_test.cpp session/tests/view_presets_test.cpp session/tests/walk_test.cpp session/tests/wardrobe_test.cpp session/tests/weather_test.cpp session/tests/world_test.cpp DEPS fv_session fv_io fv_daz nlohmann_json)
