#include "logger/sinks/effective_sink.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <stdexcept>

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

constexpr uint64_t kFlushWorkerTagValue = 10086;
constexpr uint64_t kTrimWorkerTagValue = 10087;
constexpr uint64_t kInfiniteRepeatCount = static_cast<uint64_t>(-1);
constexpr double kFlushTriggerRatio = 0.6;
constexpr double kFlushForceRatio = 0.8;
constexpr size_t kActiveCacheLimitFactor = 2;
constexpr size_t kEncryptOverheadBytes = 16;

} // namespace

EffectiveSink::EffectiveSink(Config config) : config_(std::move(config)) {
  LOG_INFO(
      "EffectiveSink: "
      "dir={},business_name={},receiver_public_key_size={},trim_interval={},max_single_file_size={},max_total_file_size={}",
      config_.dir.string(), config_.business_name,
      config_.receiver_public_key.size(), config_.trim_interval.count(),
      config_.max_single_file_size.count(), config_.max_total_file_size.count());

  if (!std::filesystem::exists(config_.dir)) {
    std::filesystem::create_directories(config_.dir);
  }

  flush_worker_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kFlushWorkerTagValue});
  trim_worker_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kTrimWorkerTagValue});

  formatter_ = std::make_unique<EffectiveFormatter>();
  const crypt::ECDHKeyPair ecdh_key_pair = crypt::GenECDHKey();
  const std::string local_private_key = ecdh_key_pair.private_key;
  local_public_key_ = ecdh_key_pair.public_key;
  const std::string shared_secret = crypt::GenECDHSharedSecret(
      local_private_key, config_.receiver_public_key);

  crypt_ = std::make_unique<crypt::AESCrypt>(shared_secret);
  compress_ = std::make_unique<compress::ZstdCompress>();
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
      config_.trim_interval,
      kInfiniteRepeatCount);
}

EffectiveSink::~EffectiveSink() {
  is_stopping_.store(true);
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
  WAIT_TASK_IDLE(flush_worker_tag_);
  WAIT_TASK_IDLE(trim_worker_tag_);
}

void EffectiveSink::Log(const LogMsg& msg) {
  static thread_local MemoryBuf formatted_buf;
  while (true) {
    bool should_post_flush_task = false;
    bool should_block_producer = false;
    const uint64_t background_error_count_before_wait =
        GetBackgroundErrorCount();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      formatted_buf.clear();
      formatter_->Format(msg, &formatted_buf);
      const size_t compressed_bound =
          compress_->CompressBound(formatted_buf.size());
      const size_t estimated_write_bytes =
          GetItemRecordSize(compressed_bound + kEncryptOverheadBytes);
      if (ShouldBlockProducerLocked(estimated_write_bytes)) {
        should_block_producer = true;
      } else {
        if (active_cache_->Empty()) {
          compress_->ResetCompressStream();
          compress_->ResetDecompressStream();
        }

        compressed_buf_.resize(compressed_bound);
        const size_t compressed_size = compress_->Compress(
            formatted_buf.data(), formatted_buf.size(), compressed_buf_.data(),
            compressed_buf_.size());
        if (compressed_size == 0) {
          LOG_ERROR("EffectiveSink::Log: compress failed, msg_size={}",
                    formatted_buf.size());
          return;
        }
        compressed_buf_.resize(compressed_size);

        encrypted_buf_.clear();
        encrypted_buf_.reserve(compressed_size + kEncryptOverheadBytes);
        crypt_->Encrypt(compressed_buf_.data(), compressed_size,
                        encrypted_buf_);
        if (encrypted_buf_.empty()) {
          LOG_ERROR("EffectiveSink::Log: encrypt failed, compressed_size={}",
                    compressed_size);
          return;
        }
        WriteItemToActiveCacheLocked(
            encrypted_buf_.data(), static_cast<uint32_t>(encrypted_buf_.size()));
        should_post_flush_task = TryStartFlushLocked(false);
      }
    }

    if (should_post_flush_task) {
      PostFlushTask();
      return;
    }
    if (!should_block_producer) {
      return;
    }
    WAIT_TASK_IDLE(flush_worker_tag_);
    if (GetBackgroundErrorCount() != background_error_count_before_wait) {
      return;
    }
  }
}

void EffectiveSink::SetFormatter(std::unique_ptr<Formatter> formatter) {
  if (formatter == nullptr) {
    throw std::invalid_argument(
        "EffectiveSink::SetFormatter formatter is null");
  }
  std::lock_guard<std::mutex> lock(mutex_);
  formatter_ = std::move(formatter);
}

void EffectiveSink::Flush() {
  TimerCount("Flush");
  while (true) {
    bool should_post_flush_task = false;
    const uint64_t background_error_count_before_wait =
        GetBackgroundErrorCount();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!HasPendingFlushWorkLocked()) {
        break;
      }
      should_post_flush_task = TryStartFlushLocked(true);
    }
    if (should_post_flush_task) {
      PostFlushTask();
    }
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

void EffectiveSink::SwapWriteCachesLocked() {
  std::swap(active_cache_, flush_cache_);
}

bool EffectiveSink::ShouldTriggerFlushLocked() const {
  return active_cache_->GetRatio() >= kFlushTriggerRatio;
}

bool EffectiveSink::ShouldForceFlushLocked() const {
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

size_t EffectiveSink::GetActiveCacheLimitBytes() const {
  const bytes single_bytes = space_cast<bytes>(config_.max_single_file_size);
  return single_bytes.count() * kActiveCacheLimitFactor;
}

size_t EffectiveSink::GetItemRecordSize(size_t payload_size) const {
  return sizeof(EffectiveItemHeader) + payload_size;
}

void EffectiveSink::WriteItemToActiveCacheLocked(const void* data,
                                                 uint32_t size) {
  EffectiveItemHeader item_header;
  item_header.size = size;
  active_cache_->Push(&item_header, sizeof(item_header));
  active_cache_->Push(data, size);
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
    message_stream
        << "EffectiveSink::FlushSlaveCacheToFile public_key_too_long failed, dir="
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
  message_stream
      << "EffectiveSink background task failed, stage=" << stage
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

void EffectiveSink::ResetFlushStateAfterFailure() {
  std::lock_guard<std::mutex> lock(mutex_);
  flush_state_ = FlushState::kIdle;
}

} // namespace logger
