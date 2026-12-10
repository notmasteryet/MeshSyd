# MeshSyd host side: companion-protocol client + tools (Linux, macOS; Android NDK later).
cmake_minimum_required(VERSION 3.16)
project(meshsyd_host CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra)

add_library(meshsyd_companion STATIC companion/Framer.cpp companion/Client.cpp)
target_include_directories(meshsyd_companion PUBLIC companion)

if(UNIX)
  add_library(meshsyd_posix STATIC platform/posix/SerialPort.cpp platform/posix/TcpSocket.cpp)
  target_link_libraries(meshsyd_posix PUBLIC meshsyd_companion)
  add_executable(meshsyd-cli tools/meshsyd_cli.cpp)
  target_link_libraries(meshsyd-cli meshsyd_posix)
endif()

enable_testing()
add_executable(test_client tests/test_client.cpp)
target_link_libraries(test_client meshsyd_companion)
add_test(NAME client COMMAND test_client)

# ---- Desktop app: MeshSyd's LVGL UI (CYD view) on SDL2, talking to a node over USB ----
option(MESHSYD_DESKTOP "Build the SDL2 desktop app" ON)
find_package(SDL2 QUIET)
if(MESHSYD_DESKTOP AND SDL2_FOUND AND UNIX)
  include(FetchContent)
  # sources only (SOURCE_SUBDIR that doesn't exist = don't add LVGL's own CMake); built below with ui/lv_conf.h
  FetchContent_Declare(lvgl URL https://github.com/lvgl/lvgl/archive/refs/tags/v8.3.11.tar.gz
                       SOURCE_SUBDIR no-cmake)
  FetchContent_MakeAvailable(lvgl)
  enable_language(C)
  set(MESHSYD_UI ${CMAKE_CURRENT_SOURCE_DIR}/../ui)
  set(MESHSYD_COMPAT ${CMAKE_CURRENT_SOURCE_DIR}/compat)

  file(GLOB_RECURSE LVGL_SRC ${lvgl_SOURCE_DIR}/src/*.c)
  add_library(lvgl_meshsyd STATIC ${LVGL_SRC})
  target_compile_definitions(lvgl_meshsyd PUBLIC LV_CONF_INCLUDE_SIMPLE MESHSYD_QR)   # QR: big screens only
  target_include_directories(lvgl_meshsyd PUBLIC ${MESHSYD_COMPAT} ${MESHSYD_UI} ${lvgl_SOURCE_DIR})
  target_compile_options(lvgl_meshsyd PRIVATE -w)

  # CYD fonts + 2x/3x fonts and the density module (ui/fonts/hd: desktop/Android only)
  # TLS for the MQTT feed (mqtts://, wss://): mbedTLS, built here (same on Android)
  set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(mbedtls URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.2/mbedtls-3.6.2.tar.bz2)
  FetchContent_MakeAvailable(mbedtls)

  file(GLOB MESHSYD_FONTS ${MESHSYD_UI}/fonts/*.c ${MESHSYD_UI}/fonts/hd/*.c ${MESHSYD_UI}/fonts/hd/*.cpp)
  add_executable(meshsyd-desktop
    app/main_sdl.cpp
    compat/HostMesh.cpp
    mqtt/MqttFeed.cpp
    mqtt/SecureStream.cpp
    ${MESHSYD_UI}/MeshSydCore.cpp
    ${MESHSYD_UI}/UITask.cpp
    ${MESHSYD_FONTS})
  # compat/ first: host versions of Arduino.h, MeshCore.h, MyMesh.h, target.h ...
  target_include_directories(meshsyd-desktop BEFORE PRIVATE ${MESHSYD_COMPAT} ${MESHSYD_UI} platform/posix mqtt)
  target_compile_definitions(meshsyd-desktop PRIVATE MESHSYD_HOST CYD_LVGL MESHSYD_DPI MESHSYD_MAX_W=4096 PIN_LED_R=4 PIN_LED_G=17 PIN_LED_B=16)
  set_source_files_properties(${MESHSYD_UI}/MeshSydCore.cpp ${MESHSYD_UI}/UITask.cpp PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter;-Wno-missing-field-initializers;-Wno-sign-compare")
  target_compile_options(meshsyd-desktop PRIVATE -Wno-unused-parameter)
  target_link_libraries(meshsyd-desktop meshsyd_posix lvgl_meshsyd SDL2::SDL2 mbedtls mbedx509 mbedcrypto)
elseif(MESHSYD_DESKTOP)
  message(STATUS "SDL2 not found: skipping meshsyd-desktop")
endif()
