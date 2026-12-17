add_library(chaoszip_ui STATIC state.cpp window.cpp window_controls.cpp render_resources.cpp text_render.cpp presentation.cpp file_list.cpp dialogs.cpp settings_dialogs.cpp
  workspace.cpp operations.cpp commands.cpp jobs.cpp drag_out.cpp shell_settings.cpp quick_actions.cpp)
add_library(chaoszip::ui ALIAS chaoszip_ui)
target_include_directories(chaoszip_ui PUBLIC "${PROJECT_SOURCE_DIR}/src" PRIVATE "${PROJECT_SOURCE_DIR}/resources")
target_link_libraries(chaoszip_ui PUBLIC chaoszip::model chaoszip::settings chaoszip::platform
  comctl32 shell32 d2d1 dwrite dwmapi windowsapp)
