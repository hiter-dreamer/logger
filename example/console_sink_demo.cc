#include <memory>

#include "logger/log_common.h"
#include "logger/log_handle.h"
#include "logger/sinks/console_sink.h"

int main() {
  const auto console_sink = std::make_shared<logger::ConsoleSink>();
  logger::LogHandle log_handle(console_sink);

  log_handle.SetLevel(logger::LogLevel::kInfo);

  log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                 logger::LogLevel::kTrace,
                 "trace log is filtered out at info level");
  log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                 logger::LogLevel::kInfo, "console sink demo started");
  log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                 logger::LogLevel::kWarn,
                 "console sink demo warning example");
  log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                 logger::LogLevel::kError,
                 "console sink demo error example");

  console_sink->Flush();
  return 0;
}
