#pragma once

#include <memory>
#include <mutex>

namespace logger {

class VariadicLogHandle;
class LogFactory {
 public:
  LogFactory(const LogFactory&) = delete;
  LogFactory& operator=(const LogFactory&) = delete;

  static LogFactory& GetInstance();

  VariadicLogHandle& GetLogHandle();

  void SetLogHandle(std::shared_ptr<VariadicLogHandle>);

 private:
  LogFactory() = default;

 private:
  mutable std::mutex mutex_;
  std::shared_ptr<VariadicLogHandle> log_handle_;
};

} // namespace logger
