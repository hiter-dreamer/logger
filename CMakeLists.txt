cmake_minimum_required(VERSION 3.20)

project(mini_logger LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(LOGGER_PLATFORM_SOURCES)
if (WIN32)
  list(APPEND LOGGER_PLATFORM_SOURCES utils/sys_utils_win.cc)
else()
  list(APPEND LOGGER_PLATFORM_SOURCES utils/sys_utils_linux.cc)
endif()

add_library(logger STATIC
  log_msg.cc
  log_handle.cc
  formatter/default_formatter.cc
  sinks/console_sink.cc
  ${LOGGER_PLATFORM_SOURCES}
)
target_include_directories(logger PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(logger_demo example/main.cc)
target_link_libraries(logger_demo PRIVATE logger)
