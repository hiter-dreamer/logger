#include "logger/sinks/effective_sink.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "compress/zlib_compress.h"
#include "compress/zstd_compress.h"
#include "context/executor.h"
#include "crypt/aes_crypt.h"
#include "logger/formatter/effective_formatter.h"
#include "logger/internal_log.h"
#include "utils/defer.h"
#include "utils/file_util.h"
#include "utils/sys_util.h"
#include "utils/timer_count.h"

namespace logger {

namespace {

constexpr uint64_t kFileThreadPoolTagValue = 10086;
constexpr uint64_t kEliminateThreadPoolTagValue = 10087;
constexpr uint64_t kInfiniteRepeatCount = static_cast<uint64_t>(-1);
constexpr double kFlushTriggerRatio = 0.6;
constexpr double kFlushForceRatio = 0.8;
constexpr size_t kMasterCacheLimitFactor = 2;
constexpr size_t kEncryptOverheadBytes = 16;

std::string BuildFileWriteErrorMessage(const char* stage,
                                       const std::filesystem::path& file_path,
                                       size_t chunk_size, size_t pub_key_size) {
  std::ostringstream message_stream;
  message_stream << "EffectiveSink::FlushSlaveCacheToFile " << stage
                 << " failed, file_path=" << file_path.string()
                 << ", chunk_size=" << chunk_size
                 << ", pub_key_size=" << pub_key_size;
  return message_stream.str();
}

} // namespace

EffectiveSink::EffectiveSink(Conf conf) : conf_(std::move(conf)) {
  LOG_INFO(
      "EffectiveSink: "
      "dir={},prefix={},pub_key={},interval={},single_size={},total_size={}",
      conf_.dir.string(), conf_.prefix, conf_.pub_key, conf_.interval.count(),
      conf_.single_size.count(), conf_.total_size.count());

  if (!std::filesystem::exists(conf_.dir)) {
    std::filesystem::create_directories(conf_.dir);
  }
  flush_threadpool_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kFileThreadPoolTagValue});
  eliminate_threadpool_tag_ =
      EXECUTOR.AddThreadPool(ctx::ThreadPoolTag{kEliminateThreadPoolTagValue});
  formatter_ = std::make_unique<EffectiveFormatter>();
  const crypt::ECDHKeyPair ecdh_key = crypt::GenECDHKey();
  const std::string client_pri = ecdh_key.private_key;
  client_pub_key_ = ecdh_key.public_key;
  LOG_INFO("EffectiveSink:client pub size {}", client_pub_key_.size());
  const std::string share_secret =
      crypt::GenECDHSharedSecret(client_pri, conf_.pub_key);
  crypt_ = std::make_unique<crypt::AESCrypt>(share_secret);
  compress_ = std::make_unique<compress::ZstdCompress>();
  master_cache_ = std::make_unique<MmapAux>(conf_.dir / "master_cache");
  slave_cache_ = std::make_unique<MmapAux>(conf_.dir / "slave_cache");
  if (!master_cache_ || !slave_cache_) {
    throw std::runtime_error("EffectiveSink:EffectiveSink create mmap failed!");
  }
  InitTrackedLogSize();
  if (!slave_cache_->Empty()) {
    flush_state_ = FlushState::kScheduled;
    PostFlushTask();
    WAIT_TASK_IDLE(flush_threadpool_tag_);
  }

  bool need_post_recovered_flush = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (TryScheduleFlushLocked(true)) {
      need_post_recovered_flush = true;
    }
  }
  if (need_post_recovered_flush) {
    PostFlushTask();
  }
  if (flush_state_ != FlushState::kIdle) {
    WAIT_TASK_IDLE(flush_threadpool_tag_);
  }
  eliminate_task_id_ = POST_REPEATED_TASK(
      eliminate_threadpool_tag_, [this]() { TrimLogFiles(); }, conf_.interval,
      kInfiniteRepeatCount);
}

EffectiveSink::~EffectiveSink() {
  is_stopping_.store(true);
  if (eliminate_task_id_.has_value()) {
    EXECUTOR.CancelRepeatedTask(eliminate_task_id_.value());
  }
  // 析构时强制把 master/slave 两侧残留数据都刷完。
  Flush();
  WAIT_TASK_IDLE(flush_threadpool_tag_);
  WAIT_TASK_IDLE(eliminate_threadpool_tag_);
}

