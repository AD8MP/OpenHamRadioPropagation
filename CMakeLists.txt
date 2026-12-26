cmake_minimum_required(VERSION 3.16)
project(OHRP VERSION 1.9.2 LANGUAGES C CXX)

# Open Ham Radio Propagation: sky wave, ground wave and line of sight in one
# native program. Standard C++17; the only platform-specific code lives in
# src/platform/ (HTTPS downloads, opening links, folders).

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
  # sources are UTF-8; link the C runtime statically so OHRP.exe stands alone
  add_compile_options(/utf-8 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# ---- GLFW (vendored, static) ----
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
if(UNIX AND NOT APPLE)
  set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
endif()
add_subdirectory(third_party/glfw EXCLUDE_FROM_ALL)

# ---- Dear ImGui (vendored) ----
set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC
  ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp ${IMGUI_DIR}/imgui_demo.cpp
  ${IMGUI_DIR}/imgui_impl_glfw.cpp ${IMGUI_DIR}/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${IMGUI_DIR})
target_link_libraries(imgui PUBLIC glfw)
find_package(OpenGL REQUIRED)
target_link_libraries(imgui PUBLIC OpenGL::GL)

# ---- embedded data files (coastlines etc.) ----
file(GLOB OHRP_DATA ${CMAKE_SOURCE_DIR}/resources/data/*)
set(EMBED_CPP ${CMAKE_BINARY_DIR}/embedded_data.cpp)
add_custom_command(
  OUTPUT ${EMBED_CPP}
  COMMAND ${CMAKE_COMMAND} -DOUT=${EMBED_CPP} -DDIR=${CMAKE_SOURCE_DIR}/resources/data -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  DEPENDS ${OHRP_DATA} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
  COMMENT "Embedding data files")

# ---- core library: all the propagation math, no GUI, no OS calls ----
add_library(ohrp_core STATIC
  src/core/geo.cpp src/core/ionomap.cpp src/core/skywave.cpp src/core/groundwave.cpp src/core/los.cpp)
target_include_directories(ohrp_core PUBLIC src third_party)

# ---- the program ----
set(OHRP_SOURCES
  src/main.cpp src/app.cpp
  src/ui/common.cpp src/ui/tilemap.cpp src/ui/fetch.cpp src/ui/coast.cpp
  src/ui/skywave_ui.cpp src/ui/groundwave_ui.cpp src/ui/los_ui.cpp src/ui/help.cpp
  src/ui/stb_impl.cpp src/ui/setups.cpp src/ui/splash.cpp src/ui/dem.cpp src/ui/maps.cpp
  ${EMBED_CPP})
if(WIN32)
  list(APPEND OHRP_SOURCES src/platform/platform_win.cpp resources/ohrp.rc)
else()
  list(APPEND OHRP_SOURCES src/platform/platform_posix.cpp)
endif()
add_executable(OHRP ${OHRP_SOURCES})
target_link_libraries(OHRP PRIVATE ohrp_core imgui)
target_compile_definitions(OHRP PRIVATE OHRP_VERSION="${PROJECT_VERSION}")

if(WIN32)
  set_target_properties(OHRP PROPERTIES WIN32_EXECUTABLE ON)
  target_link_libraries(OHRP PRIVATE winhttp shell32 ole32 uuid)
  if(MINGW)
    # one self-contained .exe: no libstdc++/libgcc/winpthread DLLs needed
    target_link_options(OHRP PRIVATE -static -static-libgcc -static-libstdc++ -s)
  endif()
else()
  # libcurl is loaded at run time (dlopen); only its header is needed to build.
  find_path(CURL_INCLUDE_DIR curl/curl.h REQUIRED)
  find_package(Threads REQUIRED)
  target_include_directories(OHRP PRIVATE ${CURL_INCLUDE_DIR})
  target_link_libraries(OHRP PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # one portable binary: C++ runtime built in, runs on glibc 2.34 and newer
    target_sources(OHRP PRIVATE src/platform/glibc_compat.c)
    target_compile_options(OHRP PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-include ${CMAKE_SOURCE_DIR}/src/platform/glibc_compat.h>)
    target_compile_options(ohrp_core PRIVATE -include ${CMAKE_SOURCE_DIR}/src/platform/glibc_compat.h)
    target_compile_options(imgui PRIVATE -include ${CMAKE_SOURCE_DIR}/src/platform/glibc_compat.h)
    target_compile_options(glfw PRIVATE -include ${CMAKE_SOURCE_DIR}/src/platform/glibc_compat.h)
    target_link_options(OHRP PRIVATE -static-libstdc++)
  endif()
endif()

# ---- tests for the math (no GUI) ----
option(OHRP_TESTS "Build the core tests" ON)
if(OHRP_TESTS)
  add_executable(ohrp_tests tests/core_tests.cpp)
  target_link_libraries(ohrp_tests PRIVATE ohrp_core)
  target_compile_definitions(ohrp_tests PRIVATE OHRP_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  enable_testing()
  add_test(NAME core COMMAND ohrp_tests)
endif()
