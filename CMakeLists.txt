cmake_minimum_required(VERSION 3.10)
project(mprpc)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Protobuf REQUIRED)
find_program(PROTOC_EXECUTABLE protoc REQUIRED)

# Keep every build tree self-contained.  Writing libraries into the source tree
# makes normal, ASAN and TSAN builds overwrite each other's artifacts.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

include_directories(${PROJECT_SOURCE_DIR}/src/include)

# 使用本地 mymuduo 源码并添加其 include 路径（已移动到 src/）
include_directories(${PROJECT_SOURCE_DIR}/src/mymuduo/include)
add_subdirectory(src/mymuduo)

add_subdirectory(src)
add_subdirectory(example)

option(MPRPC_BUILD_BENCHMARKS "Build RPC benchmark programs" OFF)
if (MPRPC_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

include(CTest)
if (BUILD_TESTING)
    add_subdirectory(tests)
endif()
