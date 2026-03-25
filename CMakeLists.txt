cmake_minimum_required(VERSION 3.20)

project(mini_logger LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(${CMAKE_SOURCE_DIR}/logger)

add_library(logger STATIC
  log_msg.cc
  log_handle.cc
  formatter/default_formatter.cc
  sinks/console_sink.cc
)

add_executable(logger_demo example/main.cc)
target_link_libraries(logger_demo PRIVATE logger)
