#include "logger/sinks/effective_log_file_manager.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "compress/zstd_compress.h"
#include "crypt/aes_crypt.h"
#include "crypt/crypt.h"
#include "logger/internal_log.h"
#include "utils/file_util.h"
#include "utils/sys_utils.h"

namespace logger {

namespace {

constexpr const char* kArchiveExtension = ".archive";
constexpr size_t kFlushChunkThreshold = 12;
constexpr size_t kFlushByteThreshold = 1024 * 1024;
constexpr bool kEnableWritePathProfiling = false;
using ProfileClock = std::chrono::steady_clock;
using ProfileTimePoint = ProfileClock::time_point;

ProfileTimePoint GetProfileNow() {
  if constexpr (kEnableWritePathProfiling) {
    return ProfileClock::now();
  }
  return ProfileTimePoint{};
}

template <typename AtomicCounter>
void AddProfileDuration(AtomicCounter* counter, ProfileTimePoint begin,
                        ProfileTimePoint end) {
  if constexpr (kEnableWritePathProfiling) {
    counter->fetch_add(static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
            .count()));
  }
}

template <typename AtomicCounter>
void IncrementProfileCounter(AtomicCounter* counter) {
  if constexpr (kEnableWritePathProfiling) {
    counter->fetch_add(1);
  }
}

std::string BuildFileWriteErrorMessage(const char* stage,
                                       const std::filesystem::path& file_path,
                                       size_t chunk_size,
                                       size_t public_key_size) {
  std::ostringstream message_stream;
  message_stream << "EffectiveLogFileManager::AppendChunk " << stage
                 << " failed, file_path=" << file_path.string()
                 << ", chunk_size=" << chunk_size
                 << ", public_key_size=" << public_key_size;
  return message_stream.str();
}

std::string BuildArchiveErrorMessage(const char* stage,
                                     const std::filesystem::path& file_path,
                                     const std::string& error_message) {
  std::ostringstream message_stream;
  message_stream << "EffectiveLogFileManager::ArchiveLogFile " << stage
                 << " failed, file_path=" << file_path.string()
                 << ", error=" << error_message;
  return message_stream.str();
}

std::string ReadBinaryFile(const std::filesystem::path& file_path) {
  std::ifstream ifs(file_path, std::ios::binary);
  if (!ifs.is_open()) {
    throw std::runtime_error("open source file failed");
  }
  return std::string((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
}

void WriteBinaryFile(const std::filesystem::path& file_path,
                     const std::string& data) {
  std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
  if (!ofs.is_open()) {
    throw std::runtime_error("open target file failed");
  }
  ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
  if (!ofs.good()) {
    throw std::runtime_error("write target file failed");
  }
  ofs.flush();
  if (!ofs.good()) {
    throw std::runtime_error("flush target file failed");
  }
}

std::string CompressArchivePayload(const std::string& input,
                                   const int compression_level) {
  if (input.empty()) {
    throw std::invalid_argument("archive input is empty");
  }
  logger::compress::ZstdCompress compressor(compression_level);
  compressor.ResetCompressStream();
  std::string compressed;
  compressed.resize(compressor.CompressBound(input.size()) + ZSTD_CStreamOutSize());
  const size_t compressed_size =
      compressor.Compress(input.data(), input.size(), compressed.data(),
                          compressed.size());
  std::string finish_buffer(ZSTD_CStreamOutSize(), '\0');
  const size_t finish_size =
      compressor.FinishCompressStream(finish_buffer.data(), finish_buffer.size());
  compressed.resize(compressed_size);
  compressed.append(finish_buffer.data(), finish_size);
  return compressed;
}

} // namespace

EffectiveLogFileManager::EffectiveLogFileManager(
    std::filesystem::path root_dir, std::string business_name,
    std::string receiver_public_key, int compression_level,
    megabytes max_single_file_size, megabytes max_total_file_size)
    : root_dir_(std::move(root_dir)),
      business_name_(std::move(business_name)),
      receiver_public_key_(std::move(receiver_public_key)),
      compression_level_(compression_level),
      max_single_file_size_(max_single_file_size),
      max_total_file_size_(max_total_file_size) {
  if (receiver_public_key_.empty()) {
    throw std::invalid_argument(
        "EffectiveLogFileManager receiver_public_key is empty");
  }
  const crypt::ECDHKeyPair ecdh_key_pair = crypt::GenECDHKey();
  local_public_key_ = ecdh_key_pair.public_key;
  shared_secret_ = crypt::GenECDHSharedSecret(ecdh_key_pair.private_key,
                                              receiver_public_key_);
  if (local_public_key_.size() > sizeof(ArchiveFileHeader{}.pub_key)) {
    throw std::runtime_error(
        "EffectiveLogFileManager local_public_key exceeds archive header limit");
  }
  archive_thread_ = std::thread([this]() { ArchiveLoop(); });
}

EffectiveLogFileManager::~EffectiveLogFileManager() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    is_stopping_ = true;
    if (active_log_stream_.is_open()) {
      FlushActiveLogStreamLocked(active_log_file_path_);
    }
  }
  archive_cv_.notify_all();
  if (archive_thread_.joinable()) {
    archive_thread_.join();
  }
  if (active_log_stream_.is_open()) {
    active_log_stream_.close();
  }
}

