#include <chrono>
#include <filesystem>
#include <memory>

#include "crypt/crypt.h"
#include "logger/log_common.h"
#include "logger/log_handle.h"
#include "logger/sinks/console_sink.h"
#include "logger/sinks/effective_sink.h"
#include "logger/sinks/multi_sink.h"

int main() {
  const std::filesystem::path log_dir = "multi_sink_demo_logs";
  std::filesystem::remove_all(log_dir);
  std::filesystem::create_directories(log_dir);

  const logger::crypt::ECDHKeyPair receiver_key = logger::crypt::GenECDHKey();
  const auto console_sink = std::make_shared<logger::ConsoleSink>();
  const auto effective_sink = std::make_shared<logger::EffectiveSink>(
      logger::EffectiveSink::Config{log_dir, "multi_demo",
                                    receiver_key.public_key,
                                    std::chrono::minutes(5),
                                    logger::megabytes(1),
                                    logger::megabytes(8)});

  const auto multi_sink = std::make_shared<logger::MultiSink>(
      std::vector<std::shared_ptr<logger::LogSink>>{console_sink,
                                                    effective_sink});

  logger::LogHandle log_handle(multi_sink);
  log_handle.SetLevel(logger::LogLevel::kTrace);
  log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                 logger::LogLevel::kInfo,
                 "multi sink demo writes to console and effective sink");
  multi_sink->Flush();
  return 0;
}
