# The Qt app: the window, its panels, and the viewport the engine draws into.

qt_add_executable(figure_viewer WIN32
  main.cpp
  click.hpp
  controls.cpp controls.hpp
  folders.cpp folders.hpp
  image_saver.cpp image_saver.hpp
  library_cards.cpp library_cards.hpp
  library_dock.cpp library_dock.hpp
  light_presets.cpp light_presets.hpp
  main_window.cpp main_window.hpp
  morph_list.cpp morph_list.hpp
  morphs_panel.cpp morphs_panel.hpp
  pose_bones.cpp pose_bones.hpp
  pose_list.cpp pose_list.hpp
  pose_panel.cpp pose_panel.hpp
  render_panel.cpp render_panel.hpp
  scene_panel.cpp scene_panel.hpp
  section.cpp section.hpp
  sidebar.cpp sidebar.hpp
  stage_panels.cpp stage_panels.hpp
  thumbnails.cpp thumbnails.hpp
  viewport_widget.cpp viewport_widget.hpp)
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
  SOURCES tests/click_test.cpp tests/controls_test.cpp tests/light_presets_test.cpp tests/morph_list_test.cpp tests/pose_bones_test.cpp tests/pose_list_test.cpp click.hpp controls.cpp controls.hpp folders.cpp folders.hpp light_presets.cpp light_presets.hpp morph_list.cpp morph_list.hpp pose_bones.cpp pose_bones.hpp pose_list.cpp pose_list.hpp
  DEPS Qt6::Widgets fv_scene fv_daz)
if(TARGET fv_app_tests)
  target_include_directories(fv_app_tests PRIVATE "${CMAKE_SOURCE_DIR}")
  add_dependencies(fv_app_tests figure_viewer)
endif()
