#pragma once

#include <atomic>
#include <cstdio>
#include <mutex>

#include "logger/sinks/sink.h"

namespace logger {
class ConsoleSink : public LogSink {
 public:
  ConsoleSink();
  ~ConsoleSink() override = default;

  void Log(const LogMsg& msg) override;

  void SetFormatter(std::unique_ptr<Formatter> formatter) override;

 private:
  std::FILE* GetOutputStream(LogLevel level) const noexcept;

  const char* GetColorCode(LogLevel level) const noexcept;

  bool ShouldUseColor(std::FILE* output_stream) const noexcept;

  bool TryEnableVirtualTerminal(std::FILE* output_stream) const noexcept;

  mutable std::mutex mutex_;
  std::unique_ptr<Formatter> formatter_;
  mutable std::once_flag stdout_color_init_flag_;
  mutable std::once_flag stderr_color_init_flag_;
  mutable std::atomic<bool> stdout_color_enabled_{false};
  mutable std::atomic<bool> stderr_color_enabled_{false};
};
} // namespace logger
