add_library(chaoszip_platform STATIC instance.cpp security.cpp)
add_library(chaoszip::platform ALIAS chaoszip_platform)
target_include_directories(chaoszip_platform PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(chaoszip_platform PUBLIC user32 advapi32)
