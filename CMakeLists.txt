cmake_minimum_required(VERSION 3.20)

project(mini_logger LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PROJECT_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(PROJECT_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(EXAMPLE_OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/example)
set(BENCHMARK_OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/benchmark)

set(PROTO_FILES
  ${CMAKE_CURRENT_SOURCE_DIR}/proto/effective_msg.proto
)

function(configure_example_target target_name)
  set_target_properties(${target_name}
    PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY ${EXAMPLE_OUTPUT_DIR}
  )
endfunction()

function(add_logger_example target_name source_file)
  add_executable(${target_name} ${source_file})
  target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${target_name} PRIVATE logger)
  configure_example_target(${target_name})
endfunction()

function(add_logger_benchmark target_name source_file)
  add_executable(${target_name} ${source_file})
  target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${target_name}
    PRIVATE
      benchmark::benchmark
      logger
      spdlog::spdlog
  )
  set_target_properties(${target_name}
    PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY ${BENCHMARK_OUTPUT_DIR}
  )
endfunction()

find_package(benchmark CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(zstd CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(cryptopp CONFIG REQUIRED)
find_package(Protobuf CONFIG REQUIRED)

set(LOGGER_SOURCES
  compress/zstd_compress.cc
  compress/zlib_compress.cc
  context/context.cc
  context/executor.cc
  context/threadpool.cc
  crypt/aes_crypt.cc
  crypt/crypt.cc
  mmap/mmap_aux.cc
  src/log_msg.cc
  src/log_handle.cc
  src/log_factory.cc
  src/formatter/default_formatter.cc
  src/formatter/effective_formatter.cc
  src/sinks/console_sink.cc
  src/sinks/effective_decoder.cc
  src/sinks/effective_log_file_manager.cc
  src/sinks/multi_sink.cc
  src/sinks/effective_sink.cc
  utils/file_util.cc
  utils/sys_utils.cc
)

add_library(logger STATIC ${LOGGER_SOURCES})
target_include_directories(logger
  PUBLIC
    ${PROJECT_INCLUDE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}
)
target_link_libraries(logger
  PUBLIC
    fmt::fmt
    ZLIB::ZLIB
    zstd::libzstd
    OpenSSL::SSL
    OpenSSL::Crypto
    cryptopp::cryptopp
  PRIVATE
    logger_proto
)

add_library(logger_proto STATIC)
target_sources(logger_proto PRIVATE ${PROTO_FILES})
target_link_libraries(logger_proto PUBLIC protobuf::libprotobuf)

protobuf_generate(
  TARGET logger_proto
  LANGUAGE cpp
)
target_include_directories(logger_proto PUBLIC ${CMAKE_CURRENT_BINARY_DIR})

add_logger_example(logger_demo example/main.cc)

add_logger_example(console_sink_demo example/console_sink_demo.cc)

add_logger_example(formatter_demo example/formatter_demo.cc)

add_executable(fmt_demo example/fmt_try.cpp)
target_link_libraries(fmt_demo PRIVATE fmt::fmt)
configure_example_target(fmt_demo)

add_executable(internal_log_demo example/internal_log_demo.cc)
target_include_directories(internal_log_demo PRIVATE ${PROJECT_INCLUDE_DIR})
target_link_libraries(internal_log_demo PRIVATE fmt::fmt)
target_compile_definitions(internal_log_demo PRIVATE ENABLE_LOG)
configure_example_target(internal_log_demo)

add_logger_example(executor_demo example/executor_demo.cc)

add_logger_example(compress_demo example/compress_demo.cc)

add_logger_example(effective_sink_demo example/effective_sink_demo.cc)

add_logger_example(effective_sink_reader_demo example/effective_sink_reader_demo.cc)

add_logger_example(multi_sink_demo example/multi_sink_demo.cc)

add_executable(openssl_demo example/openssl_demo.cc)
target_link_libraries(openssl_demo PRIVATE OpenSSL::SSL)
configure_example_target(openssl_demo)

add_executable(openssl_aes example/opensslaes.cc)
target_link_libraries(openssl_aes PRIVATE OpenSSL::Crypto)
configure_example_target(openssl_aes)

add_logger_example(cryptopp_demo example/cryptopp_demo.cc)

add_logger_example(aes_gcm_demo example/aes_gcm_demo.cc)

add_executable(protobuf_demo example/protobuf_demo.cc)
target_include_directories(protobuf_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(protobuf_demo PRIVATE logger_proto)
configure_example_target(protobuf_demo)

add_logger_benchmark(logger_benchmark_round1 benchmark/logger_benchmark_round1.cc)
