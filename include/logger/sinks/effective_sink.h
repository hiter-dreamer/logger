#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

#include "compress/compress.h"
#include "context/context.h"
#include "context/space.h"
#include "crypt/crypt.h"
#include "logger/sinks/effective_protocol.h"
#include "logger/sinks/sink.h"
#include "mmap/mmap_aux.h"

namespace logger {

class EffectiveLogFileManager;

class EffectiveSink final : public LogSink {
 public:
  struct Config {
    std::filesystem::path dir; // 文件目录
    std::string business_name;        // 业务名称，目录结构：{dir}/{business}/{date}
    std::string receiver_public_key;  // 接收端公钥
    std::chrono::minutes trim_interval{5}; // 淘汰间隔
    megabytes max_single_file_size{4};     // 单个文件大小
    megabytes max_total_file_size{100};    // 总文件大小
  };
  explicit EffectiveSink(Config config);

  ~EffectiveSink() override;

  void Log(const LogMsg& msg) override;

  void SetFormatter(std::unique_ptr<Formatter> formatter) override;

  void Flush() override;

  bool HasBackgroundError() const;

  uint64_t GetBackgroundErrorCount() const;

  std::string GetLastBackgroundError() const;

 private:
  enum class FlushState {
    kIdle,
    kScheduled,
    kRunning,
  };

  void SwapWriteCachesLocked();

  bool ShouldTriggerFlushLocked() const;

  bool ShouldForceFlushLocked() const;

  bool ShouldBlockProducerLocked(size_t next_write_bytes) const;

  bool HasPendingFlushWorkLocked() const;

  bool TryStartFlushLocked(bool force_flush);

  size_t GetActiveCacheLimitBytes() const;

  size_t GetItemRecordSize(size_t payload_size) const;

  void WriteItemToActiveCacheLocked(const void* data, uint32_t size);

  void PostFlushTask();

  void FlushSlaveCacheToFile();

  void TrimLogFiles();

  void RecordBackgroundError(const char* stage, const std::string& error_message);

  void ResetFlushStateAfterFailure();

 private:
  Config config_;
  std::mutex mutex_;
  mutable std::mutex background_error_mutex_;
  std::unique_ptr<Formatter> formatter_;
  ctx::ThreadPoolTag flush_worker_tag_{0};
  ctx::ThreadPoolTag trim_worker_tag_{0};
  std::unique_ptr<crypt::Crypt> crypt_;
  std::unique_ptr<compress::Compression> compress_;
  std::unique_ptr<MmapAux> active_cache_;
  std::unique_ptr<MmapAux> flush_cache_;
  std::unique_ptr<EffectiveLogFileManager> log_file_manager_;
  std::string local_public_key_;
  std::string compressed_buf_;
  std::string encrypted_buf_;
  std::string last_background_error_;
  std::atomic<bool> is_stopping_{false};
  std::atomic<bool> has_background_error_{false};
  std::atomic<uint64_t> background_error_count_{0};
  FlushState flush_state_{FlushState::kIdle};
  std::optional<ctx::RepeatedTaskId> trim_task_id_;
};

} // namespace logger
