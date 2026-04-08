#include "logger/sinks/effective_sink.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include "compress/zstd_compress.h"
#include "context/executor.h"
#include "crypt/aes_crypt.h"
#include "logger/formatter/effective_formatter.h"
#include "logger/internal_log.h"
#include "logger/sinks/effective_log_file_manager.h"
#include "utils/sys_utils.h"
#include "utils/timer_count.h"

namespace logger {

namespace {

constexpr uint64_t kProcessWorkerTagBaseValue = 20001;
constexpr uint64_t kWriteWorkerThreadPoolTagValue = 20021;
constexpr uint64_t kFlushWriterThreadPoolTagValue = 20022;
constexpr uint64_t kTrimWorkerThreadPoolTagValue = 20023;
constexpr uint64_t kInfiniteRepeatCount = static_cast<uint64_t>(-1);
constexpr double kFlushTriggerRatio = 0.6;
constexpr double kFlushForceRatio = 0.8;
constexpr size_t kActiveCacheLimitFactor = 2;
constexpr size_t kEncryptNonceBytes = 12;
constexpr size_t kEncryptTagBytes = 16;
constexpr size_t kMaxProcessBatchMessages = 256;
constexpr size_t kProcessBatchTargetBytes = 256 * 1024;

size_t GetProcessWorkerCount() {
  const unsigned int hardware_threads = std::thread::hardware_concurrency();
  const size_t resolved_threads =
      hardware_threads == 0U ? 1U : static_cast<size_t>(hardware_threads);
  return std::min<size_t>(4, std::max<size_t>(1, resolved_threads));
}

} // namespace

EffectiveSink::EffectiveSink(Config config) : config_(std::move(config)) {
  LOG_INFO("EffectiveSink: "
           "dir={},business_name={},receiver_public_key_size={},trim_interval={"
           "},max_single_file_size={},max_total_file_size={}",
           config_.dir.string(), config_.business_name,
           config_.receiver_public_key.size(), config_.trim_interval.count(),
           config_.max_single_file_size.count(),
           config_.max_total_file_size.count());

  if (!std::filesystem::exists(config_.dir)) {
    std::filesystem::create_directories(config_.dir);
  }

  const size_t process_worker_count = GetProcessWorkerCount();
  process_worker_tags_.reserve(process_worker_count);
  for (size_t index = 0; index < process_worker_count; ++index) {
    process_worker_tags_.push_back(
        EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kProcessWorkerTagBaseValue +
                                                  index}));
  }
  write_worker_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kWriteWorkerThreadPoolTagValue});
  flush_worker_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kFlushWriterThreadPoolTagValue});
  trim_worker_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kTrimWorkerThreadPoolTagValue});

  formatter_ = std::make_shared<EffectiveFormatter>();
  const crypt::ECDHKeyPair ecdh_key_pair = crypt::GenECDHKey();
  const std::string local_private_key = ecdh_key_pair.private_key;
  local_public_key_ = ecdh_key_pair.public_key;
  shared_secret_ = crypt::GenECDHSharedSecret(local_private_key,
                                              config_.receiver_public_key);

  compress_ =
      std::make_unique<compress::ZstdCompress>(config_.compression_level);
  active_cache_ = std::make_unique<MmapAux>(config_.dir / "active_cache");
  flush_cache_ = std::make_unique<MmapAux>(config_.dir / "flush_cache");
  log_file_manager_ = std::make_unique<EffectiveLogFileManager>(
      config_.dir, config_.business_name, config_.max_single_file_size,
      config_.max_total_file_size);
  log_file_manager_->RecoverTrackedFileSize();

  if (!flush_cache_->Empty()) {
    flush_state_ = FlushState::kScheduled;
    PostFlushTask();
    WAIT_TASK_IDLE(flush_worker_tag_);
  }

  bool should_post_recovered_flush = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    should_post_recovered_flush = TryStartFlushLocked(true);
  }
  if (should_post_recovered_flush) {
    PostFlushTask();
  }
  if (flush_state_ != FlushState::kIdle) {
    WAIT_TASK_IDLE(flush_worker_tag_);
  }

  trim_task_id_ = POST_REPEATED_TASK(
      trim_worker_tag_,
      [this]() {
        try {
          TrimLogFiles();
        } catch (const std::exception& ex) {
          RecordBackgroundError("trim", ex.what());
        } catch (...) {
          RecordBackgroundError("trim", "unknown exception");
        }
      },
      config_.trim_interval, kInfiniteRepeatCount);
}

