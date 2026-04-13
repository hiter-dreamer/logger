#pragma once

#include <cstdint>

namespace logger {

enum class EffectiveCompressionAlgorithm : uint16_t {
  kNone = 0,
  kZstd = 1,
};

enum class EffectiveEncryptionAlgorithm : uint16_t {
  kNone = 0,
  kAesGcm = 1,
};

struct ActiveChunkHeader {
  static constexpr uint64_t kMagic = 0xdeadbeefdada1100;
  static constexpr uint16_t kVersion = 2;
  uint64_t magic;
  uint16_t version;
  uint16_t compression_algorithm;
  uint32_t record_count;
  uint64_t payload_size;

  ActiveChunkHeader()
      : magic(kMagic),
        version(kVersion),
        compression_algorithm(
            static_cast<uint16_t>(EffectiveCompressionAlgorithm::kNone)),
        record_count(0),
        payload_size(0) {}
};

struct ArchiveFileHeader {
  static constexpr uint64_t kMagic = 0xdeadbeefdada2200;
  static constexpr uint16_t kVersion = 1;
  uint64_t magic;
  uint16_t version;
  uint16_t compression_algorithm;
  uint16_t encryption_algorithm;
  uint16_t reserved;
  uint16_t pub_key_size;
  uint16_t reserved2;
  uint64_t original_size;
  uint64_t payload_size;
  char pub_key[128];

  ArchiveFileHeader()
      : magic(kMagic),
        version(kVersion),
        compression_algorithm(
            static_cast<uint16_t>(EffectiveCompressionAlgorithm::kNone)),
        encryption_algorithm(
            static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kAesGcm)),
        reserved(0),
        pub_key_size(0),
        reserved2(0),
        original_size(0),
        payload_size(0) {}
};

} // namespace logger
