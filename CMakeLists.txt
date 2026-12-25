cmake_minimum_required(VERSION 3.28)
project(guitar-pedal VERSION 0.1.0 LANGUAGES C CXX ASM)

# Two builds from this one file (see CMakePresets.json): with Consulate's RP2040 toolchain file it makes the firmware,
# without it the unit tests, which run on the host.

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CONSULATE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/consulate" CACHE PATH
    "Consulate checkout; the submodule unless you are working on both")
if(NOT EXISTS "${CONSULATE_ROOT}/CMakeLists.txt")
  message(FATAL_ERROR "No Consulate in ${CONSULATE_ROOT}: run `git submodule update --init`")
endif()
set(CONSULATE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${CONSULATE_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/consulate" EXCLUDE_FROM_ALL)

add_library(pedal INTERFACE)
target_include_directories(pedal INTERFACE include)
target_link_libraries(pedal INTERFACE consulate::rp2040)

if(CMAKE_CROSSCOMPILING)
  add_subdirectory(firmware)
else()
  enable_testing()
  add_subdirectory(tests)
endif()
