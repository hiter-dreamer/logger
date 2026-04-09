#include "logger/log_factory.h"

#include <stdexcept>

namespace logger {

LogFactory& LogFactory::GetInstance() {
  static LogFactory instance;
  return instance;
}

VariadicLogHandle& LogFactory::GetLogHandle() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (log_handle_ == nullptr) {
    throw std::runtime_error("VariadicLogHandle is not registered");
  }
  return *log_handle_;
}

void LogFactory::SetLogHandle(std::shared_ptr<VariadicLogHandle> log_handle) {
  if (log_handle == nullptr) {
    throw std::invalid_argument("VariadicLogHandle registration is null");
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (log_handle_ != nullptr && log_handle_ != log_handle) {
    throw std::runtime_error("VariadicLogHandle is already registered");
  }
  log_handle_ = log_handle;
}
} // namespace logger
