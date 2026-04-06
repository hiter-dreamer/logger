#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>

#include "compress/compress.h"
#include "context/context.h"
#include "context/space.h"
#include "crypt/crypt.h"
#include "logger/sinks/effective_protocol.h"
#include "logger/sinks/sink.h"
#include "mmap/mmap_aux.h"

namespace logger {

class EffectiveSink final : public LogSink {
 public:
  struct Conf {
    std::filesystem::path dir; // 文件目录
    std::string prefix; // 文件名前缀，命名格式：{prefix}_{datatime}.log
    std::string pub_key;              // 公钥
    std::chrono::minutes interval{5}; // 淘汰间隔
    megabytes single_size{4};         // 单个文件大小
    megabytes total_size{100};        // 总文件大小
  };
  explicit EffectiveSink(Conf conf);

  ~EffectiveSink() override;

  void Log(const LogMsg& msg) override;

  void SetFormatter(std::unique_ptr<Formatter> formatter) override;

  void Flush() override;

 private:
  enum class FlushState {
    kIdle,
    kScheduled,
    kRunning,
  };

  void SwapCachesLocked();

  bool ShouldTriggerFlushLocked() const;

  bool ShouldForceFlushLocked() const;

  bool ShouldApplyBackpressureLocked(size_t next_write_bytes) const;

  bool HasPendingFlushWorkLocked() const;

  bool TryScheduleFlushLocked(bool force_flush);

  size_t GetMasterCacheLimitBytes() const;

  size_t GetTrackedLogSize() const;

  size_t GetItemWireSize(size_t payload_size) const;

  void InitTrackedLogSize();

  void WriteItemToMasterCacheLocked(const void* data, uint32_t size);

  void PostFlushTask();

  void FlushSlaveCacheToFile();

  std::filesystem::path ResolveLogFilePathLocked();

  void TrimLogFiles();

 private:
  Conf conf_;
  std::mutex mutex_;
  std::mutex file_mutex_;
  std::unique_ptr<Formatter> formatter_;
  ctx::ThreadPoolTag flush_threadpool_tag_{0};
  ctx::ThreadPoolTag eliminate_threadpool_tag_{0};
  std::unique_ptr<crypt::Crypt> crypt_;
  std::unique_ptr<compress::Compression> compress_;
  std::unique_ptr<MmapAux> master_cache_;
  std::unique_ptr<MmapAux> slave_cache_;
  std::filesystem::path log_file_path_;
  std::string client_pub_key_;
  std::string compressed_buf_;
  std::string encryped_buf_;
  std::atomic<bool> is_stopping_{false};
  FlushState flush_state_{FlushState::kIdle};
  std::optional<ctx::RepeatedTaskId> eliminate_task_id_;
  std::atomic<size_t> tracked_log_size_{0};
};

} // namespace logger