EffectiveSink::~EffectiveSink() {
  is_stopping_.store(true);
  queue_cv_.notify_all();
  if (trim_task_id_.has_value()) {
    EXECUTOR.CancelRepeatedTask(trim_task_id_.value());
  }
  try {
    Flush();
  } catch (const std::exception& ex) {
    RecordBackgroundError("destructor_flush", ex.what());
  } catch (...) {
    RecordBackgroundError("destructor_flush", "unknown exception");
  }
  WAIT_TASK_IDLE(write_worker_tag_);
  WAIT_TASK_IDLE(flush_worker_tag_);
  for (const ctx::ThreadPoolTag worker_tag : process_worker_tags_) {
    WAIT_TASK_IDLE(worker_tag);
  }
  WAIT_TASK_IDLE(trim_worker_tag_);
}

void EffectiveSink::Log(const LogMsg& msg) {
  const size_t reserved_bytes = EstimateReservedBytes(msg);
  std::vector<ctx::ThreadPoolTag> worker_tags;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    while (WouldExceedInFlightCapacityLocked(reserved_bytes) &&
           !is_stopping_.load()) {
      queue_cv_.wait(lock, [this, reserved_bytes]() {
        return is_stopping_.load() ||
               !WouldExceedInFlightCapacityLocked(reserved_bytes);
      });
    }
    if (is_stopping_.load()) {
      RecordDroppedMessageLocked(msg, "sink is stopping");
      return;
    }
    pending_messages_.push_back(PendingMessage{msg, reserved_bytes});
    inflight_message_count_ += 1;
    reserved_pipeline_bytes_ += reserved_bytes;
    worker_tags = CollectProcessTasksToStartLocked();
  }
  for (const ctx::ThreadPoolTag worker_tag : worker_tags) {
    PostProcessTask(worker_tag);
  }
}

void EffectiveSink::SetFormatter(std::unique_ptr<Formatter> formatter) {
  if (formatter == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::SetFormatter formatter is null");
  }
  std::shared_ptr<Formatter> shared_formatter(std::move(formatter));
  std::atomic_store_explicit(&formatter_, std::move(shared_formatter),
                             std::memory_order_release);
}

void EffectiveSink::Flush() {
  TimerCount("Flush");
  while (true) {
    std::vector<ctx::ThreadPoolTag> worker_tags;
    bool should_post_write_task = false;
    bool should_post_flush_task = false;
    const uint64_t background_error_count_before_wait =
        GetBackgroundErrorCount();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!HasPendingWorkLocked()) {
        break;
      }
      worker_tags = CollectProcessTasksToStartLocked();
      if (!HasPendingProcessWorkLocked()) {
        should_post_write_task = TryStartWriteLocked();
      }
      if (!HasPendingProcessWorkLocked() && !HasPendingWriteWorkLocked()) {
        should_post_flush_task = TryStartFlushLocked(true);
      }
    }
    for (const ctx::ThreadPoolTag worker_tag : worker_tags) {
      PostProcessTask(worker_tag);
    }
    if (should_post_write_task) {
      PostWriteTask();
    }
    if (should_post_flush_task) {
      PostFlushTask();
    }
    for (const ctx::ThreadPoolTag worker_tag : process_worker_tags_) {
      WAIT_TASK_IDLE(worker_tag);
    }
    WAIT_TASK_IDLE(write_worker_tag_);
    WAIT_TASK_IDLE(flush_worker_tag_);
    if (GetBackgroundErrorCount() != background_error_count_before_wait) {
      throw std::runtime_error(GetLastBackgroundError());
    }
  }
}

