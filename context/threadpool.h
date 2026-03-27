#pragma once

#include <cstddef>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

namespace logger {
namespace ctx {
class ThreadPool {
public:
  explicit ThreadPool(size_t thread_count)
      : thread_count_(thread_count), state_(PoolState::kStopped) {
  }
  ThreadPool(const ThreadPool &other) = delete;
  ThreadPool &operator=(const ThreadPool &other) = delete;

  ~ThreadPool() { Stop(); }

  bool Start();
  void Stop();

  //不关心返回值的任务，如日志、IO、后台任务
  template <typename F, typename... Args> void RunTask(F &&f, Args &&...args) {
    auto task = std::bind(std::forward<F>(f), std::forward<Args>(args)...);
    {
      std::lock_guard<std::mutex> lock(this->task_mutex_);
      if (this->state_ != PoolState::kRunning) {
        throw std::runtime_error("ThreadPool is not available");
      }
      this->tasks_.emplace([task = std::move(task)]() { task(); });
    }
    this->task_cv_.notify_one();
  }
  // 关心返回值的任务，如计算任务
  template <typename F, typename... Args>
  auto RunRetTask(F &&f, Args &&...args)
      -> std::future<std::invoke_result_t<F, Args...>> {
    using return_type = std::invoke_result_t<F, Args...>;
    auto task = std::make_shared<std::packaged_task<return_type()>>(
        std::bind(std::forward<F>(f), std::forward<Args>(args)...));
    auto res = task->get_future();
    {
      std::lock_guard<std::mutex> lock(this->task_mutex_);
      if (this->state_ != PoolState::kRunning) {
        throw std::runtime_error("ThreadPool is not available");
      }
      this->tasks_.emplace([task = std::move(task)]() { (*task)(); });
    }
    this->task_cv_.notify_one();
    return res;
  }

private:
  enum class PoolState {
    kStopped,
    kRunning,
    kStopping,
  };

  void AddThread();

private:
  using Task = std::function<void()>;

private:
  std::vector<std::thread> workers_threads_;
  std::queue<Task> tasks_;

  std::mutex lifecycle_mutex_;
  std::mutex task_mutex_;
  std::condition_variable task_cv_;

  size_t thread_count_;
  PoolState state_;
};
} // namespace ctx

} // namespace logger
