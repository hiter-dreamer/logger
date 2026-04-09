#include <benchmark/benchmark.h>
#include <spdlog/async.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "crypt/crypt.h"
#include "logger/log_common.h"
#include "logger/log_handle.h"
#include "logger/sinks/effective_log_file_manager.h"
#include "logger/sinks/effective_sink.h"

namespace {

constexpr std::uint64_t kLogicalBytesPerCase = 64ULL * 1024ULL * 1024ULL;
constexpr size_t kAsyncQueueSize = 262144;
constexpr size_t kAsyncWorkerCount = 1;

struct EffectiveBenchmarkContext {
  std::filesystem::path log_dir;
  std::shared_ptr<logger::EffectiveSink> sink;
  std::unique_ptr<logger::LogHandle> handle;
  std::string payload;
};

struct SpdlogBenchmarkContext {
  std::filesystem::path log_file;
  std::shared_ptr<spdlog::logger> logger;
  std::string payload;
};

template <typename Context>
struct SharedCaseState {
  static std::mutex mutex;
  static std::condition_variable cv;
  static std::shared_ptr<Context> context;
  static std::string key;
  static int ready_threads;
  static int leaving_threads;
  static int barrier_threads;
  static int barrier_phase;
};

template <typename Context>
std::mutex SharedCaseState<Context>::mutex;

template <typename Context>
std::condition_variable SharedCaseState<Context>::cv;

template <typename Context>
std::shared_ptr<Context> SharedCaseState<Context>::context;

template <typename Context>
std::string SharedCaseState<Context>::key;

template <typename Context>
int SharedCaseState<Context>::ready_threads = 0;

template <typename Context>
int SharedCaseState<Context>::leaving_threads = 0;

template <typename Context>
int SharedCaseState<Context>::barrier_threads = 0;

template <typename Context>
int SharedCaseState<Context>::barrier_phase = 0;

std::filesystem::path GetBenchmarkRootDir() {
  return std::filesystem::temp_directory_path() / "logger_benchmark_compare";
}

std::string MakePayload(size_t payload_size) {
  if (payload_size == 0) {
    throw std::invalid_argument("payload_size must be greater than zero");
  }
  static constexpr char kAlphabet[] =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

  std::string payload(payload_size, '0');
  std::uint32_t state = 0x12345678U;
  for (char& ch : payload) {
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    ch = kAlphabet[state % (sizeof(kAlphabet) - 1U)];
  }
  return payload;
}

std::size_t CalculateMessagesPerThread(const benchmark::State& state) {
  const std::size_t payload_size = static_cast<std::size_t>(state.range(0));
  const std::size_t thread_count = static_cast<std::size_t>(state.threads());
  if (payload_size == 0U) {
    throw std::invalid_argument("payload_size must be greater than 0");
  }
  if (thread_count == 0U) {
    throw std::invalid_argument("thread_count must be greater than 0");
  }

  const std::uint64_t total_messages =
      (kLogicalBytesPerCase + static_cast<std::uint64_t>(payload_size) - 1ULL) /
      static_cast<std::uint64_t>(payload_size);
  return static_cast<std::size_t>(
      (total_messages + static_cast<std::uint64_t>(thread_count) - 1ULL) /
      static_cast<std::uint64_t>(thread_count));
}

std::string MakeCaseKey(const benchmark::State& state,
                        std::string_view backend_name) {
  std::ostringstream oss;
  oss << backend_name << "_payload_" << state.range(0) << "_threads_"
      << state.threads();
  return oss.str();
}

logger::SourceLocation GetBenchmarkLocation() {
  return logger::SourceLocation{"logger_benchmark_round1.cc", 1,
                                "BenchmarkLogWrite"};
}

template <typename Context>
using CreateContextFn = std::function<std::shared_ptr<Context>()>;

template <typename Context>
using CleanupContextFn = std::function<void(const std::shared_ptr<Context>&)>;

template <typename Context>
std::shared_ptr<Context> AcquireContext(const std::string& case_key,
                                        int thread_index,
                                        int threads,
                                        const CreateContextFn<Context>& create) {
  std::unique_lock<std::mutex> lock(SharedCaseState<Context>::mutex);
  if (thread_index == 0) {
    if (SharedCaseState<Context>::context != nullptr) {
      throw std::runtime_error("benchmark context was not released");
    }
    SharedCaseState<Context>::key = case_key;
    SharedCaseState<Context>::context = create();
    SharedCaseState<Context>::ready_threads = 1;
    SharedCaseState<Context>::leaving_threads = 0;
    SharedCaseState<Context>::barrier_threads = 0;
    SharedCaseState<Context>::barrier_phase = 0;
    SharedCaseState<Context>::cv.notify_all();
  } else {
    SharedCaseState<Context>::cv.wait(lock, [&case_key]() {
      return SharedCaseState<Context>::context != nullptr &&
             SharedCaseState<Context>::key == case_key;
    });
    SharedCaseState<Context>::ready_threads += 1;
    SharedCaseState<Context>::cv.notify_all();
  }

  SharedCaseState<Context>::cv.wait(lock, [threads]() {
    return SharedCaseState<Context>::ready_threads == threads;
  });
  return SharedCaseState<Context>::context;
}

template <typename Context>
void WaitForBarrier(int threads) {
  std::unique_lock<std::mutex> lock(SharedCaseState<Context>::mutex);
  const int current_phase = SharedCaseState<Context>::barrier_phase;
  SharedCaseState<Context>::barrier_threads += 1;
  if (SharedCaseState<Context>::barrier_threads == threads) {
    SharedCaseState<Context>::barrier_threads = 0;
    SharedCaseState<Context>::barrier_phase += 1;
    SharedCaseState<Context>::cv.notify_all();
    return;
  }
  SharedCaseState<Context>::cv.wait(lock, [current_phase]() {
    return SharedCaseState<Context>::barrier_phase != current_phase;
  });
}

template <typename Context>
void ReleaseContext(const std::string& case_key,
                    int threads,
                    const CleanupContextFn<Context>& cleanup) {
  std::shared_ptr<Context> context_to_cleanup;
  {
    std::unique_lock<std::mutex> lock(SharedCaseState<Context>::mutex);
    if (SharedCaseState<Context>::context == nullptr ||
        SharedCaseState<Context>::key != case_key) {
      throw std::runtime_error("benchmark context key mismatch");
    }
    SharedCaseState<Context>::leaving_threads += 1;
    if (SharedCaseState<Context>::leaving_threads == threads) {
      context_to_cleanup = SharedCaseState<Context>::context;
      SharedCaseState<Context>::context.reset();
      SharedCaseState<Context>::key.clear();
      SharedCaseState<Context>::ready_threads = 0;
      SharedCaseState<Context>::leaving_threads = 0;
      SharedCaseState<Context>::cv.notify_all();
    } else {
      SharedCaseState<Context>::cv.wait(lock, []() {
        return SharedCaseState<Context>::context == nullptr;
      });
      return;
    }
  }

  cleanup(context_to_cleanup);
}

std::shared_ptr<EffectiveBenchmarkContext> CreateEffectiveContext(
    const benchmark::State& state,
    const std::string& case_key) {
  const size_t payload_size = static_cast<size_t>(state.range(0));
  const std::filesystem::path log_dir = GetBenchmarkRootDir() / case_key;
  std::filesystem::remove_all(log_dir);
  std::filesystem::create_directories(log_dir);

  const logger::crypt::ECDHKeyPair key_pair = logger::crypt::GenECDHKey();
  logger::EffectiveSink::Config config{
      log_dir,
      "effective_logger_benchmark",
      key_pair.public_key,
      std::chrono::minutes(60),
      logger::megabytes(512),
      logger::gigabytes(4),
      65536,
      1,
      std::nullopt,
  };
  auto sink = std::make_shared<logger::EffectiveSink>(config);
  auto handle = std::make_unique<logger::LogHandle>(sink);
  handle->SetLevel(logger::LogLevel::kInfo);

  auto context = std::make_shared<EffectiveBenchmarkContext>();
  context->log_dir = log_dir;
  context->sink = sink;
  context->handle = std::move(handle);
  context->payload = MakePayload(payload_size);
  return context;
}

void CleanupEffectiveContext(
    const std::shared_ptr<EffectiveBenchmarkContext>& context) {
  if (context == nullptr) {
    throw std::invalid_argument("effective benchmark context is null");
  }
  context->sink->Flush();
}

void LogWithEffectiveLogger(const EffectiveBenchmarkContext& context) {
  context.handle->Log(GetBenchmarkLocation(), logger::LogLevel::kInfo,
                      context.payload);
}

void DrainEffectiveLogger(const EffectiveBenchmarkContext& context) {
  context.sink->Flush();
}

void SetEffectiveWritePathCounters(
    benchmark::State& state, const logger::EffectiveWritePathStats& stats) {
  const double append_chunk_count = static_cast<double>(stats.append_chunk_count);
  const double flush_count = static_cast<double>(stats.flush_count);
  const double append_total_ns =
      static_cast<double>(stats.append_chunk_total_ns);
  const double append_ns_per_chunk =
      append_chunk_count == 0.0 ? 0.0 : append_total_ns / append_chunk_count;
  const double flush_ns_per_flush =
      flush_count == 0.0 ? 0.0
                         : static_cast<double>(stats.flush_ns) / flush_count;
  const double flush_per_chunk =
      append_chunk_count == 0.0 ? 0.0 : flush_count / append_chunk_count;
  const double resolve_pct =
      append_total_ns == 0.0
          ? 0.0
          : static_cast<double>(stats.resolve_path_ns) * 100.0 / append_total_ns;
  const double open_pct =
      append_total_ns == 0.0
          ? 0.0
          : static_cast<double>(stats.open_stream_ns) * 100.0 / append_total_ns;
  const double write_header_pct =
      append_total_ns == 0.0
          ? 0.0
          : static_cast<double>(stats.write_header_ns) * 100.0 / append_total_ns;
  const double write_payload_pct =
      append_total_ns == 0.0
          ? 0.0
          : static_cast<double>(stats.write_payload_ns) * 100.0 / append_total_ns;
  const double flush_pct =
      append_total_ns == 0.0
          ? 0.0
          : static_cast<double>(stats.flush_ns) * 100.0 / append_total_ns;

  state.counters["append_chunk_count"] = append_chunk_count;
  state.counters["flush_count"] = flush_count;
  state.counters["append_ns_per_chunk"] = append_ns_per_chunk;
  state.counters["flush_ns_per_flush"] = flush_ns_per_flush;
  state.counters["flush_per_chunk"] = flush_per_chunk;
  state.counters["resolve_pct"] = resolve_pct;
  state.counters["open_pct"] = open_pct;
  state.counters["write_header_pct"] = write_header_pct;
  state.counters["write_payload_pct"] = write_payload_pct;
  state.counters["flush_pct"] = flush_pct;
}

std::shared_ptr<SpdlogBenchmarkContext> CreateSpdlogContext(
    const benchmark::State& state,
    const std::string& case_key) {
  const size_t payload_size = static_cast<size_t>(state.range(0));
  const std::filesystem::path log_dir = GetBenchmarkRootDir() / case_key;
  std::filesystem::remove_all(log_dir);
  std::filesystem::create_directories(log_dir);

  const std::filesystem::path log_file = log_dir / "spdlog_async.log";
  spdlog::init_thread_pool(kAsyncQueueSize, kAsyncWorkerCount);
  auto logger = spdlog::create_async<spdlog::sinks::basic_file_sink_mt>(
      case_key, log_file.string(), true);
  logger->set_pattern("%v");
  logger->set_level(spdlog::level::info);
  logger->flush_on(spdlog::level::off);

  auto context = std::make_shared<SpdlogBenchmarkContext>();
  context->log_file = log_file;
  context->logger = logger;
  context->payload = MakePayload(payload_size);
  return context;
}

void CleanupSpdlogContext(const std::shared_ptr<SpdlogBenchmarkContext>& context) {
  if (context == nullptr) {
    throw std::invalid_argument("spdlog benchmark context is null");
  }
}

void LogWithSpdlog(const SpdlogBenchmarkContext& context) {
  context.logger->info("{}", context.payload);
}

void DrainSpdlogAsync(const SpdlogBenchmarkContext& context) {
  context.logger->flush();
  spdlog::shutdown();
}

template <typename Context>
using LogContextFn = std::function<void(const Context&)>;

template <typename Context>
using DrainContextFn = std::function<void(const Context&)>;

template <typename Context>
void RunBenchmark(benchmark::State& state,
                  std::string_view backend_name,
                  const CreateContextFn<Context>& create,
                  const CleanupContextFn<Context>& cleanup,
                  const LogContextFn<Context>& log_once,
                  const DrainContextFn<Context>& drain) {
  const std::string case_key = MakeCaseKey(state, backend_name);
  const std::size_t messages_per_thread = CalculateMessagesPerThread(state);
  const std::shared_ptr<Context> context =
      AcquireContext<Context>(case_key, state.thread_index(), state.threads(),
                              create);

  for (auto _ : state) {
    WaitForBarrier<Context>(state.threads());
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t iteration = 0; iteration < messages_per_thread;
         ++iteration) {
      log_once(*context);
    }
    WaitForBarrier<Context>(state.threads());
    if (state.thread_index() == 0) {
      drain(*context);
    }
    WaitForBarrier<Context>(state.threads());
    const auto end = std::chrono::steady_clock::now();
    const std::chrono::duration<double> elapsed = end - start;
    state.SetIterationTime(elapsed.count());
  }