void EffectiveLogFileManager::RecoverTrackedFileSize() {
  size_t total_size = 0;
  const std::filesystem::path business_dir = BuildBusinessDir();
  if (!std::filesystem::exists(business_dir)) {
    tracked_file_size_.store(0);
    return;
  }
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(business_dir)) {
    if (entry.is_regular_file() &&
        (IsManagedLogFile(entry.path()) || IsManagedArchiveFile(entry.path()))) {
      total_size += fs::GetFileSize(entry.path());
    }
  }
  tracked_file_size_.store(total_size);
}

size_t EffectiveLogFileManager::GetTrackedFileSize() const {
  return tracked_file_size_.load();
}

void EffectiveLogFileManager::AppendChunk(const ActiveChunkHeader& chunk_header,
                                          const void* chunk_data) {
  if (chunk_data == nullptr && chunk_header.payload_size > 0) {
    throw std::invalid_argument(
        "EffectiveLogFileManager::AppendChunk chunk_data is null");
  }

  const size_t append_bytes = sizeof(chunk_header) + chunk_header.payload_size;
  const auto append_begin = GetProfileNow();
  std::lock_guard<std::mutex> lock(mutex_);
  const auto resolve_begin = GetProfileNow();
  const std::filesystem::path file_path = ResolveWritablePath(append_bytes);
  const auto resolve_end = GetProfileNow();
  AddProfileDuration(&resolve_path_ns_, resolve_begin, resolve_end);
  const auto open_begin = GetProfileNow();
  OpenActiveLogStreamLocked(file_path);
  const auto open_end = GetProfileNow();
  AddProfileDuration(&open_stream_ns_, open_begin, open_end);

  const auto write_header_begin = GetProfileNow();
  active_log_stream_.write(reinterpret_cast<const char*>(&chunk_header),
                           sizeof(chunk_header));
  const auto write_header_end = GetProfileNow();
  AddProfileDuration(&write_header_ns_, write_header_begin, write_header_end);
  if (!active_log_stream_.good()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "write_chunk_header", file_path, chunk_header.payload_size, 0));
  }

  const auto write_payload_begin = GetProfileNow();
  active_log_stream_.write(reinterpret_cast<const char*>(chunk_data),
                           static_cast<std::streamsize>(chunk_header.payload_size));
  const auto write_payload_end = GetProfileNow();
  AddProfileDuration(&write_payload_ns_, write_payload_begin, write_payload_end);
  if (!active_log_stream_.good()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "write_chunk_payload", file_path, chunk_header.payload_size, 0));
  }

  active_log_file_size_ += append_bytes;
  pending_flush_bytes_ += append_bytes;
  pending_flush_chunks_ += 1;
  if (ShouldFlushActiveLogStreamLocked()) {
    FlushActiveLogStreamLocked(file_path);
  }

  tracked_file_size_.fetch_add(append_bytes);
  IncrementProfileCounter(&append_chunk_count_);
  AddProfileDuration(&append_chunk_total_ns_, append_begin, GetProfileNow());
}

