#pragma once

#include <chrono>
#include <string>
#include <string_view>

#include "logger/internal_log.h"

namespace logger {
class TimerCount {
 public:
  TimerCount(std::string_view info)
      : info_(info), start_(std::chrono::steady_clock::now()) {}
  ~TimerCount() {
    const auto diff = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start_);
    LOG_DEBUG("TimerCount: info={}, elapsed_us={}", info_, diff.count());
  }

 private:
  std::string_view info_;
  std::chrono::time_point<std::chrono::steady_clock> start_;
};
} // namespace logger
