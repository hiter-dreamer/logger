#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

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
    std::string business_name; // 业务名称，目录结构：{dir}/{business}/{date}
    std::string receiver_public_key;       // 接收端公钥
    std::chrono::minutes trim_interval{5}; // 淘汰间隔
    megabytes max_single_file_size{4};     // 单个文件大小
    megabytes max_total_file_size{100};    // 总文件大小
    size_t max_pending_messages{4096};     // 前处理队列最大条数
    int compression_level{1};              // zstd压缩级别
    std::optional<size_t> chunk_target_bytes; // 固定chunk阈值，为空时走比例阈值
  };
  explicit EffectiveSink(Config config);

  ~EffectiveSink() override;

  void Log(const LogMsg& msg) override;

  void SetFormatter(std::unique_ptr<Formatter> formatter) override;

  void Flush() override;

  bool HasBackgroundError() const;

  uint64_t GetBackgroundErrorCount() const;

  std::string GetLastBackgroundError() const;

  uint64_t GetDroppedMessageCount() const;

  std::string GetLastDropReason() const;

 private:
  struct PendingMessage {
    LogMsg msg;
    size_t reserved_bytes;
  };

  struct ProcessedMessage {
    size_t payload_offset;
    uint32_t payload_size;
    size_t reserved_bytes;
    size_t write_bytes;
  };

  struct ProcessedBatch {
    std::string encrypted_payload_buffer;
    std::vector<ProcessedMessage> messages;
  };

  struct ProcessBatch {
    uint64_t batch_id;
    std::vector<PendingMessage> messages;
  };

  enum class FlushState {
    kIdle,
    kScheduled,
    kRunning,
  };

  enum class WriteState {
    kIdle,
    kScheduled,
    kRunning,
  };

  bool HasPendingProcessWorkLocked() const;

  bool HasPendingWriteWorkLocked() const;

  bool HasPendingWorkLocked() const;

  std::vector<ctx::ThreadPoolTag> CollectProcessTasksToStartLocked();

  void SwapWriteCachesLocked();

  bool ShouldTriggerFlushLocked() const;

  bool ShouldForceFlushLocked() const;

  bool ShouldBlockProducerLocked(size_t next_write_bytes) const;

  bool HasPendingFlushWorkLocked() const;

  bool TryStartFlushLocked(bool force_flush);

  bool WouldExceedInFlightCapacityLocked(size_t reserved_bytes) const;

  void ReleaseReservedCapacityLocked(size_t reserved_bytes);

  size_t GetActiveCacheLimitBytes() const;

  size_t GetMaxInFlightBytes() const;

  size_t GetMaxChunkPayloadBytes() const;

  size_t GetEncryptedPayloadUpperBound(size_t compressed_payload_size) const;

  size_t GetItemRecordSize(size_t payload_size) const;

  size_t EstimateReservedBytes(const LogMsg& msg) const;

  void WriteItemToActiveCacheLocked(const void* data, uint32_t size);

  std::optional<ProcessBatch> TakePendingBatchLocked();

  void PostProcessTask(const ctx::ThreadPoolTag& worker_tag);

  void RunProcessTask();

  void ProcessBatchMessages(ProcessBatch process_batch);

  void ProcessPendingMessage(const PendingMessage& pending_message,
                             Formatter* formatter,
                             MemoryBuf* formatted_buf,
                             std::string* compressed_buf,
                             std::string* encrypted_payload_buffer,
                             compress::Compression* worker_compress,
                             crypt::Crypt* worker_crypt,
                             ProcessedBatch* processed_batch);

  bool TryStartWriteLocked();

  void PostWriteTask();

  void WriteReadyBatches();

  void WriteProcessedBatch(const ProcessedBatch& processed_batch);

  void WriteProcessedMessagesToActiveCacheLocked(
      const ProcessedBatch& processed_batch, size_t begin_index,
      size_t end_index);

  void PostFlushTask();

  void FlushSlaveCacheToFile();

  void TrimLogFiles();

  void RecordBackgroundError(const char* stage,
                             const std::string& error_message);

  void RecordDroppedMessageLocked(const LogMsg& msg, const char* reason);

  void ResetProcessStateAfterFailure();

  void ResetFlushStateAfterFailure();

 private:
  Config config_;
  std::mutex mutex_;
  mutable std::mutex background_error_mutex_;
  mutable std::mutex drop_message_mutex_;
  std::condition_variable queue_cv_;
  std::shared_ptr<Formatter> formatter_;
  std::vector<ctx::ThreadPoolTag> process_worker_tags_;
  ctx::ThreadPoolTag write_worker_tag_{0};
  ctx::ThreadPoolTag flush_worker_tag_{0};
  ctx::ThreadPoolTag trim_worker_tag_{0};
  std::unique_ptr<compress::Compression> compress_;
  std::unique_ptr<MmapAux> active_cache_;
  std::unique_ptr<MmapAux> flush_cache_;
  std::unique_ptr<EffectiveLogFileManager> log_file_manager_;
  std::string local_public_key_;
  std::string shared_secret_;
  std::string last_background_error_;
  std::string last_drop_reason_;
  std::deque<PendingMessage> pending_messages_;
  std::map<uint64_t, ProcessedBatch> ready_batches_;
  std::atomic<bool> is_stopping_{false};
  std::atomic<bool> has_background_error_{false};
  std::atomic<uint64_t> background_error_count_{0};
  std::atomic<uint64_t> dropped_message_count_{0};
  size_t inflight_message_count_{0};
  size_t reserved_pipeline_bytes_{0};
  size_t active_process_task_count_{0};
  size_t next_process_worker_index_{0};
  uint64_t next_batch_id_{0};
  uint64_t next_write_batch_id_{0};
  WriteState write_state_{WriteState::kIdle};
  FlushState flush_state_{FlushState::kIdle};
  std::optional<ctx::RepeatedTaskId> trim_task_id_;
};

} // namespace logger
