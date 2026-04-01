#include "context/context.h"

namespace logger {
namespace ctx {
Context ::Context() : executor_(std::make_unique<Executor>()) {}

Executor& Context::GetExecutor() { return *executor_; }

} // namespace ctx

} // namespace logger
