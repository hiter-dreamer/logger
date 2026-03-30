#include "context/executor.h"

#include <sstream>
#include <utility>

namespace logger {
namespace ctx {

namespace {

std::string BuildMissingThreadPoolMessage(const ThreadPoolTag &tag) {
  std::ostringstream message_stream;
  message_stream << "ThreadPool not found for tag=" << tag.value;
  return message_stream.str();
}

std::chrono::microseconds
ValidateDelay(const std::chrono::microseconds &delay_duration) {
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

ThreadPoolTag Executor::AddThreadPool(const ThreadPoolTag &tag) {
  return executor_context_->AddThreadPool(tag);
}

void Executor::PostTask(const ThreadPoolTag &tag, Task task) {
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
    Task task, const std::chrono::microseconds &delay_duration) {
  ScheduleTask(std::move(task), ValidateDelay(delay_duration), std::nullopt, 1);
}

RepeatedTaskId Executor::ExecutorTimer::PostRepeatedTask(
    Task task, const std::chrono::microseconds &repeat_interval,
    uint64_t repeat_num) {
  const RepeatedTaskId repeated_task_id = GetNextRepeatedTaskId();
  ScheduleRepeatedTask(std::move(task), ValidateDelay(repeat_interval),
                       repeated_task_id, repeat_num);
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
      scheduled_task_cv_.wait_until(
          lock, next_scheduled_task.time_point, [this, &next_scheduled_task]() {
            return !is_running_.load() || scheduled_tasks_.empty() ||
                   scheduled_tasks_.top().time_point <
                       next_scheduled_task.time_point;
          });
      continue;
    }

    scheduled_tasks_.pop();
    const bool should_run =
        !next_scheduled_task.repeated_id.has_value() ||
        active_repeated_task_ids_.find(next_scheduled_task.repeated_id.value()) !=
            active_repeated_task_ids_.end();
    lock.unlock();
    if (should_run) {
      timer_thread_pool_->RunTask(next_scheduled_task.task);
    }
    lock.lock();
  }
}

void Executor::ExecutorTimer::PushScheduledTask(ScheduledTask scheduled_task) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    scheduled_tasks_.push(std::move(scheduled_task));
  }
  scheduled_task_cv_.notify_all();
}

bool Executor::ExecutorTimer::IsRepeatedTaskActive(
    const RepeatedTaskId &repeated_task_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!is_running_.load()) {
    return false;
  }
  return active_repeated_task_ids_.find(repeated_task_id) !=
         active_repeated_task_ids_.end();
}

void Executor::ExecutorTimer::FinishRepeatedTask(
    const RepeatedTaskId &repeated_task_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  active_repeated_task_ids_.erase(repeated_task_id);
  scheduled_task_cv_.notify_all();
}

Task Executor::ExecutorTimer::BuildRepeatedTask(
    Task task, std::chrono::microseconds repeat_interval,
    RepeatedTaskId repeated_task_id, uint64_t repeat_num) {
  if (repeat_num == 1) {
    return [this, repeated_task_id, task = std::move(task)]() mutable {
      task();
      FinishRepeatedTask(repeated_task_id);
    };
  }

  if (repeat_num == 0) {
    return [this, repeated_task_id, repeat_interval,
            task = std::move(task)]() mutable {
      task();
      if (!IsRepeatedTaskActive(repeated_task_id)) {
        return;
      }
      ScheduleTask(std::move(task), repeat_interval, repeated_task_id, 0);
    };
  }

  return [this, repeated_task_id, repeat_interval, repeat_num,
          task = std::move(task)]() mutable {
    task();
    if (!IsRepeatedTaskActive(repeated_task_id)) {
      return;
    }
    ScheduleTask(std::move(task), repeat_interval, repeated_task_id,
                 repeat_num - 1);
  };
}

void Executor::ExecutorTimer::ScheduleRepeatedTask(
    Task task, const std::chrono::microseconds &repeat_interval,
    RepeatedTaskId repeated_task_id, uint64_t repeat_num) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    active_repeated_task_ids_.insert(repeated_task_id);
  }
  ScheduleTask(std::move(task), repeat_interval, repeated_task_id, repeat_num);
}

void Executor::ExecutorTimer::ScheduleTask(
    Task task, std::chrono::microseconds scheduled_delay,
    std::optional<RepeatedTaskId> repeated_task_id, uint64_t repeated_num) {
  if (!is_running_.load()) {
    throw std::runtime_error("ExecutorTimer is not running");
  }

  Task scheduled_task = std::move(task);
  if (repeated_task_id.has_value()) {
    scheduled_task =
        BuildRepeatedTask(std::move(scheduled_task), scheduled_delay,
                          repeated_task_id.value(), repeated_num);
  }

  PushScheduledTask(ScheduledTask{
      std::chrono::high_resolution_clock::now() + scheduled_delay,
      std::move(scheduled_task), repeated_task_id});
}

std::shared_ptr<ThreadPool>
Executor::ExecutorContext::GetThreadPool(const ThreadPoolTag &tag) {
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
Executor::ExecutorContext::AddThreadPool(const ThreadPoolTag &tag) {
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
