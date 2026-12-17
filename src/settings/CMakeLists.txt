add_library(chaoszip_settings STATIC appearance.cpp hotkeys.cpp config.cpp session.cpp)
add_library(chaoszip::settings ALIAS chaoszip_settings)
target_include_directories(chaoszip_settings PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(chaoszip_settings PUBLIC chaoszip::platform ole32 user32 chaoszip::i18n)
