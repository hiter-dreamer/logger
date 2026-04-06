#pragma once

#include <atomic>
#include <cstdio>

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

  bool TryEnableVirtualTerminal() const noexcept;

  std::unique_ptr<Formatter> formatter_;
  mutable std::atomic<bool> color_mode_initialized_{false};
  mutable bool color_enabled_{false};
};
} // namespace logger
