#include "context/threadpool.h"

#include <cstdio>
#include <exception>

namespace logger {
namespace ctx {
void ThreadPool::AddThread() {
  auto func = [this]() {
    for (;;) {
      Task task;
      {
        std::unique_lock<std::mutex> lock(this->task_mutex_);

        this->task_cv_.wait(lock, [this]() {
          return this->state_ != PoolState::kRunning || !this->tasks_.empty();
        });

        if (this->tasks_.empty()) {
          if (this->state_ == PoolState::kStopping ||
              this->state_ == PoolState::kStopped) {
            break;
          }
          continue;
        }
        task = std::move(this->tasks_.front());
        this->tasks_.pop();
      }
      try {
        task();
      } catch (const std::exception& ex) {
        std::fprintf(stderr, "ThreadPool task failed: %s\n", ex.what());
        std::fflush(stderr);
      } catch (...) {
        std::fprintf(stderr, "ThreadPool task failed: unknown exception\n");
        std::fflush(stderr);
      }
    }
  };
  this->workers_threads_.emplace_back(std::move(func));
}

bool ThreadPool::Start() {
  std::lock_guard<std::mutex> lifecycle_lock(this->lifecycle_mutex_);
  {
    std::lock_guard<std::mutex> lock(this->task_mutex_);
    if (this->state_ == PoolState::kRunning) {
      return false;
    }
    this->state_ = PoolState::kRunning;
  }

  for (size_t i = 0; i < this->thread_count_; ++i) {
    AddThread();
  }
  return true;
}

void ThreadPool::Stop() {
  std::lock_guard<std::mutex> lifecycle_lock(this->lifecycle_mutex_);
  {
    std::lock_guard<std::mutex> lock(this->task_mutex_);
    if (this->state_ == PoolState::kStopped) {
      return;
    }
    if (this->state_ == PoolState::kStopping) {
      return;
    }
    this->state_ = PoolState::kStopping;
  }
  this->task_cv_.notify_all();
  for (auto &worker : this->workers_threads_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
  this->workers_threads_.clear();
  {
    std::lock_guard<std::mutex> lock(this->task_mutex_);
    this->state_ = PoolState::kStopped;
  }
}
} // namespace ctx

} // namespace logger
