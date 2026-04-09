#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

#include "logger/formatter/formatter.h"
#include "logger/log_common.h"
#include "logger/log_handle.h"
#include "logger/log_msg.h"
#include "logger/sinks/console_sink.h"
#include "src/formatter/default_formatter.h"

namespace {

class PrefixFormatter final : public logger::Formatter {
 public:
  void Format(const logger::LogMsg& msg, logger::MemoryBuf* dest) override {
    if (dest == nullptr) {
      throw std::invalid_argument("PrefixFormatter::Format dest is null");
    }
    dest->clear();
    dest->append("[CUSTOM]");
    dest->append("[");
    dest->append(msg.location.file_name.data(), msg.location.file_name.size());
    dest->append(":");
    dest->append(std::to_string(msg.location.line));
    dest->append("] ");
    dest->append(msg.message.data(), msg.message.size());
  }
};

void PrintFormattedByDefaultFormatter() {
  logger::DefaultFormatter formatter;
  logger::MemoryBuf buffer;
  const logger::LogMsg msg(
      logger::SourceLocation{__FILE__, __LINE__, __func__},
      logger::LogLevel::kInfo, "formatted by DefaultFormatter",
      std::chrono::system_clock::now());
  formatter.Format(msg, &buffer);
  std::cout << buffer << std::endl;
}

} // namespace

int main() {
  PrintFormattedByDefaultFormatter();

  const auto console_sink = std::make_shared<logger::ConsoleSink>();
  console_sink->SetFormatter(std::make_unique<PrefixFormatter>());

  logger::LogHandle log_handle(console_sink);
  log_handle.SetLevel(logger::LogLevel::kInfo);
  log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                 logger::LogLevel::kInfo,
                 "formatted by ConsoleSink with PrefixFormatter");

  console_sink->Flush();
  return 0;
}
