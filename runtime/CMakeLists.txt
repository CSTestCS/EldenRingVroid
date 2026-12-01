cmake_minimum_required(VERSION 3.20)
project(er_vroid LANGUAGES CXX)

# one static MSVC runtime for every target (the DLL must not depend on the VC++ redistributable)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ERVROID_BUILD_TESTS "Build the core unit tests" ON)
option(ERVROID_BUILD_DLL "Build the Windows mod DLL (needs Windows or MinGW)" ${WIN32})

add_library(ervroid_core STATIC
  core/src/json.cpp
  core/src/skeleton.cpp
  core/src/retarget.cpp
  core/src/ik.cpp
  core/src/springbone.cpp
  core/src/appearance.cpp
  core/src/avatar.cpp
)
target_include_directories(ervroid_core PUBLIC core/include)
if(MSVC)
  target_compile_options(ervroid_core PRIVATE /W4)
else()
  target_compile_options(ervroid_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(ERVROID_BUILD_TESTS)
  enable_testing()
  add_executable(ervroid_tests tests/test_core.cpp)
  target_link_libraries(ervroid_tests PRIVATE ervroid_core)
  target_compile_definitions(ervroid_tests PRIVATE ERVROID_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
  add_test(NAME core COMMAND ervroid_tests)
endif()

if(ERVROID_BUILD_DLL)
  add_subdirectory(dll)
endif()
