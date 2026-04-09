#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "crypt/crypt.h"
#include "logger/log_common.h"
#include "logger/sinks/effective_decoder.h"

int main() {
  const std::filesystem::path log_dir = "effective_sink_demo_logs";
  const std::filesystem::path key_file =
      log_dir / "receiver_private_key.hex";
  const std::filesystem::path expected_file =
      log_dir / "expected_messages.txt";
  std::filesystem::path archive_file;
  const std::filesystem::path business_dir = log_dir / "logs" / "effective_demo";
  if (std::filesystem::exists(business_dir)) {
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(business_dir)) {
      if (entry.is_regular_file() && entry.path().extension() == ".archive") {
        archive_file = entry.path();
        break;
      }
    }
  }
  if (archive_file.empty()) {
    std::cerr << "effective_sink_reader_demo failed: archive file not found"
              << std::endl;
    return 1;
  }
  if (!std::filesystem::exists(key_file)) {
    std::cerr << "effective_sink_reader_demo failed: key file not found"
              << std::endl;
    return 1;
  }
  if (!std::filesystem::exists(expected_file)) {
    std::cerr << "effective_sink_reader_demo failed: expected file not found"
              << std::endl;
    return 1;
  }

  std::ifstream key_ifs(key_file, std::ios::binary);
  const std::string receiver_private_key_hex(
      (std::istreambuf_iterator<char>(key_ifs)),
      std::istreambuf_iterator<char>());
  std::ifstream expected_ifs(expected_file, std::ios::binary);
  std::vector<std::string> expected_messages;
  for (std::string line; std::getline(expected_ifs, line);) {
    expected_messages.push_back(line);
  }
  const std::vector<logger::DecodedEffectiveChunk> chunks =
      logger::DecodeEffectiveArchiveFile(
          archive_file, logger::crypt::HexKeyToBinary(receiver_private_key_hex));

  std::vector<EffectiveMsg> decoded_items;
  for (const auto& chunk : chunks) {
    decoded_items.insert(decoded_items.end(), chunk.items.begin(),
                         chunk.items.end());
  }

  bool round_trip_ok = decoded_items.size() == expected_messages.size();
  size_t mismatch_index = 0;
  if (round_trip_ok) {
    for (size_t index = 0; index < decoded_items.size(); ++index) {
      const EffectiveMsg& item = decoded_items[index];
      const bool item_ok =
          item.level() == static_cast<int>(logger::LogLevel::kInfo) &&
          item.file_name() == "effective_sink_demo.cc" &&
          item.func_name() == "main" &&
          item.line() == 55 &&
          item.log_info() == expected_messages[index];
      if (!item_ok) {
        round_trip_ok = false;
        mismatch_index = index;
        break;
      }
    }
  }

  std::cout << "effective_sink_reader_demo chunks=" << chunks.size()
            << " items=" << decoded_items.size()
            << " round_trip_ok=" << (round_trip_ok ? "true" : "false");
  if (!round_trip_ok) {
    std::cout << " mismatch_index=" << mismatch_index;
  }
  std::cout << std::endl;
  return round_trip_ok ? 0 : 1;
}
