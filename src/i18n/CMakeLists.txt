add_library(chaoszip_i18n STATIC i18n.cpp)
add_library(chaoszip::i18n ALIAS chaoszip_i18n)
target_include_directories(chaoszip_i18n PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(chaoszip_i18n PUBLIC user32)