bool EffectiveSink::HasBackgroundError() const {
  return has_background_error_.load();
}

uint64_t EffectiveSink::GetBackgroundErrorCount() const {
  return background_error_count_.load();
}

std::string EffectiveSink::GetLastBackgroundError() const {
  std::lock_guard<std::mutex> lock(background_error_mutex_);
  return last_background_error_;
}

uint64_t EffectiveSink::GetDroppedMessageCount() const {
  return dropped_message_count_.load();
}

std::string EffectiveSink::GetLastDropReason() const {
  std::lock_guard<std::mutex> lock(drop_message_mutex_);
  return last_drop_reason_;
}

bool EffectiveSink::HasPendingProcessWorkLocked() const {
  return active_process_task_count_ != 0 || !pending_messages_.empty();
}

bool EffectiveSink::HasPendingWriteWorkLocked() const {
  return write_state_ != WriteState::kIdle || !ready_batches_.empty();
}

bool EffectiveSink::HasPendingWorkLocked() const {
  return HasPendingProcessWorkLocked() || HasPendingWriteWorkLocked() ||
         HasPendingFlushWorkLocked();
}

std::vector<ctx::ThreadPoolTag> EffectiveSink::CollectProcessTasksToStartLocked() {
  std::vector<ctx::ThreadPoolTag> worker_tags;
  if (process_worker_tags_.empty()) {
    return worker_tags;
  }
  while (active_process_task_count_ < process_worker_tags_.size() &&
         !pending_messages_.empty()) {
    worker_tags.push_back(
        process_worker_tags_[next_process_worker_index_ %
                             process_worker_tags_.size()]);
    ++next_process_worker_index_;
    ++active_process_task_count_;
  }
  return worker_tags;
}

void EffectiveSink::SwapWriteCachesLocked() {
  std::swap(active_cache_, flush_cache_);
}

bool EffectiveSink::ShouldTriggerFlushLocked() const {
  if (config_.chunk_target_bytes.has_value()) {
    return active_cache_->Size() >= config_.chunk_target_bytes.value();
  }
  return active_cache_->GetRatio() >= kFlushTriggerRatio;
}

bool EffectiveSink::ShouldForceFlushLocked() const {
  if (config_.chunk_target_bytes.has_value()) {
    return active_cache_->Size() >= config_.chunk_target_bytes.value();
  }
  return active_cache_->GetRatio() >= kFlushForceRatio;
}

bool EffectiveSink::ShouldBlockProducerLocked(size_t next_write_bytes) const {
  if (flush_state_ == FlushState::kIdle) {
    return false;
  }
  return active_cache_->Size() + next_write_bytes > GetActiveCacheLimitBytes();
}

bool EffectiveSink::HasPendingFlushWorkLocked() const {
  return flush_state_ != FlushState::kIdle || !active_cache_->Empty() ||
         !flush_cache_->Empty();
}

bool EffectiveSink::TryStartFlushLocked(bool force_flush) {
  if (flush_state_ != FlushState::kIdle) {
    return false;
  }
  if (!flush_cache_->Empty()) {
    flush_state_ = FlushState::kScheduled;
    return true;
  }
  if (active_cache_->Empty()) {
    return false;
  }

  const bool should_flush = force_flush || is_stopping_.load() ||
                            ShouldForceFlushLocked() ||
                            ShouldTriggerFlushLocked() ||
                            active_cache_->Size() >= GetActiveCacheLimitBytes();
  if (!should_flush) {
    return false;
  }

  SwapWriteCachesLocked();
  flush_state_ = FlushState::kScheduled;
  return true;
}

