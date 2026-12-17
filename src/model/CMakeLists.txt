add_library(chaoszip_model STATIC browser.cpp workspace.cpp task.cpp export.cpp quick_archive.cpp)
add_library(chaoszip::model ALIAS chaoszip_model)
target_include_directories(chaoszip_model PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(chaoszip_model PUBLIC chaoszip::archive)
