set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Older CMake compiler tables may not advertise C++26 even when MSVC supports latest.
# In that case select the same preview mode explicitly, not a lower standard.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  unset(CMAKE_CXX_STANDARD)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/std:c++latest>)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00)
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
endif()
# Harden first-party code; do not modify the upstream official engine binary.
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/GS> $<$<COMPILE_LANGUAGE:CXX>:/guard:cf>)
add_link_options(/GUARD:CF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT)
# CET shadow stack marking is an x64 linker feature, not an ARM64 flag.
if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64" OR CMAKE_GENERATOR_PLATFORM STREQUAL "x64")
  add_link_options(/CETCOMPAT)
endif()
