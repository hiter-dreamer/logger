#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>

#include "crypt/crypt.h"
#include "logger/log_common.h"
#include "logger/log_handle.h"
#include "logger/sinks/effective_sink.h"

int main() {
  const std::filesystem::path log_dir = "effective_sink_demo_logs";
  std::filesystem::remove_all(log_dir);
  std::filesystem::create_directories(log_dir);

  const logger::crypt::ECDHKeyPair server_key = logger::crypt::GenECDHKey();
  {
    std::ofstream key_ofs(log_dir / "receiver_private_key.hex",
                          std::ios::binary | std::ios::trunc);
    key_ofs << logger::crypt::BinaryKeyToHex(server_key.private_key);
  }
  std::ofstream expected_ofs(log_dir / "expected_messages.txt",
                             std::ios::binary | std::ios::trunc);
  if (!expected_ofs.is_open()) {
    std::cerr << "effective_sink_demo failed: expected_messages.txt open failed"
              << std::endl;
    return 1;
  }
  logger::EffectiveSink::Config conf{
      log_dir,
      "effective_demo",
      server_key.public_key,
      std::chrono::minutes(5),
      logger::megabytes(1),
      logger::megabytes(8),
  };

  const auto effective_sink = std::make_shared<logger::EffectiveSink>(conf);
  logger::LogHandle log_handle(effective_sink);
  log_handle.SetLevel(logger::LogLevel::kTrace);

  const std::string repeated_block =
      "compressible-demo-block-abcdefghijklmnopqrstuvwxyz-0123456789-"
      "compressible-demo-block-abcdefghijklmnopqrstuvwxyz-0123456789-"
      "compressible-demo-block-abcdefghijklmnopqrstuvwxyz-0123456789-";
  size_t raw_message_bytes = 0;
  for (int index = 0; index < 256; ++index) {
    const std::string message =
        "effective sink demo message " + std::to_string(index) + " " +
        repeated_block + repeated_block + repeated_block + repeated_block;
    raw_message_bytes += message.size();
    expected_ofs << message << '\n';
    log_handle.Log(logger::SourceLocation{__FILE__, __LINE__, __func__},
                   logger::LogLevel::kInfo, message);
  }
  effective_sink->Flush();

  size_t log_file_count = 0;
  size_t total_bytes = 0;
  const std::filesystem::path business_dir =
      log_dir / "logs" / conf.business_name;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(
           business_dir)) {
    if (entry.is_regular_file() && entry.path().extension() == ".log") {
      ++log_file_count;
      total_bytes += std::filesystem::file_size(entry.path());
      std::filesystem::copy_file(entry.path(), log_dir / "effective_demo_latest.log",
                                 std::filesystem::copy_options::overwrite_existing);
    }
  }

  std::cout << "effective_sink_demo log_dir=" << log_dir
            << " log_file_count=" << log_file_count
            << " raw_message_bytes=" << raw_message_bytes
            << " total_bytes=" << total_bytes << std::endl;

  if (log_file_count == 0 || total_bytes == 0) {
    std::cerr << "effective_sink_demo failed: no log file generated"
              << std::endl;
    return 1;
  }
  return 0;
}