  ReleaseContext<Context>(case_key, state.threads(), cleanup);
  state.SetItemsProcessed(static_cast<int64_t>(messages_per_thread));
  state.SetBytesProcessed(static_cast<int64_t>(messages_per_thread) *
                          static_cast<int64_t>(state.range(0)));
}

void BM_EffectiveLogger(benchmark::State& state) {
  const std::string case_key = MakeCaseKey(state, "effective_logger");
  const std::size_t messages_per_thread = CalculateMessagesPerThread(state);
  const std::shared_ptr<EffectiveBenchmarkContext> context =
      AcquireContext<EffectiveBenchmarkContext>(
          case_key, state.thread_index(), state.threads(),
          [&state]() {
            return CreateEffectiveContext(state,
                                          MakeCaseKey(state, "effective_logger"));
          });

  for (auto _ : state) {
    WaitForBarrier<EffectiveBenchmarkContext>(state.threads());
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t iteration = 0; iteration < messages_per_thread;
         ++iteration) {
      LogWithEffectiveLogger(*context);
    }
    WaitForBarrier<EffectiveBenchmarkContext>(state.threads());
    if (state.thread_index() == 0) {
      DrainEffectiveLogger(*context);
    }
    WaitForBarrier<EffectiveBenchmarkContext>(state.threads());
    const auto end = std::chrono::steady_clock::now();
    const std::chrono::duration<double> elapsed = end - start;
    state.SetIterationTime(elapsed.count());
  }

  if (state.thread_index() == 0) {
    SetEffectiveWritePathCounters(state, context->sink->GetWritePathStats());
  }
  ReleaseContext<EffectiveBenchmarkContext>(case_key, state.threads(),
                                            CleanupEffectiveContext);
  state.SetItemsProcessed(static_cast<int64_t>(messages_per_thread));
  state.SetBytesProcessed(static_cast<int64_t>(messages_per_thread) *
                          static_cast<int64_t>(state.range(0)));
}

void BM_SpdlogAsync(benchmark::State& state) {
  RunBenchmark<SpdlogBenchmarkContext>(
      state, "spdlog_async",
      [&state]() {
        return CreateSpdlogContext(state, MakeCaseKey(state, "spdlog_async"));
      },
      CleanupSpdlogContext, LogWithSpdlog, DrainSpdlogAsync);
}

} // namespace

BENCHMARK(BM_EffectiveLogger)
    ->Args({64})
    ->Args({128})
    ->Args({256})
    ->Args({512})
    ->Args({1024})
    ->Args({2048})
    ->Args({4096})
    ->Threads(1)
    ->Threads(4)
    ->Iterations(1)
    ->UseManualTime();

BENCHMARK(BM_SpdlogAsync)
    ->Args({64})
    ->Args({128})
    ->Args({256})
    ->Args({512})
    ->Args({1024})
    ->Args({2048})
    ->Args({4096})
    ->Threads(1)
    ->Threads(4)
    ->Iterations(1)
    ->UseManualTime();

BENCHMARK_MAIN();
