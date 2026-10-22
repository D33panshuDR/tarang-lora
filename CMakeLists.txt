cmake_minimum_required(VERSION 3.20)
project(tarang_tui VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(TARANG_BUILD_TUI "Build the FTXUI terminal application" ON)
option(TARANG_BUILD_TOOLS "Build the tarang_cli command-line tool" ON)
option(TARANG_BUILD_TESTS "Build the unit tests" ON)

set(TARANG_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)

include(FetchContent)

if(TARANG_BUILD_TESTS)
  include(CTest)
  find_package(GTest QUIET)
  if(NOT GTest_FOUND)
    FetchContent_Declare(
      googletest
      GIT_REPOSITORY https://github.com/google/googletest.git
      GIT_TAG v1.15.2
      GIT_SHALLOW TRUE
    )
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
  endif()
endif()

add_subdirectory(core)

if(TARANG_BUILD_TOOLS)
  add_executable(tarang_cli tools/tarang_cli.cpp)
  target_link_libraries(tarang_cli PRIVATE tarang::core)
  target_compile_options(tarang_cli PRIVATE ${TARANG_WARNINGS})
endif()

if(TARANG_BUILD_TUI)
  FetchContent_Declare(
    ftxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
    GIT_TAG v5.0.0
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(ftxui)
  add_subdirectory(tui)
endif()

if(TARANG_BUILD_TESTS)
  add_subdirectory(tests)
endif()
