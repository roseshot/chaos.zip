include(FetchContent)
set(SEVENZIP_SOURCE_DIR "" CACHE PATH "Optional matching official 7-Zip source tree")
set(SEVENZIP_SOURCE_URL "https://github.com/ip7z/7zip/releases/download/26.06/7z2606-src.tar.xz" CACHE STRING "Official source archive URL")
set(SEVENZIP_SOURCE_SHA256 "a4e374c8f864f51df48c2cfd0e1413ec3b2ea030deae852d6a655402ebb61ac4" CACHE STRING "SHA-256 of source archive")
set(SEVENZIP_DLL "" CACHE FILEPATH "Matching architecture official 7z.dll")
if(NOT SEVENZIP_SOURCE_DIR)
  FetchContent_Declare(sevenzip
    URL "${SEVENZIP_SOURCE_URL}"
    URL_HASH "SHA256=${SEVENZIP_SOURCE_SHA256}"
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR chaoszip_headers_only)
  FetchContent_MakeAvailable(sevenzip)
  set(SEVENZIP_SOURCE_DIR "${sevenzip_SOURCE_DIR}")
endif()
if(NOT EXISTS "${SEVENZIP_SOURCE_DIR}/CPP/7zip/Archive/IArchive.h")
  message(FATAL_ERROR "Invalid 7-Zip source directory")
endif()
