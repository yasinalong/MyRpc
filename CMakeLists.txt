cmake_minimum_required(VERSION 3.5)
project(mprpc)

set(CMAKE_BUILD_TYPE "Debug")

find_package(Protobuf REQUIRED)
find_program(PROTOC_EXECUTABLE protoc REQUIRED)

set(EXECUTABLE_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/bin)
set(LIBRARY_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/lib)

include_directories(${PROJECT_SOURCE_DIR}/example)
include_directories(${PROJECT_SOURCE_DIR}/src/include)

# 使用本地 mymuduo 源码并添加其 include 路径（已移动到 src/）
include_directories(${PROJECT_SOURCE_DIR}/src/mymuduo/include)
add_subdirectory(src/mymuduo)

link_directories(${PROJECT_SOURCE_DIR}/lib)

add_subdirectory(src)
add_subdirectory(example)

