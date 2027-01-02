# MeshSyd host side: companion-protocol client + tools (Linux, macOS; Android NDK later).
cmake_minimum_required(VERSION 3.16)
project(meshsyd_host CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra)

add_library(meshsyd_companion STATIC companion/Framer.cpp companion/Client.cpp companion/Console.cpp)
target_include_directories(meshsyd_companion PUBLIC companion)

if(UNIX AND NOT EMSCRIPTEN)
  add_library(meshsyd_posix STATIC platform/posix/SerialPort.cpp platform/posix/TcpSocket.cpp)
  target_link_libraries(meshsyd_posix PUBLIC meshsyd_companion)
  add_executable(meshsyd-cli tools/meshsyd_cli.cpp)
  target_link_libraries(meshsyd-cli meshsyd_posix)
endif()

enable_testing()
add_executable(test_client tests/test_client.cpp)
target_link_libraries(test_client meshsyd_companion)
add_test(NAME client COMMAND test_client)
add_executable(test_console tests/test_console.cpp)
target_link_libraries(test_console meshsyd_companion)
add_test(NAME console COMMAND test_console)
add_executable(test_speech tests/test_speech.cpp)
add_test(NAME speech COMMAND test_speech)

# ---- Desktop app: MeshSyd's LVGL UI (CYD view) on SDL2, talking to a node over USB ----
option(MESHSYD_DESKTOP "Build the SDL2 desktop app" ON)
if(NOT EMSCRIPTEN)
  find_package(SDL2 QUIET)
endif()
# EMSCRIPTEN: the same app as a web page (emcmake cmake -B build-web; host/web/ holds the page and the link)
if(EMSCRIPTEN OR (MESHSYD_DESKTOP AND SDL2_FOUND AND UNIX))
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
  # TLS for the MQTT feed (mqtts://, wss://): mbedTLS, built here (same on Android). Web: only its crypto
  # (SHA-256, base64); the browser does TLS itself.
  set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(mbedtls URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.2/mbedtls-3.6.2.tar.bz2)
  FetchContent_MakeAvailable(mbedtls)

  file(GLOB MESHSYD_FONTS ${MESHSYD_UI}/fonts/*.c ${MESHSYD_UI}/fonts/hd/*.c ${MESHSYD_UI}/fonts/hd/*.cpp)
  file(GLOB MESHSYD_UI_SRC CONFIGURE_DEPENDS ${MESHSYD_UI}/core/*.cpp ${MESHSYD_UI}/touch/*.cpp)
  add_executable(meshsyd-desktop
    app/main_sdl.cpp
    app/Pictures.cpp app/OfflineMapFile.cpp
    compat/HostMesh.cpp
    mqtt/MqttFeed.cpp
    mqtt/SecureStream.cpp
    mqtt/Coop.cpp
    ${MESHSYD_UI_SRC}
    ${MESHSYD_FONTS})
  # compat/ first: host versions of Arduino.h, MeshCore.h, MyMesh.h, target.h ...
  target_include_directories(meshsyd-desktop BEFORE PRIVATE ${MESHSYD_COMPAT} ${MESHSYD_UI} platform/posix mqtt)
  target_compile_definitions(meshsyd-desktop PRIVATE MESHSYD_HOST CYD_LVGL MESHSYD_DPI MESHSYD_MAX_W=4096 PIN_LED_R=4 PIN_LED_G=17 PIN_LED_B=16)
  if(NOT EMSCRIPTEN AND NOT ANDROID)
    target_compile_definitions(meshsyd-desktop PRIVATE MESHSYD_OFFLINE_MAP)   # experimental: MESHSYD_MAP=<file.msmap>
  endif()
  set_source_files_properties(${MESHSYD_UI_SRC} PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter;-Wno-missing-field-initializers;-Wno-sign-compare")
  target_compile_options(meshsyd-desktop PRIVATE -Wno-unused-parameter)
  if(EMSCRIPTEN)
    # meshsyd-web.html/.js/.wasm; the page shell and the link (Web Serial, Web Bluetooth) are in web/
    set_target_properties(meshsyd-desktop PROPERTIES OUTPUT_NAME meshsyd-web SUFFIX ".js")
    target_compile_options(meshsyd-desktop PRIVATE -sUSE_SDL=2)
    target_compile_options(lvgl_meshsyd PRIVATE -sUSE_SDL=2)
    target_link_libraries(meshsyd-desktop meshsyd_companion lvgl_meshsyd mbedcrypto)
    target_sources(meshsyd-desktop PRIVATE platform/posix/TcpSocket.cpp platform/posix/SerialPort.cpp)
    # JSPI (WebAssembly JS Promise Integration: Chrome/Edge 137+, Firefox 153+): main and the MQTT feed's tasks
    # (mqtt/Coop.cpp) suspend while the browser runs; meshsyd_coop_run starts a task.
    target_link_options(meshsyd-desktop PRIVATE -sUSE_SDL=2 -sJSPI -sJSPI_EXPORTS=meshsyd_coop_run
      -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=1048576 -sINVOKE_RUN=0 -sMODULARIZE=0 -lidbfs.js
      -sEXPORTED_FUNCTIONS=_main,_malloc,_free,_meshsyd_web_rx,_meshsyd_web_choose,_meshsyd_web_debug,_meshsyd_ws_event,_meshsyd_coop_run,_meshsyd_web_paste,_meshsyd_web_copy,_meshsyd_web_pictures_changed,_meshsyd_web_back
      -sEXPORTED_RUNTIME_METHODS=callMain,FS,HEAPU8,UTF8ToString
      -sENVIRONMENT=web)
    # build-web/site: the page, ready to serve (python3 -m http.server -d build-web/site)
    add_custom_command(TARGET meshsyd-desktop POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/web ${CMAKE_BINARY_DIR}/site
      COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE_DIR:meshsyd-desktop>/meshsyd-web.js
              $<TARGET_FILE_DIR:meshsyd-desktop>/meshsyd-web.wasm ${CMAKE_BINARY_DIR}/site/)
  else()
    target_link_libraries(meshsyd-desktop meshsyd_posix lvgl_meshsyd SDL2::SDL2 mbedtls mbedx509 mbedcrypto)
  endif()
  # The handheld variant (Anbernic RG35XX, muOS: rg35xx/build.sh cross-builds it) as a desktop test build:
  # D-pad navigation on the keyboard (arrows, Enter, Backspace, Tab). cmake -DMESHSYD_HANDHELD_TEST=ON
  option(MESHSYD_HANDHELD_TEST "Build the desktop app as the handheld variant" OFF)
  if(MESHSYD_HANDHELD_TEST AND NOT EMSCRIPTEN)
    target_compile_definitions(meshsyd-desktop PRIVATE MESHSYD_HANDHELD)
    target_sources(meshsyd-desktop PRIVATE platform/linux/UsbCdcPort.cpp)
    target_include_directories(meshsyd-desktop PRIVATE platform/linux)
  endif()
elseif(MESHSYD_DESKTOP)
  message(STATUS "SDL2 not found: skipping meshsyd-desktop")
endif()
