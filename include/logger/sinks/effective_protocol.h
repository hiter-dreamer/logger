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

struct EffectiveChunkHeader {
  static constexpr uint64_t kMagic = 0xdeadbeefdada1100;
  static constexpr uint16_t kVersion = 1;
  uint64_t magic;
  uint16_t version;
  uint16_t compression_algorithm;
  uint16_t encryption_algorithm;
  uint16_t reserved;
  uint16_t pub_key_size;
  uint16_t reserved2;
  uint64_t size;
  char pub_key[128];

  EffectiveChunkHeader()
      : magic(kMagic),
        version(kVersion),
        compression_algorithm(
            static_cast<uint16_t>(EffectiveCompressionAlgorithm::kNone)),
        encryption_algorithm(
            static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kNone)),
        reserved(0),
        pub_key_size(0),
        reserved2(0),
        size(0) {}
};

struct EffectiveItemHeader {
  static constexpr uint32_t kMagic = 0xbe5fba11;
  static constexpr uint16_t kVersion = 1;
  uint32_t magic;
  uint16_t version;
  uint16_t reserved;
  uint32_t size;

  EffectiveItemHeader()
      : magic(kMagic), version(kVersion), reserved(0), size(0) {}
};

} // namespace logger
