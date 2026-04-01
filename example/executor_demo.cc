#include "context/executor.h"

#include <chrono>
#include <future>
#include <iostream>
#include <thread>

int main() {
  logger::ctx::Executor executor;

  const logger::ctx::ThreadPoolTag worker_tag{1};
  const logger::ctx::ThreadPoolTag actual_worker_tag =
      executor.AddThreadPool(worker_tag);

  executor.PostTask(actual_worker_tag, []() {
    std::cout << "post task executed" << std::endl;
  });

  executor.PostDelayedTask(actual_worker_tag,
                           []() {
                             std::cout << "delayed task executed" << std::endl;
                           },
                           std::chrono::milliseconds(50));

  const logger::ctx::RepeatedTaskId repeated_task_id =
      executor.PostRepeatedTask(actual_worker_tag,
                                []() {
                                  std::cout << "repeated task executed"
                                            << std::endl;
                                },
                                std::chrono::milliseconds(80), 3);

  std::future<int> future =
      executor.PostRetTask(actual_worker_tag, []() { return 42; });
  std::cout << "ret task result=" << future.get() << std::endl;

  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  executor.CancelRepeatedTask(repeated_task_id);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  return 0;
}
