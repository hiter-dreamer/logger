#include "logger/sinks/multi_sink.h"

#include <algorithm>
#include <stdexcept>

namespace logger {

MultiSink::MultiSink(std::vector<SinkPtr> sinks) : sinks_(std::move(sinks)) {
  const auto null_sink_it =
      std::find(sinks_.begin(), sinks_.end(), nullptr);
  if (null_sink_it != sinks_.end()) {
    throw std::invalid_argument("MultiSink constructor received null sink");
  }
}

void MultiSink::Log(const LogMsg& msg) {
  for (const auto& sink : sinks_) {
    if (sink != nullptr) {
      sink->Log(msg);
    }
  }
}

void MultiSink::SetFormatter(std::unique_ptr<Formatter> formatter) {
  if (formatter == nullptr) {
    throw std::invalid_argument("MultiSink::SetFormatter formatter is null");
  }
  throw std::runtime_error(
      "MultiSink::SetFormatter is ambiguous; set formatter on child sinks");
}

void MultiSink::Flush() {
  for (const auto& sink : sinks_) {
    if (sink != nullptr) {
      sink->Flush();
    }
  }
}

} // namespace logger