bool EffectiveSink::WouldExceedInFlightCapacityLocked(
    size_t reserved_bytes) const {
  if (inflight_message_count_ >= config_.max_pending_messages) {
    return true;
  }
  const size_t total_inflight_bytes =
      reserved_pipeline_bytes_ + active_cache_->Size() + flush_cache_->Size();
  return total_inflight_bytes + reserved_bytes > GetMaxInFlightBytes();
}

void EffectiveSink::ReleaseReservedCapacityLocked(size_t reserved_bytes) {
  if (inflight_message_count_ == 0) {
    throw std::runtime_error(
        "EffectiveSink::ReleaseReservedCapacityLocked inflight count underflow");
  }
  if (reserved_pipeline_bytes_ < reserved_bytes) {
    throw std::runtime_error(
        "EffectiveSink::ReleaseReservedCapacityLocked reserved bytes underflow");
  }
  inflight_message_count_ -= 1;
  reserved_pipeline_bytes_ -= reserved_bytes;
  queue_cv_.notify_one();
}

size_t EffectiveSink::GetActiveCacheLimitBytes() const {
  const bytes single_bytes = space_cast<bytes>(config_.max_single_file_size);
  return single_bytes.count() * kActiveCacheLimitFactor;
}

size_t EffectiveSink::GetMaxInFlightBytes() const {
  return GetActiveCacheLimitBytes() + GetMaxChunkPayloadBytes();
}

size_t EffectiveSink::GetMaxChunkPayloadBytes() const {
  const bytes single_bytes = space_cast<bytes>(config_.max_single_file_size);
  const size_t max_single_bytes = single_bytes.count();
  if (max_single_bytes <= sizeof(EffectiveChunkHeader)) {
    return 0;
  }
  return max_single_bytes - sizeof(EffectiveChunkHeader);
}

size_t EffectiveSink::GetEncryptedPayloadUpperBound(
    size_t compressed_payload_size) const {
  return compressed_payload_size + kEncryptNonceBytes + kEncryptTagBytes;
}

size_t EffectiveSink::GetItemRecordSize(size_t payload_size) const {
  return sizeof(EffectiveItemHeader) + payload_size;
}

size_t EffectiveSink::EstimateReservedBytes(const LogMsg& msg) const {
  const size_t estimated_formatted_bytes =
      msg.message.size() + msg.location.file_name.size() +
      msg.location.func_name.size() + 128;
  return GetItemRecordSize(
      GetEncryptedPayloadUpperBound(
          compress_->CompressBound(estimated_formatted_bytes)));
}

void EffectiveSink::WriteItemToActiveCacheLocked(const void* data,
                                                 uint32_t size) {
  EffectiveItemHeader item_header;
  item_header.size = size;
  active_cache_->Push(&item_header, sizeof(item_header));
  active_cache_->Push(data, size);
}

std::optional<EffectiveSink::ProcessBatch>
EffectiveSink::TakePendingBatchLocked() {
  if (pending_messages_.empty()) {
    return std::nullopt;
  }

  ProcessBatch process_batch;
  process_batch.batch_id = next_batch_id_++;
  process_batch.messages.reserve(kMaxProcessBatchMessages);
  size_t batch_bytes = 0;
  while (!pending_messages_.empty() &&
         process_batch.messages.size() < kMaxProcessBatchMessages) {
    const PendingMessage& pending_message = pending_messages_.front();
    if (!process_batch.messages.empty() &&
        batch_bytes + pending_message.reserved_bytes > kProcessBatchTargetBytes) {
      break;
    }
    batch_bytes += pending_message.reserved_bytes;
    process_batch.messages.push_back(std::move(pending_messages_.front()));
    pending_messages_.pop_front();
  }
  return process_batch;
}

void EffectiveSink::PostProcessTask(const ctx::ThreadPoolTag& worker_tag) {
  POST_TASK(worker_tag, [this]() {
    try {
      RunProcessTask();
    } catch (const std::exception& ex) {
      ResetProcessStateAfterFailure();
      RecordBackgroundError("process", ex.what());
    } catch (...) {
      ResetProcessStateAfterFailure();
      RecordBackgroundError("process", "unknown exception");
    }
  });
}

