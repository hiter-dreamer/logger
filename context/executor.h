#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "context/threadpool.h"

namespace logger {
namespace ctx {

using Task = std::function<void(void)>;

struct ThreadPoolTag {
  uint64_t value;

  explicit ThreadPoolTag(uint64_t raw_value) : value(raw_value) {}

  bool operator==(const ThreadPoolTag &other) const {
    return value == other.value;
  }

  bool operator!=(const ThreadPoolTag &other) const {
    return value != other.value;
  }
};

struct RepeatedTaskId {
  uint64_t value;

  explicit RepeatedTaskId(uint64_t raw_value) : value(raw_value) {}

  bool operator==(const RepeatedTaskId &other) const {
    return value == other.value;
  }

  bool operator!=(const RepeatedTaskId &other) const {
    return value != other.value;
  }
};

struct ThreadPoolTagHash {
  size_t operator()(const ThreadPoolTag &tag) const {
    return std::hash<uint64_t>{}(tag.value);
  }
};

struct RepeatedTaskIdHash {
  size_t operator()(const RepeatedTaskId &task_id) const {
    return std::hash<uint64_t>{}(task_id.value);
  }
};

class Executor {
public:
  Executor();
  ~Executor();

  Executor(const Executor &other) = delete;
  Executor &operator=(const Executor &other) = delete;

  ThreadPoolTag AddThreadPool(const ThreadPoolTag &tag);

  void PostTask(const ThreadPoolTag &tag, Task task);

  template <typename DurationRep, typename DurationPeriod>
  void PostDelayedTask(const ThreadPoolTag &pool_tag, Task task,
                       const std::chrono::duration<DurationRep, DurationPeriod>
                           &delay_duration) {
    Task dispatch_task =
        std::bind(&Executor::PostTask, this, pool_tag, std::move(task));

    executor_timer_->Start();
    executor_timer_->PostDelayedTask(
        std::move(dispatch_task),
        std::chrono::duration_cast<std::chrono::microseconds>(delay_duration));
  }

  template <typename DurationRep, typename DurationPeriod>
  RepeatedTaskId PostRepeatedTask(
      const ThreadPoolTag &pool_tag, Task task,
      const std::chrono::duration<DurationRep, DurationPeriod> &repeat_interval,
      uint64_t repeat_num) {
    Task dispatch_task =
        std::bind(&Executor::PostTask, this, pool_tag, std::move(task));

    executor_timer_->Start();

    return executor_timer_->PostRepeatedTask(
        std::move(dispatch_task),
        std::chrono::duration_cast<std::chrono::microseconds>(repeat_interval),
        repeat_num);
  }

  void CancelRepeatedTask(RepeatedTaskId task_id) {
    executor_timer_->CancelRepeatedTask(task_id);
  }

  template <typename F, typename... Args>
  decltype(auto) PostRetTask(const ThreadPoolTag &pool_tag, F &&f,
                             Args &&...args) {
    std::shared_ptr<ThreadPool> target_thread_pool =
        executor_context_->GetThreadPool(pool_tag);
    return target_thread_pool->RunRetTask(std::forward<F>(f),
                                          std::forward<Args>(args)...);
  }

private:
  class ExecutorTimer {

  public:
    ExecutorTimer();
    ~ExecutorTimer();

    ExecutorTimer(const ExecutorTimer &other) = delete;
    ExecutorTimer &operator=(const ExecutorTimer &other) = delete;

    bool Start();
    void Stop();

    void PostDelayedTask(Task task,
                         const std::chrono::microseconds &delay_duration);
    RepeatedTaskId
    PostRepeatedTask(Task task,
                     const std::chrono::microseconds &repeat_interval,
                     uint64_t repeat_num);
    void CancelRepeatedTask(RepeatedTaskId task_id);

  public:
    struct ScheduledTask {
      std::chrono::time_point<std::chrono::high_resolution_clock> time_point;
      Task task;
      std::optional<RepeatedTaskId> repeated_id;

      bool operator<(const ScheduledTask &other) const {
        return this->time_point > other.time_point;
      }
    };

  private:
    void RunLoop();
    void PushScheduledTask(ScheduledTask scheduled_task);
    bool IsRepeatedTaskActive(const RepeatedTaskId &repeated_task_id);
    void FinishRepeatedTask(const RepeatedTaskId &repeated_task_id);
    Task BuildRepeatedTask(Task task,
                           std::chrono::microseconds repeat_interval,
                           RepeatedTaskId repeated_task_id,
                           uint64_t repeat_num);
    void ScheduleRepeatedTask(Task task,
                              const std::chrono::microseconds &repeat_interval,
                              RepeatedTaskId repeated_task_id,
                              uint64_t repeat_num);
    void ScheduleTask(Task task, std::chrono::microseconds scheduled_delay,
                      std::optional<RepeatedTaskId> repeated_task_id,
                      uint64_t repeated_num);
    RepeatedTaskId GetNextRepeatedTaskId() {
      return RepeatedTaskId{next_repeated_task_id_.fetch_add(1)};
    }

  private:
    std::priority_queue<ScheduledTask> scheduled_tasks_;
    std::mutex mutex_;
    std::condition_variable scheduled_task_cv_;
    std::atomic<bool> is_running_;
    std::shared_ptr<ThreadPool> timer_thread_pool_;
    std::thread timer_thread_;

    std::atomic<uint64_t> next_repeated_task_id_;
    std::unordered_set<RepeatedTaskId, RepeatedTaskIdHash>
        active_repeated_task_ids_;
  };

  class ExecutorContext {
  public:
    ExecutorContext() = default;
    ~ExecutorContext() = default;

    ExecutorContext(const ExecutorContext &other) = delete;
    ExecutorContext &operator=(const ExecutorContext &other) = delete;

    ThreadPoolTag AddThreadPool(const ThreadPoolTag &tag);

  private:
    std::shared_ptr<ThreadPool> GetThreadPool(const ThreadPoolTag &tag);

    ThreadPoolTag GetNextThreadPoolTag();

    friend class Executor;

  private:
    std::unordered_map<ThreadPoolTag, std::shared_ptr<ThreadPool>,
                       ThreadPoolTagHash>
        thread_pool_dict_;
    std::mutex mutex_;
    std::atomic<uint64_t> next_thread_pool_tag_{1};
  };

private:
  std::unique_ptr<ExecutorContext> executor_context_;
  std::unique_ptr<ExecutorTimer> executor_timer_;
};

} // namespace ctx
} // namespace logger
