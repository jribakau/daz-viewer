# The Qt app: the window, its panels, and the viewport the engine draws into.

qt_add_executable(figure_viewer WIN32
  main.cpp
  main_window.cpp main_window.hpp
  render_panel.cpp render_panel.hpp
  section.cpp section.hpp
  sidebar.cpp sidebar.hpp
  viewport_widget.cpp viewport_widget.hpp)
fv_target_defaults(figure_viewer)
target_link_libraries(figure_viewer PRIVATE Qt6::Widgets fv_render fv_session)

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
