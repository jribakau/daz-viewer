# The Qt app: the window, its panels, and the viewport the engine draws into.

qt_add_executable(figure_viewer WIN32
  main.cpp
  click.hpp
  controls.cpp controls.hpp
  display_legend.cpp display_legend.hpp
  display_menu.cpp display_menu.hpp
  drag_steps.cpp drag_steps.hpp
  folders.cpp folders.hpp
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
  pose_bones.cpp pose_bones.hpp
  pose_list.cpp pose_list.hpp
  pose_panel.cpp pose_panel.hpp
  prop_tree.cpp prop_tree.hpp
  readout_text.cpp readout_text.hpp
  render_panel.cpp render_panel.hpp
  scene_panel.cpp scene_panel.hpp
  section.cpp section.hpp
  sidebar.cpp sidebar.hpp
  stage_panels.cpp stage_panels.hpp
  thumbnails.cpp thumbnails.hpp
  turntable.cpp turntable.hpp
  view_cameras.cpp view_cameras.hpp
  viewport_overlays.cpp viewport_overlays.hpp
  viewport_widget.cpp viewport_widget.hpp
  wardrobe_list.cpp wardrobe_list.hpp
  wardrobe_panel.cpp wardrobe_panel.hpp)
fv_target_defaults(figure_viewer)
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
  SOURCES tests/click_test.cpp tests/controls_test.cpp tests/display_legend_test.cpp tests/library_images_test.cpp tests/light_fields_test.cpp
    tests/light_presets_test.cpp tests/material_values_test.cpp
    tests/model_exporter_test.cpp tests/morph_list_test.cpp tests/pose_bones_test.cpp tests/pose_list_test.cpp tests/readout_text_test.cpp
    tests/wardrobe_list_test.cpp
    click.hpp controls.cpp controls.hpp display_legend.cpp display_legend.hpp
    folders.cpp folders.hpp library_images.cpp library_images.hpp light_fields.cpp light_fields.hpp light_presets.cpp light_presets.hpp
    material_values.cpp material_values.hpp
    model_exporter.cpp model_exporter.hpp morph_list.cpp morph_list.hpp pose_bones.cpp pose_bones.hpp pose_list.cpp pose_list.hpp
    readout_text.cpp readout_text.hpp wardrobe_list.cpp wardrobe_list.hpp
  DEPS Qt6::Widgets fv_core fv_daz fv_doc fv_io fv_scene fv_session nvpro2::nvutils)
if(TARGET fv_app_tests)
  target_include_directories(fv_app_tests PRIVATE "${CMAKE_SOURCE_DIR}")
  add_dependencies(fv_app_tests figure_viewer)
endif()
