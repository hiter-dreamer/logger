#pragma once

#include <chrono>

#include "logger/log_common.h"

namespace logger {
struct LogMsg {
  using Timestamp = std::chrono::system_clock::time_point;

  LogMsg(SourceLocation loc, LoGLevel level, StringView message,
         Timestamp timestamp);
  LogMsg(LoGLevel level, StringView message, Timestamp timestamp);

  LogMsg(const LogMsg& other) = default;
  LogMsg& operator=(const LogMsg& other) = default;

  Timestamp timestamp;     // 产生时间戳
  LoGLevel level;          // 日志等级
  SourceLocation location; // 空间位置 文件名、函数名、具体行数
  std::string message;     // 具体消息
};

} // namespace logger
