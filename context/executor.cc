#include "context/executor.h"

#include <sstream>
#include <utility>

namespace logger {
namespace ctx {

namespace {

std::string BuildMissingThreadPoolMessage(const ThreadPoolTag& tag) {
  std::ostringstream message_stream;
  message_stream << "ThreadPool not found for tag=" << tag.value;
  return message_stream.str();
}

std::chrono::microseconds
ValidateDelay(const std::chrono::microseconds& delay_duration) {
  if (delay_duration.count() < 0) {
    throw std::invalid_argument("Delay must be non-negative");
  }
  return delay_duration;
}

} // namespace

Executor::Executor() {
  executor_context_ = std::make_unique<ExecutorContext>();
  executor_timer_ = std::make_unique<ExecutorTimer>();
}

Executor::~Executor() {
  executor_timer_.reset();
  executor_context_.reset();
}

ThreadPoolTag Executor::AddThreadPool(const ThreadPoolTag& tag) {
  return executor_context_->AddThreadPool(tag);
}

void Executor::PostTask(const ThreadPoolTag& tag, Task task) {
  std::shared_ptr<ThreadPool> target_thread_pool =
      executor_context_->GetThreadPool(tag);
  target_thread_pool->RunTask(std::move(task));
}

Executor::ExecutorTimer::ExecutorTimer()
    : is_running_(false), timer_thread_pool_(std::make_shared<ThreadPool>(1)),
      next_repeated_task_id_(1) {
  const bool started = timer_thread_pool_->Start();
  if (!started) {
    throw std::runtime_error("ExecutorTimer thread pool failed to start");
  }
}

Executor::ExecutorTimer::~ExecutorTimer() {
  Stop();
  timer_thread_pool_->Stop();
}

bool Executor::ExecutorTimer::Start() {
  bool expected_running_state = false;
  if (!is_running_.compare_exchange_strong(expected_running_state, true)) {
    return false;
  }
  timer_thread_ = std::thread(&ExecutorTimer::RunLoop, this);
  return true;
}

void Executor::ExecutorTimer::Stop() {
  const bool was_running = is_running_.exchange(false);
  scheduled_task_cv_.notify_all();
  if (timer_thread_.joinable()) {
    timer_thread_.join();
  }
  if (!was_running) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  while (!scheduled_tasks_.empty()) {
    scheduled_tasks_.pop();
  }
  active_repeated_task_ids_.clear();
}

void Executor::ExecutorTimer::PostDelayedTask(
    Task task, const std::chrono::microseconds& delay_duration) {
  if (!is_running_.load()) {
    throw std::runtime_error("ExecutorTimer is not running");
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    // 一次性任务只负责入队，到点后由 RunLoop 统一取出执行。
    scheduled_tasks_.push(
        ScheduledTask{std::chrono::high_resolution_clock::now() +
                          ValidateDelay(delay_duration),
                      std::move(task), std::nullopt});
  }
  scheduled_task_cv_.notify_all();
}

RepeatedTaskId Executor::ExecutorTimer::PostRepeatedTask(
    Task task, const std::chrono::microseconds& repeat_interval,
    uint64_t repeat_num) {
  if (!is_running_.load()) {
    throw std::runtime_error("ExecutorTimer is not running");
  }

  const RepeatedTaskId repeated_task_id = GetNextRepeatedTaskId();
  const std::shared_ptr<RepeatedTaskState> repeated_task_state =
      std::make_shared<RepeatedTaskState>(RepeatedTaskState{
          std::move(task),
          Task{},
          ValidateDelay(repeat_interval),
          repeated_task_id,
          repeat_num});

  // 重复任务闭包只围绕一份共享状态工作，避免分散维护任务、次数和间隔。
  repeated_task_state->scheduled_task = [this, repeated_task_state]() mutable {
    repeated_task_state->original_task();

    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_running_.load()) {
      return;
    }

    const bool is_active =
        active_repeated_task_ids_.find(repeated_task_state->repeated_task_id) !=
        active_repeated_task_ids_.end();
    if (!is_active) {
      return;
    }

    if (repeated_task_state->remaining_runs == 1) {
      active_repeated_task_ids_.erase(repeated_task_state->repeated_task_id);
      scheduled_task_cv_.notify_all();
      return;
    }

    if (repeated_task_state->remaining_runs > 1) {
      --repeated_task_state->remaining_runs;
    }

    scheduled_tasks_.push(ScheduledTask{
        std::chrono::high_resolution_clock::now() +
            repeated_task_state->repeat_interval,
        repeated_task_state->scheduled_task,
        repeated_task_state->repeated_task_id});
    scheduled_task_cv_.notify_all();
  };