void EffectiveLogFileManager::TrimLogFiles() {
  const size_t max_total_bytes = space_cast<bytes>(max_total_file_size_).count();
  if (GetTrackedFileSize() <= max_total_bytes) {
    return;
  }

  LOG_INFO("EffectiveLogFileManager::TrimLogFiles: start");
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<std::filesystem::path> log_files;
  size_t used_bytes = 0;
  const std::filesystem::path business_dir = BuildBusinessDir();
  if (!std::filesystem::exists(business_dir)) {
    tracked_file_size_.store(0);
    return;
  }
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(business_dir)) {
    if (entry.is_regular_file() &&
        (IsManagedLogFile(entry.path()) || IsManagedArchiveFile(entry.path()))) {
      log_files.push_back(entry.path());
      used_bytes += fs::GetFileSize(entry.path());
    }
  }

  std::sort(
      log_files.begin(), log_files.end(),
      [](const std::filesystem::path& lhs, const std::filesystem::path& rhs) {
        return std::filesystem::last_write_time(lhs) >
               std::filesystem::last_write_time(rhs);
      });

  size_t remaining_bytes = used_bytes;
  for (auto file_it = log_files.rbegin(); file_it != log_files.rend();
       ++file_it) {
    const size_t file_size = fs::GetFileSize(*file_it);
    if (remaining_bytes > max_total_bytes) {
      LOG_INFO("EffectiveLogFileManager::TrimLogFiles: remove file={}",
               file_it->string());
      std::filesystem::remove(*file_it);
      remaining_bytes -= file_size;
    }
  }
  tracked_file_size_.store(remaining_bytes);
}

std::filesystem::path EffectiveLogFileManager::ResolveWritablePath(
    size_t append_bytes) {
  const std::string& current_date_stamp = GetCurrentDateStampLocked();
  if (active_log_file_path_.empty()) {
    active_date_stamp_ = current_date_stamp;
    active_log_file_path_ =
        BuildNextLogFilePathForDate(current_date_stamp, append_bytes);
    return active_log_file_path_;
  }

  if (active_date_stamp_ != current_date_stamp) {
    active_date_stamp_ = current_date_stamp;
    active_log_file_path_ =
        BuildNextLogFilePathForDate(current_date_stamp, append_bytes);
    return active_log_file_path_;
  }

  const size_t max_single_bytes = space_cast<bytes>(max_single_file_size_).count();
  if (append_bytes <= max_single_bytes &&
      active_log_file_size_ <= max_single_bytes - append_bytes) {
    return active_log_file_path_;
  }

  active_log_file_path_ =
      BuildNextLogFilePathForDate(current_date_stamp, append_bytes);
  return active_log_file_path_;
}

void EffectiveLogFileManager::OpenActiveLogStreamLocked(
    const std::filesystem::path& file_path) {
  if (active_log_stream_.is_open() && active_log_file_path_ == file_path) {
    return;
  }

  const std::filesystem::path previous_path = active_log_file_path_;
  if (active_log_stream_.is_open()) {
    FlushActiveLogStreamLocked(previous_path);
    active_log_stream_.close();
  }
  if (!previous_path.empty() && previous_path != file_path &&
      std::filesystem::exists(previous_path) &&
      fs::GetFileSize(previous_path) > 0) {
    EnqueueArchiveLocked(previous_path);
  }
  active_log_stream_.clear();
  active_log_stream_.open(file_path, std::ios::binary | std::ios::app);
  if (!active_log_stream_.is_open()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "open", file_path, 0, 0));
  }
  active_log_file_size_ =
      std::filesystem::exists(file_path) ? fs::GetFileSize(file_path) : 0;
  pending_flush_bytes_ = 0;
  pending_flush_chunks_ = 0;
}

void EffectiveLogFileManager::FlushActiveLogStreamLocked(
    const std::filesystem::path& file_path) {
  if (!active_log_stream_.is_open()) {
    pending_flush_bytes_ = 0;
    pending_flush_chunks_ = 0;
    return;
  }
  if (pending_flush_bytes_ == 0 && pending_flush_chunks_ == 0) {
    return;
  }
  const auto flush_begin = GetProfileNow();
  active_log_stream_.flush();
  const auto flush_end = GetProfileNow();
  AddProfileDuration(&flush_ns_, flush_begin, flush_end);
  IncrementProfileCounter(&flush_count_);
  if (!active_log_stream_.good()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "flush", file_path, pending_flush_bytes_, 0));
  }
  pending_flush_bytes_ = 0;
  pending_flush_chunks_ = 0;
}

bool EffectiveLogFileManager::ShouldFlushActiveLogStreamLocked() const {
  return pending_flush_chunks_ >= kFlushChunkThreshold ||
         pending_flush_bytes_ >= kFlushByteThreshold;
}

