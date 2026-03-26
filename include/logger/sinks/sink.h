#pragma once

#include <memory>

#include "logger/formatter/formatter.h"
#include "logger/log_common.h"
#include "logger/log_msg.h"

namespace logger {
class LogSink {
public:
  virtual ~LogSink() = default;

  virtual void Log(const LogMsg &msg) = 0;

  virtual void SetFormatter(std::unique_ptr<Formatter> formatter) = 0;

  virtual void Flush() {}
};
} // namespace logger