  {
    std::lock_guard<std::mutex> lock(mutex_);
    // 首次注册必须与首次入队放在同一临界区，避免调度线程看到不一致状态。
    active_repeated_task_ids_.insert(repeated_task_id);
    scheduled_tasks_.push(ScheduledTask{
        std::chrono::high_resolution_clock::now() +
            repeated_task_state->repeat_interval,
        repeated_task_state->scheduled_task, repeated_task_id});
  }
  scheduled_task_cv_.notify_all();
  return repeated_task_id;
}

void Executor::ExecutorTimer::CancelRepeatedTask(RepeatedTaskId task_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  active_repeated_task_ids_.erase(task_id);
  scheduled_task_cv_.notify_all();
}

void Executor::ExecutorTimer::RunLoop() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (is_running_.load()) {
    if (scheduled_tasks_.empty()) {
      scheduled_task_cv_.wait(lock, [this]() {
        return !is_running_.load() || !scheduled_tasks_.empty();
      });
      continue;
    }

    const ScheduledTask next_scheduled_task = scheduled_tasks_.top();
    const auto current_time = std::chrono::high_resolution_clock::now();
    if (next_scheduled_task.time_point > current_time) {
      // 等待最早到期任务的同时，允许停止信号或更早任务插队打断当前等待。
      scheduled_task_cv_.wait_until(
          lock, next_scheduled_task.time_point, [this, &next_scheduled_task]() {
            return !is_running_.load() || scheduled_tasks_.empty() ||
                   scheduled_tasks_.top().time_point <
                       next_scheduled_task.time_point;
          });
      continue;
    }

    scheduled_tasks_.pop();
    // 重复任务在真正执行前还要再做一次活跃性检查。
    const bool should_run = !next_scheduled_task.repeated_id.has_value() ||
                            active_repeated_task_ids_.find(
                                next_scheduled_task.repeated_id.value()) !=
                                active_repeated_task_ids_.end();
    lock.unlock();
    if (should_run) {
      timer_thread_pool_->RunTask(next_scheduled_task.task);
    }
    lock.lock();
  }
}

std::shared_ptr<ThreadPool>
Executor::ExecutorContext::GetThreadPool(const ThreadPoolTag& tag) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto thread_pool_entry = thread_pool_dict_.find(tag);
  if (thread_pool_entry == thread_pool_dict_.end()) {
    throw std::runtime_error(BuildMissingThreadPoolMessage(tag));
  }
  return thread_pool_entry->second;
}

ThreadPoolTag Executor::ExecutorContext::GetNextThreadPoolTag() {
  return ThreadPoolTag{next_thread_pool_tag_.fetch_add(1)};
}

ThreadPoolTag
Executor::ExecutorContext::AddThreadPool(const ThreadPoolTag& tag) {
  std::lock_guard<std::mutex> lock(mutex_);

  ThreadPoolTag resolved_tag = tag;

  while (thread_pool_dict_.find(resolved_tag) != thread_pool_dict_.end()) {
    resolved_tag = GetNextThreadPoolTag();
  }

  std::shared_ptr<ThreadPool> thread_pool = std::make_shared<ThreadPool>(1);
  const bool started = thread_pool->Start();
  if (!started) {
    std::ostringstream message_stream;
    message_stream << "Failed to start ThreadPool for tag="
                   << resolved_tag.value;
    throw std::runtime_error(message_stream.str());
  }

  thread_pool_dict_.emplace(resolved_tag, thread_pool);
  return resolved_tag;
}

} // namespace ctx
} // namespace logger
