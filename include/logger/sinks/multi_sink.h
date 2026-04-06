#pragma once

#include <memory>
#include <vector>

#include "logger/sinks/sink.h"

namespace logger {

class MultiSink final : public LogSink {
 public:
  using SinkPtr = std::shared_ptr<LogSink>;

  explicit MultiSink(std::vector<SinkPtr> sinks);
  ~MultiSink() override = default;

  void Log(const LogMsg& msg) override;

  void SetFormatter(std::unique_ptr<Formatter> formatter) override;

  void Flush() override;

 private:
  std::vector<SinkPtr> sinks_;
};

} // namespace logger