void EffectiveSink::RunProcessTask() {
  std::optional<ProcessBatch> process_batch;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    process_batch = TakePendingBatchLocked();
    if (!process_batch.has_value()) {
      if (active_process_task_count_ == 0) {
        throw std::runtime_error(
            "EffectiveSink::RunProcessTask active process count underflow");
      }
      --active_process_task_count_;
      return;
    }
  }

  ProcessBatchMessages(std::move(process_batch.value()));
}

void EffectiveSink::ProcessBatchMessages(ProcessBatch process_batch) {
  static thread_local MemoryBuf formatted_buf;
  static thread_local std::string compressed_buf;
  static thread_local std::unique_ptr<compress::Compression> worker_compress;
  static thread_local std::unique_ptr<crypt::Crypt> worker_crypt;

  if (worker_compress == nullptr) {
    worker_compress =
        std::make_unique<compress::ZstdCompress>(config_.compression_level);
  }
  if (worker_crypt == nullptr) {
    worker_crypt = std::make_unique<crypt::AESCrypt>(shared_secret_);
  }

  ProcessedBatch processed_batch;
  processed_batch.messages.reserve(process_batch.messages.size());
  worker_compress->ResetCompressStream();
  worker_compress->ResetDecompressStream();
  std::shared_ptr<Formatter> formatter =
      std::atomic_load_explicit(&formatter_, std::memory_order_acquire);
  if (formatter == nullptr) {
    throw std::runtime_error("EffectiveSink::ProcessBatchMessages formatter is null");
  }

  for (const PendingMessage& pending_message : process_batch.messages) {
    try {
      ProcessPendingMessage(pending_message, formatter.get(), &formatted_buf,
                            &compressed_buf,
                            &processed_batch.encrypted_payload_buffer,
                            worker_compress.get(), worker_crypt.get(),
                            &processed_batch);
    } catch (const std::exception& ex) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        ReleaseReservedCapacityLocked(pending_message.reserved_bytes);
      }
      worker_compress->ResetCompressStream();
      worker_compress->ResetDecompressStream();
      RecordBackgroundError("process_message", ex.what());
    } catch (...) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        ReleaseReservedCapacityLocked(pending_message.reserved_bytes);
      }
      worker_compress->ResetCompressStream();
      worker_compress->ResetDecompressStream();
      RecordBackgroundError("process_message", "unknown exception");
    }
  }

  std::vector<ctx::ThreadPoolTag> worker_tags;
  bool should_post_write_task = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ready_batches_.emplace(process_batch.batch_id, std::move(processed_batch));
    if (active_process_task_count_ == 0) {
      throw std::runtime_error(
          "EffectiveSink::ProcessBatchMessages active process count underflow");
    }
    --active_process_task_count_;
    should_post_write_task = TryStartWriteLocked();
    worker_tags = CollectProcessTasksToStartLocked();
  }
  if (should_post_write_task) {
    PostWriteTask();
  }
  for (const ctx::ThreadPoolTag worker_tag : worker_tags) {
    PostProcessTask(worker_tag);
  }
}

