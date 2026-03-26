#pragma once

#ifdef ENABLE_LOG

#include <fmt/chrono.h> // 提供时间格式化
#include <fmt/core.h>

#define LOG_INFO(fmt_str, ...)                                                 \
  fmt::print("[INFO] [{}:{}] {:%Y-%m-%d %H:%M:%S} " fmt_str "\n", __FILE__,    \
             __LINE__, std::chrono::system_clock::now(), ##__VA_ARGS__)

#define LOG_DEBUG(fmt_str, ...)                                                \
  fmt::print("[DEBUG] [{}:{}] {:%Y-%m-%d %H:%M:%S} " fmt_str "\n", __FILE__,   \
             __LINE__, std::chrono::system_clock::now(), ##__VA_ARGS__)

#define LOG_ERROR(fmt_str, ...)                                                \
  fmt::print("[ERROR] [{}:{}] {:%Y-%m-%d %H:%M:%S} " fmt_str "\n", __FILE__,   \
             __LINE__, std::chrono::system_clock::now(), ##__VA_ARGS__)
#else
#define LOG_INFO(fmt_str, ...)
#define LOG_DEBUG(fmt_str, ...)
#define LOG_ERROR(fmt_str, ...)
#endif
