#pragma once

#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

#include "context/space.h"
#include "logger/sinks/effective_protocol.h"

namespace logger {

class EffectiveLogFileManager {
 public:
  EffectiveLogFileManager(std::filesystem::path root_dir,
                          std::string business_name,
                          megabytes max_single_file_size,
                          megabytes max_total_file_size);

  void RecoverTrackedFileSize();

  size_t GetTrackedFileSize() const;

  void AppendChunk(const EffectiveChunkHeader& chunk_header,
                   const void* chunk_data);

  void TrimLogFiles();

 private:
  std::filesystem::path ResolveWritablePath(size_t append_bytes);

  std::filesystem::path BuildNextLogFilePathForDate(
      const std::string& date_stamp, size_t append_bytes) const;

  std::filesystem::path BuildBusinessDir() const;

  std::filesystem::path BuildDailyDir(const std::string& date_stamp) const;

  std::string BuildCurrentDateStamp() const;

  std::string BuildBaseFileName() const;

  std::filesystem::path BuildDailyLogPath(const std::string& date_stamp) const;

  std::filesystem::path BuildIndexedDailyLogPath(const std::string& date_stamp,
                                                 int path_index) const;

  std::string ExtractDateStamp(const std::filesystem::path& file_path) const;

  void OpenActiveLogStreamLocked(const std::filesystem::path& file_path);

 private:
  std::filesystem::path root_dir_;
  std::string business_name_;
  megabytes max_single_file_size_;
  megabytes max_total_file_size_;
  std::mutex mutex_;
  std::filesystem::path active_log_file_path_;
  std::string active_date_stamp_;
  std::ofstream active_log_stream_;
  std::atomic<size_t> tracked_file_size_{0};
};

} // namespace logger
