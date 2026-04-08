#include "logger/sinks/effective_log_file_manager.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "logger/internal_log.h"
#include "utils/file_util.h"
#include "utils/sys_utils.h"

namespace logger {

namespace {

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

} // namespace

EffectiveLogFileManager::EffectiveLogFileManager(
    std::filesystem::path root_dir, std::string business_name,
    megabytes max_single_file_size, megabytes max_total_file_size)
    : root_dir_(std::move(root_dir)),
      business_name_(std::move(business_name)),
      max_single_file_size_(max_single_file_size),
      max_total_file_size_(max_total_file_size) {}

void EffectiveLogFileManager::RecoverTrackedFileSize() {
  size_t total_size = 0;
  const std::filesystem::path business_dir = BuildBusinessDir();
  if (!std::filesystem::exists(business_dir)) {
    tracked_file_size_.store(0);
    return;
  }
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(business_dir)) {
    if (entry.is_regular_file() && entry.path().extension() == ".log") {
      total_size += fs::GetFileSize(entry.path());
    }
  }
  tracked_file_size_.store(total_size);
}

size_t EffectiveLogFileManager::GetTrackedFileSize() const {
  return tracked_file_size_.load();
}

void EffectiveLogFileManager::AppendChunk(const EffectiveChunkHeader& chunk_header,
                                          const void* chunk_data) {
  if (chunk_data == nullptr && chunk_header.size > 0) {
    throw std::invalid_argument(
        "EffectiveLogFileManager::AppendChunk chunk_data is null");
  }

  const size_t append_bytes = sizeof(chunk_header) + chunk_header.size;
  std::lock_guard<std::mutex> lock(mutex_);
  const std::filesystem::path file_path = ResolveWritablePath(append_bytes);
  OpenActiveLogStreamLocked(file_path);

  active_log_stream_.write(reinterpret_cast<const char*>(&chunk_header),
                           sizeof(chunk_header));
  if (!active_log_stream_.good()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "write_chunk_header", file_path, chunk_header.size,
        chunk_header.pub_key_size));
  }

  active_log_stream_.write(reinterpret_cast<const char*>(chunk_data),
                           static_cast<std::streamsize>(chunk_header.size));
  if (!active_log_stream_.good()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "write_chunk_payload", file_path, chunk_header.size,
        chunk_header.pub_key_size));
  }
  active_log_stream_.flush();
  if (!active_log_stream_.good()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "flush", file_path, chunk_header.size, chunk_header.pub_key_size));
  }

  tracked_file_size_.fetch_add(append_bytes);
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
    if (entry.is_regular_file() && entry.path().extension() == ".log") {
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
  const std::string current_date_stamp = BuildCurrentDateStamp();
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
      fs::GetFileSize(active_log_file_path_) <= max_single_bytes - append_bytes) {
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

  if (active_log_stream_.is_open()) {
    active_log_stream_.close();
  }
  active_log_stream_.clear();
  active_log_stream_.open(file_path, std::ios::binary | std::ios::app);
  if (!active_log_stream_.is_open()) {
    throw std::runtime_error(BuildFileWriteErrorMessage(
        "open", file_path, 0, 0));
  }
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

std::string EffectiveLogFileManager::BuildBaseFileName() const {
  return "events";
}

std::filesystem::path EffectiveLogFileManager::BuildDailyLogPath(
    const std::string& date_stamp) const {
  return BuildDailyDir(date_stamp) / (BuildBaseFileName() + ".log");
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

} // namespace logger
