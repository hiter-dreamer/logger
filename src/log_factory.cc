#include "logger/log_factory.h"

#include <stdexcept>

namespace logger {

LogFactory& LogFactory::getInstance() {
  static LogFactory instance;
  return instance;
}

VariadicLogHandle& LogFactory::GetLogHandle() {
  if (log_handle_ == nullptr) {
    throw std::runtime_error("VariadicLogHandle is not registered");
  }
  return *log_handle_;
}

void LogFactory::SetLogHandle(std::shared_ptr<VariadicLogHandle> log_handle) {
  if (log_handle == nullptr) {
    throw std::invalid_argument("VariadicLogHandle registration is null");
  }
  log_handle_ = log_handle;
}
} // namespace logger