std::filesystem::path EffectiveLogFileManager::BuildNextLogFilePathForDate(
    const std::string& date_stamp, size_t append_bytes) const {
  const std::filesystem::path daily_log_path = BuildDailyLogPath(date_stamp);
  const std::filesystem::path daily_dir = BuildDailyDir(date_stamp);
  std::filesystem::create_directories(daily_dir);
  const size_t max_single_bytes = space_cast<bytes>(max_single_file_size_).count();
  if (append_bytes > max_single_bytes) {
    throw std::runtime_error(
        "EffectiveLogFileManager::BuildNextLogFilePathForDate chunk exceeds max_single_file_size");
  }
  if (!std::filesystem::exists(daily_log_path)) {
    return daily_log_path;
  }
  if (fs::GetFileSize(daily_log_path) <= max_single_bytes - append_bytes) {
    return daily_log_path;
  }

  int max_path_index = 0;
  std::filesystem::path latest_indexed_daily_log_path;
  for (const auto& entry : std::filesystem::directory_iterator(daily_dir)) {
    if (entry.path().extension() != ".log") {
      continue;
    }

    const std::string stem = entry.path().stem().string();
    if (stem == BuildBaseFileName()) {
      continue;
    }
    const std::string indexed_prefix = BuildBaseFileName() + "_";
    if (stem.rfind(indexed_prefix, 0) != 0) {
      continue;
    }

    const std::string index_str = stem.substr(indexed_prefix.size());
    if (index_str.empty()) {
      continue;
    }
    const int parsed_index = std::stoi(index_str);
    if (parsed_index > max_path_index) {
      max_path_index = parsed_index;
      latest_indexed_daily_log_path = entry.path();
    }
  }

  if (latest_indexed_daily_log_path.empty()) {
    return BuildIndexedDailyLogPath(date_stamp, 1);
  }
  if (fs::GetFileSize(latest_indexed_daily_log_path) <=
      max_single_bytes - append_bytes) {
    return latest_indexed_daily_log_path;
  }
  return BuildIndexedDailyLogPath(date_stamp, max_path_index + 1);
}

std::filesystem::path EffectiveLogFileManager::BuildBusinessDir() const {
  return root_dir_ / "logs" / business_name_;
}

std::filesystem::path EffectiveLogFileManager::BuildDailyDir(
    const std::string& date_stamp) const {
  return BuildBusinessDir() / date_stamp;
}

std::string EffectiveLogFileManager::BuildCurrentDateStamp() const {
  std::time_t now = std::time(nullptr);
  std::tm local_tm;
  LocalTime(&local_tm, &now);
  char date_buf[16] = {0};
  std::strftime(date_buf, sizeof(date_buf), "%Y%m%d", &local_tm);
  return date_buf;
}

const std::string& EffectiveLogFileManager::GetCurrentDateStampLocked() {
  const std::time_t now = std::time(nullptr);
  if (!cached_current_date_stamp_.empty() && now < next_date_refresh_time_) {
    return cached_current_date_stamp_;
  }

  std::tm local_tm;
  LocalTime(&local_tm, &now);
  char date_buf[16] = {0};
  std::strftime(date_buf, sizeof(date_buf), "%Y%m%d", &local_tm);
  cached_current_date_stamp_ = date_buf;

  std::tm next_tm = local_tm;
  next_tm.tm_hour = 0;
  next_tm.tm_min = 0;
  next_tm.tm_sec = 0;
  next_tm.tm_mday += 1;
  next_date_refresh_time_ = std::mktime(&next_tm);
  if (next_date_refresh_time_ <= now) {
    next_date_refresh_time_ = now + 1;
  }
  return cached_current_date_stamp_;
}

std::string EffectiveLogFileManager::BuildBaseFileName() const {
  return "events";
}

std::filesystem::path EffectiveLogFileManager::BuildDailyLogPath(
    const std::string& date_stamp) const {
  return BuildDailyDir(date_stamp) / (BuildBaseFileName() + ".log");
}

std::filesystem::path EffectiveLogFileManager::BuildArchiveFilePath(
    const std::filesystem::path& file_path) const {
  return std::filesystem::path(file_path.string() + kArchiveExtension);
}

std::filesystem::path EffectiveLogFileManager::BuildIndexedDailyLogPath(
    const std::string& date_stamp, int path_index) const {
  return BuildDailyDir(date_stamp) /
         (BuildBaseFileName() + "_" + std::to_string(path_index) + ".log");
}

std::string EffectiveLogFileManager::ExtractDateStamp(
    const std::filesystem::path& file_path) const {
  const std::filesystem::path parent_dir = file_path.parent_path();
  if (parent_dir.parent_path() != BuildBusinessDir()) {
    return "";
  }
  return parent_dir.filename().string();
}

