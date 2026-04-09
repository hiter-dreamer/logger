#include "logger/sinks/console_sink.h"

#include <stdexcept>
#include <string>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "formatter/default_formatter.h"

namespace logger {
ConsoleSink::ConsoleSink() : formatter_(std::make_unique<DefaultFormatter>()) {}

void ConsoleSink::Log(const LogMsg& msg) {
  if (msg.level == LogLevel::kOff) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  MemoryBuf buf;
  formatter_->Format(msg, &buf);
  std::FILE* output_stream = GetOutputStream(msg.level);
  const bool color_enabled = ShouldUseColor(output_stream);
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
  std::lock_guard<std::mutex> lock(mutex_);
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
      return "";
  }
  return "";
}

bool ConsoleSink::ShouldUseColor(std::FILE* output_stream) const noexcept {
  if (output_stream == nullptr) {
    return false;
  }

#if defined(_WIN32)
  return TryEnableVirtualTerminal(output_stream);
#else
  return ::isatty(::fileno(output_stream)) == 1;
#endif
}

bool ConsoleSink::TryEnableVirtualTerminal(std::FILE* output_stream) const noexcept {
#if defined(_WIN32)
  if (output_stream == stdout) {
    std::call_once(stdout_color_init_flag_, [this]() {
      if (_isatty(_fileno(stdout)) == 0) {
        stdout_color_enabled_.store(false);
        return;
      }
      HANDLE console_handle = GetStdHandle(STD_OUTPUT_HANDLE);
      if (console_handle == INVALID_HANDLE_VALUE || console_handle == nullptr) {
        stdout_color_enabled_.store(false);
        return;
      }
      DWORD console_mode = 0;
      if (GetConsoleMode(console_handle, &console_mode) == 0) {
        stdout_color_enabled_.store(false);
        return;
      }
      const DWORD target_mode =
          console_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
      stdout_color_enabled_.store(SetConsoleMode(console_handle, target_mode) != 0);
    });
    return stdout_color_enabled_.load();
  }

  if (output_stream == stderr) {
    std::call_once(stderr_color_init_flag_, [this]() {
      if (_isatty(_fileno(stderr)) == 0) {
        stderr_color_enabled_.store(false);
        return;
      }
      HANDLE console_handle = GetStdHandle(STD_ERROR_HANDLE);
      if (console_handle == INVALID_HANDLE_VALUE || console_handle == nullptr) {
        stderr_color_enabled_.store(false);
        return;
      }
      DWORD console_mode = 0;
      if (GetConsoleMode(console_handle, &console_mode) == 0) {
        stderr_color_enabled_.store(false);
        return;
      }
      const DWORD target_mode =
          console_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
      stderr_color_enabled_.store(SetConsoleMode(console_handle, target_mode) != 0);
    });
    return stderr_color_enabled_.load();
  }
#endif
  return false;
}
} // namespace logger
