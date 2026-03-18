cmake_minimum_required(VERSION 3.20)

project(logger)

set(CMAKE_CXX_STANDARD 17)

add_subdirectory(third_party/spdlog)

add_executable(learn src/learn.cpp)

target_link_libraries(learn PRIVATE spdlog::spdlog)
