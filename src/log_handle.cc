#include "logger/log_handle.h"

#include <chrono>

#include "logger/sinks/sink.h"

namespace logger {
LogHandle::LogHandle(LogSinkPtr sink) : level_(LogLevel::kInfo) {
  if (sink) {
    sinks_.push_back(std::move(sink));
  }
}
LogHandle::LogHandle(LogSinkPtrList sinks) : level_(LogLevel::kInfo) {
  sinks_.reserve(sinks.size());
  for (const auto &sink : sinks) {
    if (sink) {
      sinks_.push_back(sink);
    }
  }
}

void LogHandle::SetLevel(LogLevel level) { level_ = level; }

LogLevel LogHandle::GetLevel() const { return level_; }

void LogHandle::Log_(const LogMsg &log_msg) {
  for (const auto &sink : sinks_) {
    if (sink) {
      sink->Log(log_msg);
    }
  }
}

void LogHandle::Log(SourceLocation loc, LogLevel level, StringView message) {
  if (!ShouldLog_(level)) {
    return;
  }

  const LogMsg::Timestamp timestamp = std::chrono::system_clock::now();
  LogMsg msg(loc, level, message, timestamp);
  Log_(msg);
}
} // namespace logger