void EffectiveSink::ProcessPendingMessage(
    const PendingMessage& pending_message, Formatter* formatter,
    MemoryBuf* formatted_buf, std::string* compressed_buf,
    std::string* encrypted_payload_buffer,
    compress::Compression* worker_compress, crypt::Crypt* worker_crypt,
    ProcessedBatch* processed_batch) {
  if (formatter == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage formatter is null");
  }
  if (formatted_buf == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage formatted_buf is null");
  }
  if (compressed_buf == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage compressed_buf is null");
  }
  if (encrypted_payload_buffer == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage encrypted_payload_buffer is null");
  }
  if (processed_batch == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage processed_batch is null");
  }
  if (worker_compress == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage worker_compress is null");
  }
  if (worker_crypt == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::ProcessPendingMessage worker_crypt is null");
  }

  formatted_buf->clear();
  formatter->Format(pending_message.msg, formatted_buf);

  const size_t compressed_bound =
      worker_compress->CompressBound(formatted_buf->size());
  const size_t estimated_write_bytes =
      GetItemRecordSize(GetEncryptedPayloadUpperBound(compressed_bound));
  if (estimated_write_bytes > GetMaxChunkPayloadBytes()) {
    std::ostringstream message_stream;
    message_stream
        << "EffectiveSink::ProcessPendingMessage item exceeds max chunk payload, dir="
        << config_.dir.string() << ", business_name=" << config_.business_name
        << ", msg_size=" << formatted_buf->size()
        << ", estimated_write_bytes=" << estimated_write_bytes
        << ", max_chunk_payload_bytes=" << GetMaxChunkPayloadBytes();
    throw std::runtime_error(message_stream.str());
  }

  compressed_buf->resize(compressed_bound);
  const size_t compressed_size =
      worker_compress->Compress(formatted_buf->data(), formatted_buf->size(),
                                compressed_buf->data(), compressed_buf->size());
  if (compressed_size == 0) {
    std::ostringstream message_stream;
    message_stream
        << "EffectiveSink::ProcessPendingMessage compress failed, msg_size="
        << formatted_buf->size();
    throw std::runtime_error(message_stream.str());
  }
  compressed_buf->resize(compressed_size);

  const size_t payload_offset = encrypted_payload_buffer->size();
  worker_crypt->EncryptAppend(compressed_buf->data(), compressed_size,
                              encrypted_payload_buffer);
  const size_t encrypted_payload_size =
      encrypted_payload_buffer->size() - payload_offset;
  if (encrypted_payload_size == 0) {
    std::ostringstream message_stream;
    message_stream
        << "EffectiveSink::ProcessPendingMessage encrypt failed, compressed_size="
        << compressed_size;
    throw std::runtime_error(message_stream.str());
  }

  processed_batch->messages.push_back(
      ProcessedMessage{payload_offset,
                       static_cast<uint32_t>(encrypted_payload_size),
                       pending_message.reserved_bytes,
                       GetItemRecordSize(encrypted_payload_size)});
}

bool EffectiveSink::TryStartWriteLocked() {
  if (write_state_ != WriteState::kIdle) {
    return false;
  }
  if (ready_batches_.find(next_write_batch_id_) == ready_batches_.end()) {
    return false;
  }
  write_state_ = WriteState::kScheduled;
  return true;
}

void EffectiveSink::PostWriteTask() {
  POST_TASK(write_worker_tag_, [this]() {
    try {
      WriteReadyBatches();
    } catch (const std::exception& ex) {
      std::lock_guard<std::mutex> lock(mutex_);
      write_state_ = WriteState::kIdle;
      RecordBackgroundError("write", ex.what());
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      write_state_ = WriteState::kIdle;
      RecordBackgroundError("write", "unknown exception");
    }
  });
}

void EffectiveSink::WriteReadyBatches() {
  while (true) {
    ProcessedBatch processed_batch;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto batch_it = ready_batches_.find(next_write_batch_id_);
      if (batch_it == ready_batches_.end()) {
        write_state_ = WriteState::kIdle;
        return;
      }
      write_state_ = WriteState::kRunning;
      processed_batch = std::move(batch_it->second);
      ready_batches_.erase(batch_it);
      ++next_write_batch_id_;
    }

    WriteProcessedBatch(processed_batch);
  }
}

