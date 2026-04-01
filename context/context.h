#pragma once

#include "context/executor.h"

#include <memory>

namespace logger {
namespace ctx {
class Context {
 public:
  Executor& GetExecutor();

  static Context* GetInstance() {
    static Context* instance = new Context();
    return instance;
  }

  Context(const Context& other) = delete;
  Context& operator=(const Context& other) = delete;

 private:
  Context();
  std::unique_ptr<Executor> executor_;
};

} // namespace ctx
} // namespace logger

// 拿到单例
#define CONTEXT logger::ctx::Context::GetInstance()
// 拿到全局 Executor 引用
#define EXECUTOR (CONTEXT->GetExecutor())
// 往制定线程池投递任务
#define POST_TASK(tag, task) EXECUTOR.PostTask(tag, task)
//
#define WAIT_TASK_IDLE(runner_tag)                                             \
  EXECUTOR.PostRetTask(runner_tag, []() {}).wait()
// 投递重复任务
#define POST_REPEATED_TASK(runner_tag, task, delta, repeat_num)                \
  EXECUTOR.PostRepeatedTask(runner_tag, task, delta, repeat_num)
