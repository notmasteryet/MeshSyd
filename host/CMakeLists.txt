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
  add_library(meshsyd_posix STATIC platform/posix/SerialPort.cpp)
  target_link_libraries(meshsyd_posix PUBLIC meshsyd_companion)
  add_executable(meshsyd-cli tools/meshsyd_cli.cpp)
  target_link_libraries(meshsyd-cli meshsyd_posix)
endif()

enable_testing()
add_executable(test_client tests/test_client.cpp)
target_link_libraries(test_client meshsyd_companion)
add_test(NAME client COMMAND test_client)
