cmake_minimum_required(VERSION 3.20)

project(mini_logger LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(EXAMPLE_OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/example)

set(PROTO_FILES
  ${CMAKE_CURRENT_SOURCE_DIR}/proto/effective_msg.proto
)

function(configure_example_target target_name)
  set_target_properties(${target_name}
    PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY ${EXAMPLE_OUTPUT_DIR}
  )
endfunction()

find_package(fmt CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(zstd CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(cryptopp CONFIG REQUIRED)
find_package(Protobuf CONFIG REQUIRED)

set(LOGGER_SOURCES
  compress/zstd_compress.cc
  compress/zlib_compress.cc
  context/executor.cc
  context/threadpool.cc
  crypt/aes_crypt.cc
  crypt/crypt.cc
  src/log_msg.cc
  src/log_handle.cc
  src/log_factory.cc
  src/formatter/default_formatter.cc
  src/sinks/console_sink.cc
  utils/sys_util.cc
)

add_library(logger STATIC ${LOGGER_SOURCES})
target_include_directories(logger
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(logger
  PUBLIC
    fmt::fmt
    ZLIB::ZLIB
    zstd::libzstd
    OpenSSL::SSL
    OpenSSL::Crypto
    cryptopp::cryptopp
)

add_library(logger_proto STATIC)
target_sources(logger_proto PRIVATE ${PROTO_FILES})
target_link_libraries(logger_proto PUBLIC protobuf::libprotobuf)

protobuf_generate(
  TARGET logger_proto
  LANGUAGE cpp
)
target_include_directories(logger_proto PUBLIC ${CMAKE_CURRENT_BINARY_DIR})

add_executable(logger_demo example/main.cc)
target_link_libraries(logger_demo PRIVATE logger)
configure_example_target(logger_demo)

add_executable(fmt_demo example/fmt_try.cpp)
target_link_libraries(fmt_demo PRIVATE fmt::fmt)
configure_example_target(fmt_demo)

add_executable(internal_log_demo example/internal_log_demo.cc)
target_include_directories(internal_log_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(internal_log_demo PRIVATE fmt::fmt)
target_compile_definitions(internal_log_demo PRIVATE ENABLE_LOG)
configure_example_target(internal_log_demo)

add_executable(executor_demo example/executor_demo.cc)
target_include_directories(executor_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(executor_demo PRIVATE logger)
configure_example_target(executor_demo)

add_executable(compress_demo example/compress_demo.cc)
target_include_directories(compress_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(compress_demo PRIVATE logger)
configure_example_target(compress_demo)

add_executable(openssl_demo example/openssl_demo.cc)
target_link_libraries(openssl_demo PRIVATE OpenSSL::SSL)
configure_example_target(openssl_demo)

add_executable(openssl_aes example/opensslaes.cc)
target_link_libraries(openssl_aes PRIVATE OpenSSL::Crypto)
configure_example_target(openssl_aes)

add_executable(cryptopp_demo example/cryptopp_demo.cc)
target_include_directories(cryptopp_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cryptopp_demo PRIVATE logger)
configure_example_target(cryptopp_demo)

add_executable(aes_gcm_demo example/aes_gcm_demo.cc)
target_include_directories(aes_gcm_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(aes_gcm_demo PRIVATE logger)
configure_example_target(aes_gcm_demo)

add_executable(protobuf_demo example/protobuf_demo.cc)
target_include_directories(protobuf_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(protobuf_demo PRIVATE logger_proto)
configure_example_target(protobuf_demo)