void EffectiveSink::WriteProcessedBatch(const ProcessedBatch& processed_batch) {
  const std::vector<ProcessedMessage>& processed_messages =
      processed_batch.messages;
  size_t next_index = 0;
  while (next_index < processed_messages.size()) {
    bool should_post_flush_task = false;
    bool should_wait_flush = false;
    const uint64_t background_error_count_before_wait =
        GetBackgroundErrorCount();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const ProcessedMessage& first_message = processed_messages[next_index];
      if (first_message.write_bytes > GetMaxChunkPayloadBytes()) {
        std::ostringstream message_stream;
        message_stream
            << "EffectiveSink::WriteProcessedBatch item exceeds max chunk payload, dir="
            << config_.dir.string()
            << ", business_name=" << config_.business_name
            << ", encrypted_size=" << first_message.payload_size
            << ", write_bytes=" << first_message.write_bytes
            << ", max_chunk_payload_bytes=" << GetMaxChunkPayloadBytes();
        throw std::runtime_error(message_stream.str());
      }
      if (!active_cache_->Empty() &&
          active_cache_->Size() + first_message.write_bytes >
              GetMaxChunkPayloadBytes()) {
        should_post_flush_task = TryStartFlushLocked(true);
        should_wait_flush = true;
      } else if (ShouldBlockProducerLocked(first_message.write_bytes)) {
        should_wait_flush = true;
      } else {
        const size_t begin_index = next_index;
        size_t total_append_bytes = 0;
        while (next_index < processed_messages.size()) {
          const ProcessedMessage& current_message = processed_messages[next_index];
          if (!active_cache_->Empty() &&
              active_cache_->Size() + total_append_bytes +
                      current_message.write_bytes >
                  GetMaxChunkPayloadBytes()) {
            break;
          }
          if (ShouldBlockProducerLocked(total_append_bytes +
                                        current_message.write_bytes)) {
            break;
          }
          total_append_bytes += current_message.write_bytes;
          ++next_index;
        }
        WriteProcessedMessagesToActiveCacheLocked(processed_batch, begin_index,
                                                 next_index);
        should_post_flush_task = TryStartFlushLocked(false);
      }
    }

    if (should_post_flush_task) {
      PostFlushTask();
    }
    if (should_wait_flush) {
      WAIT_TASK_IDLE(flush_worker_tag_);
      if (GetBackgroundErrorCount() != background_error_count_before_wait) {
        throw std::runtime_error(GetLastBackgroundError());
      }
      continue;
    }
  }
}

void EffectiveSink::WriteProcessedMessagesToActiveCacheLocked(
    const ProcessedBatch& processed_batch, size_t begin_index,
    size_t end_index) {
  if (end_index < begin_index) {
    throw std::invalid_argument(
        "EffectiveSink::WriteProcessedMessagesToActiveCacheLocked invalid index range");
  }
  if (begin_index == end_index) {
    return;
  }

  size_t append_bytes = 0;
  const std::vector<ProcessedMessage>& processed_messages =
      processed_batch.messages;
  for (size_t index = begin_index; index < end_index; ++index) {
    append_bytes += processed_messages[index].write_bytes;
  }

  const size_t base_offset = active_cache_->Size();
  active_cache_->Resize(base_offset + append_bytes);
  uint8_t* const cache_data = active_cache_->Data();
  size_t write_offset = base_offset;
  for (size_t index = begin_index; index < end_index; ++index) {
    const ProcessedMessage& processed_message = processed_messages[index];
    EffectiveItemHeader item_header;
    item_header.size = processed_message.payload_size;
    std::memcpy(cache_data + write_offset, &item_header, sizeof(item_header));
    write_offset += sizeof(item_header);
    std::memcpy(cache_data + write_offset,
                processed_batch.encrypted_payload_buffer.data() +
                    processed_message.payload_offset,
                processed_message.payload_size);
    write_offset += processed_message.payload_size;
    ReleaseReservedCapacityLocked(processed_message.reserved_bytes);
  }
}

