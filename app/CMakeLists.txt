# The Qt app: the window, its panels, and the viewport the engine draws into.

qt_add_executable(figure_viewer WIN32
  main.cpp
  animation_panel.cpp animation_panel.hpp
  click.hpp
  command_palette.cpp command_palette.hpp
  command_search.cpp command_search.hpp
  controls.cpp controls.hpp
  crash_log.cpp crash_log.hpp
  display_legend.cpp display_legend.hpp
  display_menu.cpp display_menu.hpp
  drag_steps.cpp drag_steps.hpp
  folders.cpp folders.hpp
  frame_sequence.cpp frame_sequence.hpp
  image_render.cpp image_render.hpp
  image_saver.cpp image_saver.hpp
  library_cards.cpp library_cards.hpp
  library_dock.cpp library_dock.hpp
  light_fields.cpp light_fields.hpp
  light_presets.cpp light_presets.hpp
  library_images.cpp library_images.hpp
  main_window.cpp main_window.hpp
  material_panel.cpp material_panel.hpp
  material_values.cpp material_values.hpp
  model_exporter.cpp model_exporter.hpp
  morph_list.cpp morph_list.hpp
  morphs_panel.cpp morphs_panel.hpp
  notice_list.cpp notice_list.hpp
  notices.cpp notices.hpp
  picture_sizes.cpp picture_sizes.hpp
  planet_map.cpp planet_map.hpp
  pose_bones.cpp pose_bones.hpp
  pose_list.cpp pose_list.hpp
  pose_panel.cpp pose_panel.hpp
  preferences.cpp preferences.hpp
  prop_tree.cpp prop_tree.hpp
  readout_text.cpp readout_text.hpp
  render_panel.cpp render_panel.hpp
  scene_panel.cpp scene_panel.hpp
  section.cpp section.hpp
  sidebar.cpp sidebar.hpp
  sky_compare.cpp sky_compare.hpp
  sky_controls.cpp sky_controls.hpp
  stage_panels.cpp stage_panels.hpp
  still_sequence.cpp still_sequence.hpp
  sun_dial.cpp sun_dial.hpp
  thumbnails.cpp thumbnails.hpp
  timeline.cpp timeline.hpp
  turntable.cpp turntable.hpp
  view_cameras.cpp view_cameras.hpp
  viewport_overlays.cpp viewport_overlays.hpp
  viewport_widget.cpp viewport_widget.hpp
  wardrobe_list.cpp wardrobe_list.hpp
  wardrobe_panel.cpp wardrobe_panel.hpp
  weather_controls.cpp weather_controls.hpp
  walk_smoke.cpp walk_smoke.hpp
  weather_smoke.cpp weather_smoke.hpp
  physics_panel.cpp physics_panel.hpp
  world_panel.cpp world_panel.hpp world_plants.cpp kit_download.cpp kit_download.hpp)
fv_target_defaults(figure_viewer)
# a map of the exe's functions, which names the frames a crash's log lists (app/crash_log.*)
if(MSVC)
  target_link_options(figure_viewer PRIVATE /MAP)
endif()
target_link_libraries(figure_viewer PRIVATE Qt6::Widgets fv_daz fv_io fv_library fv_render fv_session)

# DLSS Ray Reconstruction's DLL beside the exe, where NGX looks for it
add_custom_command(TARGET figure_viewer POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${FV_DLSS_RR_DLLS} "$<TARGET_FILE_DIR:figure_viewer>"
  COMMENT "Putting DLSS Ray Reconstruction beside figure_viewer"
  VERBATIM)

# Qt's DLLs and its Windows platform plugin beside the exe, so it starts from the build folder
find_program(FV_WINDEPLOYQT windeployqt HINTS "${FV_QT_DIR}/bin" NO_DEFAULT_PATH REQUIRED)
add_custom_command(TARGET figure_viewer POST_BUILD
  COMMAND "${FV_WINDEPLOYQT}" --no-translations --no-system-d3d-compiler --no-opengl-sw
          --no-compiler-runtime --verbose 0 "$<TARGET_FILE:figure_viewer>"
  COMMENT "Putting the Qt runtime beside figure_viewer"
  VERBATIM)

# The app's widgets, never shown: Qt's DLLs are those put beside figure_viewer, in the same folder
fv_test(app
  SOURCES tests/click_test.cpp tests/command_search_test.cpp tests/controls_test.cpp tests/display_legend_test.cpp tests/library_images_test.cpp
    tests/light_fields_test.cpp tests/light_presets_test.cpp tests/material_values_test.cpp tests/model_exporter_test.cpp
    tests/morph_list_test.cpp tests/notices_test.cpp tests/picture_sizes_test.cpp tests/pose_bones_test.cpp tests/pose_list_test.cpp
    tests/preferences_test.cpp tests/readout_text_test.cpp tests/sky_hint_test.cpp tests/sun_dial_test.cpp tests/timeline_test.cpp
    tests/wardrobe_list_test.cpp tests/weather_controls_test.cpp
    click.hpp command_search.cpp command_search.hpp controls.cpp controls.hpp display_legend.cpp display_legend.hpp
    folders.cpp folders.hpp library_images.cpp library_images.hpp light_fields.cpp light_fields.hpp light_presets.cpp light_presets.hpp
    material_values.cpp material_values.hpp
    model_exporter.cpp model_exporter.hpp morph_list.cpp morph_list.hpp notice_list.cpp notice_list.hpp notices.cpp notices.hpp
    picture_sizes.cpp picture_sizes.hpp viewport_overlays.cpp viewport_overlays.hpp viewport_widget.cpp viewport_widget.hpp
    pose_bones.cpp pose_bones.hpp pose_list.cpp pose_list.hpp preferences.cpp preferences.hpp
    readout_text.cpp readout_text.hpp sky_controls.cpp sky_controls.hpp sun_dial.cpp sun_dial.hpp timeline.cpp timeline.hpp
    wardrobe_list.cpp wardrobe_list.hpp section.cpp section.hpp weather_controls.cpp weather_controls.hpp physics_panel.cpp physics_panel.hpp
  DEPS Qt6::Widgets fv_core fv_daz fv_doc fv_io fv_render fv_scene fv_session nvpro2::nvutils)
if(TARGET fv_app_tests)
  target_include_directories(fv_app_tests PRIVATE "${CMAKE_SOURCE_DIR}")
  add_dependencies(fv_app_tests figure_viewer)
endif()
