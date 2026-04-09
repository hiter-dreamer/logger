#pragma once

#include <atomic>
#include <condition_variable>
#include <ctime>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#include "context/space.h"
#include "logger/sinks/effective_protocol.h"

namespace logger {

struct EffectiveWritePathStats {
  uint64_t append_chunk_count;
  uint64_t flush_count;
  uint64_t append_chunk_total_ns;
  uint64_t resolve_path_ns;
  uint64_t open_stream_ns;
  uint64_t write_header_ns;
  uint64_t write_payload_ns;
  uint64_t flush_ns;
};

class EffectiveLogFileManager {
 public:
  EffectiveLogFileManager(std::filesystem::path root_dir,
                          std::string business_name,
                          std::string receiver_public_key,
                          int compression_level,
                          megabytes max_single_file_size,
                          megabytes max_total_file_size);
  ~EffectiveLogFileManager();

  void RecoverTrackedFileSize();

  size_t GetTrackedFileSize() const;

  void AppendChunk(const ActiveChunkHeader& chunk_header,
                   const void* chunk_data);

  void TrimLogFiles();

  bool HasArchiveError() const;

  uint64_t GetArchiveErrorCount() const;

  std::string GetLastArchiveError() const;

  EffectiveWritePathStats GetWritePathStats() const;

 private:
  std::filesystem::path ResolveWritablePath(size_t append_bytes);

  std::filesystem::path BuildNextLogFilePathForDate(
      const std::string& date_stamp, size_t append_bytes) const;

  std::filesystem::path BuildBusinessDir() const;

  std::filesystem::path BuildDailyDir(const std::string& date_stamp) const;

  std::string BuildCurrentDateStamp() const;

  std::string BuildBaseFileName() const;

  std::filesystem::path BuildDailyLogPath(const std::string& date_stamp) const;

  std::filesystem::path BuildArchiveFilePath(
      const std::filesystem::path& file_path) const;

  std::filesystem::path BuildIndexedDailyLogPath(const std::string& date_stamp,
                                                 int path_index) const;

  std::string ExtractDateStamp(const std::filesystem::path& file_path) const;

  void OpenActiveLogStreamLocked(const std::filesystem::path& file_path);

  void FlushActiveLogStreamLocked(const std::filesystem::path& file_path);

  bool ShouldFlushActiveLogStreamLocked() const;

  const std::string& GetCurrentDateStampLocked();

  bool IsManagedLogFile(const std::filesystem::path& file_path) const;

  bool IsManagedArchiveFile(const std::filesystem::path& file_path) const;

  void EnqueueArchiveLocked(const std::filesystem::path& file_path);

  void ArchiveLoop();

  void ArchiveLogFile(const std::filesystem::path& file_path);

  void RecordArchiveError(const std::filesystem::path& file_path,
                          const std::string& error_message);

 private:
  std::filesystem::path root_dir_;
  std::string business_name_;
  std::string receiver_public_key_;
  int compression_level_;
  megabytes max_single_file_size_;
  megabytes max_total_file_size_;
  std::mutex mutex_;
  std::condition_variable archive_cv_;
  std::filesystem::path active_log_file_path_;
  std::string active_date_stamp_;
  std::string cached_current_date_stamp_;
  std::time_t next_date_refresh_time_{0};
  std::ofstream active_log_stream_;
  size_t active_log_file_size_{0};
  std::deque<std::filesystem::path> archive_pending_files_;
  std::thread archive_thread_;
  bool is_stopping_{false};
  mutable std::mutex archive_error_mutex_;
  std::string local_public_key_;
  std::string shared_secret_;
  std::string last_archive_error_;
  std::atomic<uint64_t> archive_error_count_{0};
  std::atomic<size_t> tracked_file_size_{0};
  std::atomic<uint64_t> append_chunk_count_{0};
  std::atomic<uint64_t> flush_count_{0};
  std::atomic<uint64_t> append_chunk_total_ns_{0};
  std::atomic<uint64_t> resolve_path_ns_{0};
  std::atomic<uint64_t> open_stream_ns_{0};
  std::atomic<uint64_t> write_header_ns_{0};
  std::atomic<uint64_t> write_payload_ns_{0};
  std::atomic<uint64_t> flush_ns_{0};
  size_t pending_flush_bytes_{0};
  size_t pending_flush_chunks_{0};
};

} // namespace logger