void EffectiveSink::Log(const LogMsg& msg) {
  static thread_local MemoryBuf buf;
  while (true) {
    bool need_post_flush_task = false;
    bool need_backpressure = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      formatter_->Format(msg, &buf);
      const size_t compressed_bound = compress_->CompressBound(buf.size());
      const size_t estimated_write_bytes =
          GetItemWireSize(compressed_bound + kEncryptOverheadBytes);
      // 先按最坏写入上界做判断，避免在 MmapAux 自动扩容后才发现已经过载。
      if (ShouldApplyBackpressureLocked(estimated_write_bytes)) {
        need_backpressure = true;
      } else {
        if (master_cache_->Empty()) {
          // 新的一段连续数据流开始前，先重置压缩流状态。
          compress_->ResetCompressStream();
          compress_->ResetDecompressStream();
        }

        compressed_buf_.resize(compressed_bound);
        const size_t compressed_size =
            compress_->Compress(buf.data(), buf.size(), compressed_buf_.data(),
                                compressed_buf_.size());
        if (compressed_size == 0) {
          LOG_ERROR("EffectiveSink::Log: compress failed, msg_size={}",
                    buf.size());
          return;
        }
        compressed_buf_.resize(compressed_size);

        encryped_buf_.clear();
        encryped_buf_.reserve(compressed_size + kEncryptOverheadBytes);
        crypt_->Encrypt(compressed_buf_.data(), compressed_size, encryped_buf_);
        if (encryped_buf_.empty()) {
          LOG_ERROR("EffectiveSink::Log: encrypt failed, compressed_size={}",
                    compressed_size);
          return;
        }
        WriteItemToMasterCacheLocked(
            encryped_buf_.data(), static_cast<uint32_t>(encryped_buf_.size()));
        // 只有从 idle 切到 scheduled 的那一次才真正投递 flush 任务。
        need_post_flush_task = TryScheduleFlushLocked(false);
      }
    }
    if (need_post_flush_task) {
      PostFlushTask();
      return;
    }
    if (!need_backpressure) {
      return;
    }
    WAIT_TASK_IDLE(flush_threadpool_tag_);
  }
}

void EffectiveSink::SetFormatter(std::unique_ptr<Formatter> formatter) {
  if (!formatter) {
    throw std::invalid_argument(
        "EffectiveSink::SetFormatter formatter is null");
  }
  std::lock_guard<std::mutex> lock(mutex_);
  formatter_ = std::move(formatter);
}

void EffectiveSink::Flush() {
  TimerCount("Flush");
  while (true) {
    bool need_post_flush_task = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!HasPendingFlushWorkLocked()) {
        break;
      }
      need_post_flush_task = TryScheduleFlushLocked(true);
    }
    if (need_post_flush_task) {
      PostFlushTask();
    }
    WAIT_TASK_IDLE(flush_threadpool_tag_);
  }
}

void EffectiveSink::SwapCachesLocked() {
  std::swap(master_cache_, slave_cache_);
}

bool EffectiveSink::ShouldTriggerFlushLocked() const {
  return master_cache_->GetRatio() >= kFlushTriggerRatio;
}

bool EffectiveSink::ShouldForceFlushLocked() const {
  return master_cache_->GetRatio() >= kFlushForceRatio;
}

bool EffectiveSink::ShouldApplyBackpressureLocked(
    size_t next_write_bytes) const {
  if (flush_state_ == FlushState::kIdle) {
    return false;
  }
  return master_cache_->Size() + next_write_bytes > GetMasterCacheLimitBytes();
}

bool EffectiveSink::HasPendingFlushWorkLocked() const {
  return flush_state_ != FlushState::kIdle || !master_cache_->Empty();
}

bool EffectiveSink::TryScheduleFlushLocked(bool force_flush) {
  if (flush_state_ != FlushState::kIdle) {
    return false;
  }
  if (master_cache_->Empty()) {
    return false;
  }
  const bool should_flush = force_flush || is_stopping_.load() ||
                            ShouldForceFlushLocked() ||
                            ShouldTriggerFlushLocked() ||
                            master_cache_->Size() >= GetMasterCacheLimitBytes();
  if (!should_flush) {
    return false;
  }
  // swap 后新的 slave 只会被后台线程消费，master 继续留给前台写入。
  SwapCachesLocked();
  flush_state_ = FlushState::kScheduled;
  return true;
}

size_t EffectiveSink::GetMasterCacheLimitBytes() const {
  const bytes single_bytes = space_cast<bytes>(conf_.single_size);
  return single_bytes.count() * kMasterCacheLimitFactor;
}

size_t EffectiveSink::GetTrackedLogSize() const {
  return tracked_log_size_.load();
}

size_t EffectiveSink::GetItemWireSize(size_t payload_size) const {
  return sizeof(EffectiveItemHeader) + payload_size;
}

void EffectiveSink::InitTrackedLogSize() {
  size_t total_size = 0;
  for (const auto& entry : std::filesystem::directory_iterator(conf_.dir)) {
    if (entry.path().extension() == ".log") {
      total_size += fs::GetFileSize(entry.path());
    }
  }
  tracked_log_size_.store(total_size);
}

void EffectiveSink::WriteItemToMasterCacheLocked(const void* data,
                                                 uint32_t size) {
  EffectiveItemHeader item_header;
  item_header.size = size;
  master_cache_->Push(&item_header, sizeof(item_header));
  master_cache_->Push(data, size);
}

void EffectiveSink::PostFlushTask() {
  POST_TASK(flush_threadpool_tag_, [this]() { FlushSlaveCacheToFile(); });
}