void EffectiveSink::PostFlushTask() {
  POST_TASK(flush_worker_tag_, [this]() {
    try {
      FlushSlaveCacheToFile();
    } catch (const std::exception& ex) {
      ResetFlushStateAfterFailure();
      RecordBackgroundError("flush", ex.what());
    } catch (...) {
      ResetFlushStateAfterFailure();
      RecordBackgroundError("flush", "unknown exception");
    }
  });
}

void EffectiveSink::FlushSlaveCacheToFile() {
  TimerCount("FlushSlaveCacheToFile");
  size_t chunk_size = 0;
  const void* chunk_data = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (flush_state_ == FlushState::kIdle) {
      return;
    }
    if (flush_cache_->Empty()) {
      flush_state_ = FlushState::kIdle;
      return;
    }
    flush_state_ = FlushState::kRunning;
    chunk_size = flush_cache_->Size();
    chunk_data = flush_cache_->Data();
  }

  EffectiveChunkHeader chunk_header;
  chunk_header.size = chunk_size;
  if (local_public_key_.size() > sizeof(chunk_header.pub_key)) {
    std::ostringstream message_stream;
    message_stream << "EffectiveSink::FlushSlaveCacheToFile "
                      "public_key_too_long failed, dir="
                   << config_.dir.string() << ", chunk_size=" << chunk_size
                   << ", public_key_size=" << local_public_key_.size();
    throw std::runtime_error(message_stream.str());
  }
  chunk_header.pub_key_size = static_cast<uint16_t>(local_public_key_.size());
  std::memcpy(chunk_header.pub_key, local_public_key_.data(),
              local_public_key_.size());
  log_file_manager_->AppendChunk(chunk_header, chunk_data);

  bool should_post_next_flush = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    flush_cache_->Clear();
    flush_state_ = FlushState::kIdle;
    should_post_next_flush = TryStartFlushLocked(false);
  }
  if (should_post_next_flush) {
    PostFlushTask();
  }
}

void EffectiveSink::TrimLogFiles() {
  if (is_stopping_.load()) {
    return;
  }
  log_file_manager_->TrimLogFiles();
}

void EffectiveSink::RecordBackgroundError(const char* stage,
                                          const std::string& error_message) {
  std::ostringstream message_stream;
  message_stream << "EffectiveSink background task failed, stage=" << stage
                 << ", dir=" << config_.dir.string()
                 << ", business_name=" << config_.business_name
                 << ", error=" << error_message;
  const std::string full_error_message = message_stream.str();
  {
    std::lock_guard<std::mutex> lock(background_error_mutex_);
    last_background_error_ = full_error_message;
  }
  has_background_error_.store(true);
  background_error_count_.fetch_add(1);
  std::fprintf(stderr, "%s\n", full_error_message.c_str());
  std::fflush(stderr);
}

void EffectiveSink::RecordDroppedMessageLocked(const LogMsg& msg,
                                               const char* reason) {
  std::ostringstream message_stream;
  message_stream << "EffectiveSink dropped message, reason=" << reason
                 << ", dir=" << config_.dir.string()
                 << ", business_name=" << config_.business_name
                 << ", level=" << static_cast<int>(msg.level)
                 << ", line=" << msg.location.line
                 << ", file=" << std::string(msg.location.file_name)
                 << ", func=" << std::string(msg.location.func_name)
                 << ", pending_messages=" << pending_messages_.size()
                 << ", max_pending_messages=" << config_.max_pending_messages;
  {
    std::lock_guard<std::mutex> lock(drop_message_mutex_);
    last_drop_reason_ = message_stream.str();
  }
  dropped_message_count_.fetch_add(1);
}

void EffectiveSink::ResetFlushStateAfterFailure() {
  std::lock_guard<std::mutex> lock(mutex_);
  flush_state_ = FlushState::kIdle;
  queue_cv_.notify_all();
}

void EffectiveSink::ResetProcessStateAfterFailure() {
  std::lock_guard<std::mutex> lock(mutex_);
  active_process_task_count_ = 0;
  write_state_ = WriteState::kIdle;
  queue_cv_.notify_all();
}

} // namespace logger
