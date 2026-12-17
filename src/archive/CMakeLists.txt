add_library(chaoszip_archive STATIC guids.cpp io.cpp open.cpp extract.cpp update.cpp progress.cpp safe_path.cpp)
add_library(chaoszip::archive ALIAS chaoszip_archive)
target_include_directories(chaoszip_archive PUBLIC "${PROJECT_SOURCE_DIR}/src" PRIVATE "${SEVENZIP_SOURCE_DIR}/CPP")
target_link_libraries(chaoszip_archive PUBLIC ole32 oleaut32 uuid)