void EffectiveSink::FlushSlaveCacheToFile() {
  TimerCount("FlushSlaveCacheToFile");
  size_t chunk_size = 0;
  std::filesystem::path file_path;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (flush_state_ == FlushState::kIdle) {
      return;
    }
    if (slave_cache_->Empty()) {
      flush_state_ = FlushState::kIdle;
      return;
    }
    // 进入 running 后，本轮 slave 生命周期只由当前 flush 任务负责。
    flush_state_ = FlushState::kRunning;
    chunk_size = slave_cache_->Size();
    file_path = ResolveLogFilePathLocked();
  }

  EffectiveChunkHeader chunk_header;
  chunk_header.size = chunk_size;
  if (client_pub_key_.size() > sizeof(chunk_header.pub_key)) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "pub_key_too_long", file_path, chunk_size, client_pub_key_.size()));
  }
  chunk_header.pub_key_size = static_cast<uint16_t>(client_pub_key_.size());
  std::memcpy(chunk_header.pub_key, client_pub_key_.data(),
              client_pub_key_.size());
  {
    std::lock_guard<std::mutex> file_lock(file_mutex_);
    std::ofstream ofs(file_path, std::ios::binary | std::ios::app);
    if (!ofs.is_open()) {
      throw std::runtime_error(BuildFileWriteErrorMessage(
          "open", file_path, chunk_size, client_pub_key_.size()));
    }
    ofs.write(reinterpret_cast<char*>(&chunk_header), sizeof(chunk_header));
    if (!ofs.good()) {
      throw std::runtime_error(BuildFileWriteErrorMessage(
          "write_chunk_header", file_path, chunk_size, client_pub_key_.size()));
    }
    ofs.write(reinterpret_cast<char*>(slave_cache_->Data()), chunk_header.size);
    if (!ofs.good()) {
      throw std::runtime_error(
          BuildFileWriteErrorMessage("write_chunk_payload", file_path,
                                     chunk_size, client_pub_key_.size()));
    }
  }

  bool need_post_next_flush = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    slave_cache_->Clear();
    tracked_log_size_.fetch_add(sizeof(chunk_header) + chunk_header.size);
    flush_state_ = FlushState::kIdle;
    // 当前轮次刷完后，如果 master 已经继续积压，则立刻接力下一轮。
    need_post_next_flush = TryScheduleFlushLocked(false);
  }
  if (need_post_next_flush) {
    PostFlushTask();
  }
}

std::filesystem::path EffectiveSink::ResolveLogFilePathLocked() {
  auto build_date_time_path = [this]() -> std::filesystem::path {
    std::time_t now = std::time(nullptr);
    std::tm tm;
    LocalTime(&tm, &now);
    char time_buf[32] = {0};
    std::strftime(time_buf, sizeof(time_buf), "%Y%m%d%H%M%S", &tm);
    return (conf_.dir / (conf_.prefix + "_" + time_buf));
  };
  if (log_file_path_.empty()) {
    log_file_path_ = build_date_time_path().string() + ".log";
  } else {
    const size_t file_size = fs::GetFileSize(log_file_path_);
    const bytes single_bytes = space_cast<bytes>(conf_.single_size);
    if (file_size > single_bytes.count()) {
      const auto date_time_path = build_date_time_path();
      const auto file_path = date_time_path.string() + ".log";
      if (std::filesystem::exists(file_path)) {
        int index = 0;
        for (auto& p : std::filesystem::directory_iterator(conf_.dir)) {
          if (p.path().filename().string().find(date_time_path.string()) !=
              std::string::npos) {
            ++index;
          }
        }
        log_file_path_ =
            date_time_path.string() + "_" + std::to_string(index) + ".log";
      } else {
        log_file_path_ = file_path;
      }
    }
  }
  LOG_INFO("EffectiveSink::ResolveLogFilePathLocked: log_file_path={}",
           log_file_path_.string());
  return log_file_path_;
}

void EffectiveSink::TrimLogFiles() {
  if (is_stopping_.load()) {
    return;
  }
  const size_t total_bytes = space_cast<bytes>(conf_.total_size).count();
  // 先用增量统计做快速判断，只有超阈值时才回目录做一次全量校正。
  if (GetTrackedLogSize() <= total_bytes) {
    return;
  }
  LOG_INFO("EffectiveSink::TrimLogFiles: start");
  std::lock_guard<std::mutex> file_lock(file_mutex_);
  std::vector<std::filesystem::path> files;
  size_t used_bytes = 0;
  for (auto& p : std::filesystem::directory_iterator(conf_.dir)) {
    if (p.path().extension() == ".log") {
      files.push_back(p.path());
      used_bytes += fs::GetFileSize(p.path());
    }
  }

  std::sort(
      files.begin(), files.end(),
      [](const std::filesystem::path& lhs, const std::filesystem::path& rhs) {
        return std::filesystem::last_write_time(lhs) >
               std::filesystem::last_write_time(rhs);
      });

  size_t remain_bytes = used_bytes;
  for (auto it = files.rbegin(); it != files.rend(); ++it) {
    const size_t file_size = fs::GetFileSize(*it);
    if (remain_bytes > total_bytes) {
      LOG_INFO("EffectiveSink::TrimLogFiles: remove file={}", it->string());
      std::filesystem::remove(*it);
      remain_bytes -= file_size;
    }
  }
  tracked_log_size_.store(remain_bytes);
}

} // namespace logger
