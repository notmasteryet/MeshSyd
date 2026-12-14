cmake_minimum_required(VERSION 3.18)
project(meshsyd_android C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(HOST ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(UI ${HOST}/../ui)
set(COMPAT ${HOST}/compat)

# SDL2 from the pinned submodule (its Java glue is compiled from the same checkout)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory(${HOST}/third_party/SDL ${CMAKE_BINARY_DIR}/SDL)

include(FetchContent)
FetchContent_Declare(lvgl URL https://github.com/lvgl/lvgl/archive/refs/tags/v8.3.11.tar.gz
                     SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(lvgl)
file(GLOB_RECURSE LVGL_SRC ${lvgl_SOURCE_DIR}/src/*.c)
add_library(lvgl_meshsyd STATIC ${LVGL_SRC})
target_compile_definitions(lvgl_meshsyd PUBLIC LV_CONF_INCLUDE_SIMPLE MESHSYD_QR)   # QR: big screens only
target_include_directories(lvgl_meshsyd PUBLIC ${COMPAT} ${UI} ${lvgl_SOURCE_DIR})
target_compile_options(lvgl_meshsyd PRIVATE -w)

# TLS for the MQTT feed (mqtts://, wss://)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(mbedtls URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.2/mbedtls-3.6.2.tar.bz2)
FetchContent_MakeAvailable(mbedtls)

file(GLOB FONTS ${UI}/fonts/*.c ${UI}/fonts/hd/*.c ${UI}/fonts/hd/*.cpp)   # hd: 2x/3x fonts + density
# SDLActivity loads the last library in getLibraries(): "main"
file(GLOB UI_SRC CONFIGURE_DEPENDS ${UI}/core/*.cpp ${UI}/touch/*.cpp)
add_library(main SHARED
    ${HOST}/app/main_sdl.cpp
    ${HOST}/app/Pictures.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/main/cpp/android_glue.cpp
    ${COMPAT}/HostMesh.cpp
    ${HOST}/mqtt/MqttFeed.cpp
    ${HOST}/mqtt/SecureStream.cpp
    ${HOST}/companion/Client.cpp
    ${HOST}/companion/Framer.cpp
    ${HOST}/companion/Console.cpp
    ${HOST}/platform/posix/SerialPort.cpp
    ${HOST}/platform/posix/TcpSocket.cpp
    ${UI_SRC}
    ${FONTS})
target_include_directories(main BEFORE PRIVATE ${COMPAT} ${UI} ${HOST}/companion ${HOST}/platform/posix ${HOST}/mqtt)
target_compile_definitions(main PRIVATE MESHSYD_HOST CYD_LVGL MESHSYD_DPI MESHSYD_MAX_W=4096 PIN_LED_R=4 PIN_LED_G=17 PIN_LED_B=16)
target_compile_options(main PRIVATE -Wno-unused-parameter)
target_link_libraries(main SDL2 lvgl_meshsyd mbedtls mbedx509 mbedcrypto log android)
