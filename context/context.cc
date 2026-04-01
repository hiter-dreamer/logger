#include "context/context.h"

#include <stdexcept>

namespace logger {
namespace ctx {
Context ::Context() : executor_(std::make_unique<Executor>()) {}

Context& Context::GetInstance() {
  static Context instance;
  return instance;
}

Executor& Context::GetExecutor() {
  if (executor_ == nullptr) {
    throw std::runtime_error("Context executor is not initialized");
  }
  return *executor_;
}

} // namespace ctx

} // namespace logger