bool EffectiveLogFileManager::HasArchiveError() const {
  return GetArchiveErrorCount() != 0;
}

uint64_t EffectiveLogFileManager::GetArchiveErrorCount() const {
  return archive_error_count_.load();
}

std::string EffectiveLogFileManager::GetLastArchiveError() const {
  std::lock_guard<std::mutex> lock(archive_error_mutex_);
  return last_archive_error_;
}

EffectiveWritePathStats EffectiveLogFileManager::GetWritePathStats() const {
  return EffectiveWritePathStats{
      append_chunk_count_.load(), flush_count_.load(),
      append_chunk_total_ns_.load(), resolve_path_ns_.load(),
      open_stream_ns_.load(),      write_header_ns_.load(),
      write_payload_ns_.load(),    flush_ns_.load()};
}

bool EffectiveLogFileManager::IsManagedLogFile(
    const std::filesystem::path& file_path) const {
  return file_path.extension() == ".log";
}

bool EffectiveLogFileManager::IsManagedArchiveFile(
    const std::filesystem::path& file_path) const {
  return file_path.extension() == kArchiveExtension;
}

void EffectiveLogFileManager::EnqueueArchiveLocked(
    const std::filesystem::path& file_path) {
  archive_pending_files_.push_back(file_path);
  archive_cv_.notify_one();
}

void EffectiveLogFileManager::ArchiveLoop() {
  for (;;) {
    std::filesystem::path file_path;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      archive_cv_.wait(lock, [this]() {
        return is_stopping_ || !archive_pending_files_.empty();
      });
      if (archive_pending_files_.empty()) {
        if (is_stopping_) {
          return;
        }
        continue;
      }
      file_path = std::move(archive_pending_files_.front());
      archive_pending_files_.pop_front();
    }

    try {
      ArchiveLogFile(file_path);
    } catch (const std::exception& ex) {
      RecordArchiveError(file_path, ex.what());
    } catch (...) {
      RecordArchiveError(file_path, "unknown exception");
    }
  }
}

void EffectiveLogFileManager::ArchiveLogFile(
    const std::filesystem::path& file_path) {
  if (!std::filesystem::exists(file_path)) {
    return;
  }
  const size_t source_size = fs::GetFileSize(file_path);
  if (source_size == 0) {
    std::filesystem::remove(file_path);
    return;
  }

  const std::string source_data = ReadBinaryFile(file_path);
  const std::string compressed_data =
      CompressArchivePayload(source_data, compression_level_);
  crypt::AESCrypt cryptor(shared_secret_);
  std::string encrypted_data;
  cryptor.Encrypt(compressed_data.data(), compressed_data.size(), encrypted_data);

  ArchiveFileHeader archive_header;
  archive_header.original_size = source_data.size();
  archive_header.payload_size = encrypted_data.size();
  archive_header.pub_key_size = static_cast<uint16_t>(local_public_key_.size());
  std::memcpy(archive_header.pub_key, local_public_key_.data(),
              local_public_key_.size());

  const std::filesystem::path archive_path = BuildArchiveFilePath(file_path);
  const std::filesystem::path temp_path =
      std::filesystem::path(archive_path.string() + ".tmp");
  std::string archive_file_bytes;
  archive_file_bytes.reserve(sizeof(archive_header) + encrypted_data.size());
  archive_file_bytes.append(reinterpret_cast<const char*>(&archive_header),
                            sizeof(archive_header));
  archive_file_bytes.append(encrypted_data.data(), encrypted_data.size());
  WriteBinaryFile(temp_path, archive_file_bytes);
  if (std::filesystem::exists(archive_path)) {
    std::filesystem::remove(archive_path);
  }
  std::filesystem::rename(temp_path, archive_path);
  std::filesystem::remove(file_path);

  const size_t archive_size = fs::GetFileSize(archive_path);
  if (archive_size >= source_size) {
    tracked_file_size_.fetch_add(archive_size - source_size);
  } else {
    tracked_file_size_.fetch_sub(source_size - archive_size);
  }
}

void EffectiveLogFileManager::RecordArchiveError(
    const std::filesystem::path& file_path, const std::string& error_message) {
  {
    std::lock_guard<std::mutex> lock(archive_error_mutex_);
    last_archive_error_ =
        BuildArchiveErrorMessage("archive_file", file_path, error_message);
  }
  archive_error_count_.fetch_add(1);
  LOG_ERROR("{}", GetLastArchiveError());
}

} // namespace logger
