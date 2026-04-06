#include "logger/sinks/console_sink.h"

#include <stdexcept>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "formatter/default_formatter.h"

namespace logger {
ConsoleSink::ConsoleSink() : formatter_(std::make_unique<DefaultFormatter>()) {}

void ConsoleSink::Log(const LogMsg& msg) {
  MemoryBuf buf;
  formatter_->Format(msg, &buf);
  std::FILE* output_stream = GetOutputStream(msg.level);
  const bool color_enabled = TryEnableVirtualTerminal();
  if (color_enabled) {
    const std::string color_code = GetColorCode(msg.level);
    std::fwrite(color_code.data(), 1, color_code.size(), output_stream);
  }
  std::fwrite(buf.data(), 1, buf.size(), output_stream);
  if (color_enabled) {
    constexpr char kResetColor[] = "\033[0m";
    std::fwrite(kResetColor, 1, sizeof(kResetColor) - 1, output_stream);
  }
  std::fwrite("\n", 1, 1, output_stream);
  std::fflush(output_stream);
}

void ConsoleSink::SetFormatter(std::unique_ptr<Formatter> formatter) {
  if (formatter == nullptr) {
    throw std::invalid_argument("ConsoleSink::SetFormatter formatter is null");
  }
  formatter_ = std::move(formatter);
}

std::FILE* ConsoleSink::GetOutputStream(LogLevel level) const noexcept {
  if (level >= LogLevel::kError) {
    return stderr;
  }
  return stdout;
}

const char* ConsoleSink::GetColorCode(LogLevel level) const noexcept {
  switch (level) {
    case LogLevel::kTrace:
      return "\033[37m";
    case LogLevel::kDebug:
      return "\033[36m";
    case LogLevel::kInfo:
      return "\033[32m";
    case LogLevel::kWarn:
      return "\033[33m";
    case LogLevel::kError:
      return "\033[31m";
    case LogLevel::kFatal:
      return "\033[1;31m";
    case LogLevel::kOff:
      return "\033[0m";
  }
  return "\033[0m";
}

bool ConsoleSink::TryEnableVirtualTerminal() const noexcept {
  if (color_mode_initialized_.exchange(true)) {
    return color_enabled_;
  }

#if defined(_WIN32)
  HANDLE console_handle = GetStdHandle(STD_OUTPUT_HANDLE);
  if (console_handle == INVALID_HANDLE_VALUE || console_handle == nullptr) {
    color_enabled_ = false;
    return color_enabled_;
  }
  DWORD console_mode = 0;
  if (GetConsoleMode(console_handle, &console_mode) == 0) {
    color_enabled_ = false;
    return color_enabled_;
  }
  const DWORD target_mode =
      console_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
  color_enabled_ = SetConsoleMode(console_handle, target_mode) != 0;
  return color_enabled_;
#else
  color_enabled_ = true;
  return color_enabled_;
#endif
}
} // namespace logger
