cmake_minimum_required(VERSION 3.27)
project(chusandrpc VERSION 0.1.0 LANGUAGES CXX)

include(CheckIPOSupported)

option(STATIC_MSVC_RUNTIME "Static link MSVC runtime" OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
if (STATIC_MSVC_RUNTIME)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

check_ipo_supported(RESULT IPO_SUPPORTED)
if (IPO_SUPPORTED)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif ()

if (NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "chusandrpc requires an MSVC Win32 build (-A Win32)")
endif()

include(FetchContent)
FetchContent_Declare(picojson GIT_REPOSITORY https://github.com/kazuho/picojson.git GIT_TAG 25fc213cca61ea22b3c2e4db8def9927562ba5f7)
FetchContent_Declare(directxtex GIT_REPOSITORY https://github.com/microsoft/DirectXTex.git GIT_TAG 9260384a375e0b39e7b22c8c67fd0d060f0c948a)
set(BUILD_TOOLS OFF)
set(BUILD_SAMPLE OFF)
set(BUILD_DX11 OFF)
set(BUILD_DX12 OFF)
set(BC_USE_OPENMP OFF)
FetchContent_MakeAvailable(picojson directxtex)
add_library(picojson_headers INTERFACE)
target_include_directories(picojson_headers SYSTEM INTERFACE "${picojson_SOURCE_DIR}")

add_library(chusandrpc SHARED chusandrpc/hook.cpp chusandrpc/detection.cpp chusandrpc/presence.cpp chusandrpc/artwork.cpp)
target_compile_definitions(chusandrpc PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_compile_options(chusandrpc PRIVATE /W4 /utf-8)
target_link_libraries(chusandrpc PRIVATE xmllite shlwapi winhttp ole32 windowscodecs DirectXTex picojson_headers)
set_property(TARGET chusandrpc APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/chusandrpc.ini")
add_custom_command(TARGET chusandrpc POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
  "${CMAKE_CURRENT_SOURCE_DIR}/chusandrpc.ini" "$<TARGET_FILE_DIR:chusandrpc>/chusandrpc.example.ini")