#include "logger/formatter/effective_formatter.h"

#include <array>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <stdexcept>
#include <string_view>

#include "utils/sys_utils.h"

namespace logger {

namespace {

constexpr uint8_t kLevelFieldTag = 0x08;
constexpr uint8_t kTimestampFieldTag = 0x10;
constexpr uint8_t kPidFieldTag = 0x18;
constexpr uint8_t kTidFieldTag = 0x20;
constexpr uint8_t kLineFieldTag = 0x28;
constexpr uint8_t kFileNameFieldTag = 0x32;
constexpr uint8_t kFuncNameFieldTag = 0x3a;
constexpr uint8_t kLogInfoFieldTag = 0x42;
constexpr size_t kCallsiteCacheEntryCount = 8;
constexpr size_t kInitialFormatterReserveBytes = 256;
constexpr size_t kFormatterReserveGrowthFactorNumerator = 3;
constexpr size_t kFormatterReserveGrowthFactorDenominator = 2;
constexpr char kEncodedDebugLevelPrefix[] = {static_cast<char>(kLevelFieldTag),
                                             static_cast<char>(1)};
constexpr char kEncodedInfoLevelPrefix[] = {static_cast<char>(kLevelFieldTag),
                                            static_cast<char>(2)};
constexpr char kEncodedWarnLevelPrefix[] = {static_cast<char>(kLevelFieldTag),
                                            static_cast<char>(3)};
constexpr char kEncodedErrorLevelPrefix[] = {static_cast<char>(kLevelFieldTag),
                                             static_cast<char>(4)};
constexpr char kEncodedFatalLevelPrefix[] = {static_cast<char>(kLevelFieldTag),
                                             static_cast<char>(5)};
constexpr char kEncodedOffLevelPrefix[] = {static_cast<char>(kLevelFieldTag),
                                           static_cast<char>(6)};

struct EncodedCallsiteCache {
  bool valid = false;
  const char* file_data = nullptr;
  size_t file_size = 0;
  const char* func_data = nullptr;
  size_t func_size = 0;
  int32_t line = 0;
  std::string encoded_prefix;
};

void AppendVarint(uint64_t value, MemoryBuf* dest) {
  if (dest == nullptr) {
    throw std::invalid_argument("AppendVarint dest is null");
  }
  while (value >= 0x80U) {
    dest->push_back(static_cast<char>((value & 0x7fU) | 0x80U));
    value >>= 7U;
  }
  dest->push_back(static_cast<char>(value));
}

void AppendVarintField(uint8_t field_tag, uint64_t value, MemoryBuf* dest) {
  if (dest == nullptr) {
    throw std::invalid_argument("AppendVarintField dest is null");
  }
  dest->push_back(static_cast<char>(field_tag));
  AppendVarint(value, dest);
}

void AppendLengthDelimitedField(uint8_t field_tag, std::string_view value,
                                MemoryBuf* dest) {
  if (dest == nullptr) {
    throw std::invalid_argument("AppendLengthDelimitedField dest is null");
  }
  dest->push_back(static_cast<char>(field_tag));
  AppendVarint(value.size(), dest);
  dest->append(value.data(), value.size());
}

size_t GetVarintSize(uint64_t value) {
  size_t encoded_size = 1;
  while (value >= 0x80U) {
    value >>= 7U;
    ++encoded_size;
  }
  return encoded_size;
}

size_t GetOptionalVarintFieldSize(uint64_t value) {
  if (value == 0U) {
    return 0;
  }
  return 1 + GetVarintSize(value);
}

size_t GetOptionalLengthDelimitedFieldSize(std::string_view value) {
  if (value.empty()) {
    return 0;
  }
  return 1 + GetVarintSize(value.size()) + value.size();
}

void AppendOptionalVarintField(uint8_t field_tag, uint64_t value,
                               MemoryBuf* dest) {
  if (value == 0U) {
    return;
  }
  AppendVarintField(field_tag, value, dest);
}

void AppendOptionalLengthDelimitedField(uint8_t field_tag,
                                        std::string_view value,
                                        MemoryBuf* dest) {
  if (value.empty()) {
    return;
  }
  AppendLengthDelimitedField(field_tag, value, dest);
}

char* WriteVarintToBuffer(uint64_t value, char* dest) {
  if (dest == nullptr) {
    throw std::invalid_argument("WriteVarintToBuffer dest is null");
  }
  while (value >= 0x80U) {
    *dest = static_cast<char>((value & 0x7fU) | 0x80U);
    value >>= 7U;
    ++dest;
  }
  *dest = static_cast<char>(value);
  return dest + 1;
}

char* WriteOptionalVarintFieldToBuffer(uint8_t field_tag, uint64_t value,
                                       char* dest) {
  if (value == 0U) {
    return dest;
  }
  if (dest == nullptr) {
    throw std::invalid_argument("WriteOptionalVarintFieldToBuffer dest is null");
  }
  *dest = static_cast<char>(field_tag);
  return WriteVarintToBuffer(value, dest + 1);
}

char* WriteOptionalLengthDelimitedFieldToBuffer(uint8_t field_tag,
                                                std::string_view value,
                                                char* dest) {
  if (value.empty()) {
    return dest;
  }
  if (dest == nullptr) {
    throw std::invalid_argument(
        "WriteOptionalLengthDelimitedFieldToBuffer dest is null");
  }
  *dest = static_cast<char>(field_tag);
  char* write_cursor = WriteVarintToBuffer(value.size(), dest + 1);
  std::memcpy(write_cursor, value.data(), value.size());
  return write_cursor + value.size();
}

std::string_view GetEncodedLevelPrefix(LogLevel level) {
  switch (level) {
  case LogLevel::kTrace:
    return std::string_view{};
  case LogLevel::kDebug:
    return std::string_view{kEncodedDebugLevelPrefix,
                            sizeof(kEncodedDebugLevelPrefix)};
  case LogLevel::kInfo:
    return std::string_view{kEncodedInfoLevelPrefix,
                            sizeof(kEncodedInfoLevelPrefix)};
  case LogLevel::kWarn:
    return std::string_view{kEncodedWarnLevelPrefix,
                            sizeof(kEncodedWarnLevelPrefix)};
  case LogLevel::kError:
    return std::string_view{kEncodedErrorLevelPrefix,
                            sizeof(kEncodedErrorLevelPrefix)};
  case LogLevel::kFatal:
    return std::string_view{kEncodedFatalLevelPrefix,
                            sizeof(kEncodedFatalLevelPrefix)};
  case LogLevel::kOff:
    return std::string_view{kEncodedOffLevelPrefix,
                            sizeof(kEncodedOffLevelPrefix)};
  }
  throw std::invalid_argument("GetEncodedLevelPrefix invalid log level");
}

const MemoryBuf& GetEncodedThreadPrefix() {
  static const size_t process_id = GetProcessId();
  static thread_local const size_t thread_id = GetThreadId();
  static thread_local const MemoryBuf encoded_thread_prefix = []() {
    MemoryBuf prefix;
    prefix.reserve(24);
    AppendOptionalVarintField(kPidFieldTag, static_cast<uint32_t>(process_id),
                              &prefix);
    AppendOptionalVarintField(kTidFieldTag, static_cast<uint32_t>(thread_id),
                              &prefix);
    return prefix;
  }();
  return encoded_thread_prefix;
}

bool IsSameCallsite(const SourceLocation& location,
                    const EncodedCallsiteCache& cache) {
  return cache.valid && location.line == cache.line &&
         location.file_name.size() == cache.file_size &&
         location.func_name.size() == cache.func_size &&
         location.file_name.data() == cache.file_data &&
         location.func_name.data() == cache.func_data;
}

const MemoryBuf& GetEncodedCallsitePrefix(const SourceLocation& location) {
  static thread_local std::array<EncodedCallsiteCache,
                                 kCallsiteCacheEntryCount>
      caches{};
  static thread_local size_t next_cache_index = 0;

  for (EncodedCallsiteCache& cache : caches) {
    if (IsSameCallsite(location, cache)) {
      return cache.encoded_prefix;
    }
  }

  EncodedCallsiteCache& cache = caches[next_cache_index];
  next_cache_index = (next_cache_index + 1) % caches.size();
  cache.valid = true;
  cache.file_data = location.file_name.data();
  cache.file_size = location.file_name.size();
  cache.func_data = location.func_name.data();
  cache.func_size = location.func_name.size();
  cache.line = location.line;
  cache.encoded_prefix.clear();
  cache.encoded_prefix.reserve(location.file_name.size() +
                               location.func_name.size() + 32);
  AppendOptionalVarintField(kLineFieldTag, static_cast<uint32_t>(location.line),
                            &cache.encoded_prefix);
  AppendOptionalLengthDelimitedField(kFileNameFieldTag, location.file_name,
                                     &cache.encoded_prefix);
  AppendOptionalLengthDelimitedField(kFuncNameFieldTag, location.func_name,
                                     &cache.encoded_prefix);
  return cache.encoded_prefix;
}

size_t EstimateEncodedMessageBytes(const LogMsg& msg) {
  return msg.message.size() + msg.location.file_name.size() +
         msg.location.func_name.size() + 64;
}

size_t GetExactEncodedMessageBytes(std::string_view encoded_level_prefix,
                                   uint64_t timestamp_ms,
                                   const MemoryBuf& encoded_thread_prefix,
                                   const MemoryBuf& encoded_callsite_prefix,
                                   std::string_view message) {
  return encoded_level_prefix.size() +
         GetOptionalVarintFieldSize(timestamp_ms) +
         encoded_thread_prefix.size() + encoded_callsite_prefix.size() +
         GetOptionalLengthDelimitedFieldSize(message);
}

size_t ResolveStableReserveBytes(size_t required_bytes) {
  static thread_local size_t stable_reserve_bytes =
      kInitialFormatterReserveBytes;
  if (required_bytes > stable_reserve_bytes) {
    size_t grown_reserve_bytes =
        stable_reserve_bytes * kFormatterReserveGrowthFactorNumerator /
        kFormatterReserveGrowthFactorDenominator;
    if (grown_reserve_bytes < required_bytes) {
      grown_reserve_bytes = required_bytes;
    }
    stable_reserve_bytes = grown_reserve_bytes;
  }
  return stable_reserve_bytes;
}

} // namespace

void EffectiveFormatter::Format(const LogMsg& msg, MemoryBuf* dest) {
  if (dest == nullptr) {
    throw std::invalid_argument("EffectiveFormatter::Format dest is null");
  }

  const int64_t timestamp_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          msg.timestamp.time_since_epoch())
          .count();
  const std::string_view encoded_level_prefix = GetEncodedLevelPrefix(msg.level);
  const MemoryBuf& encoded_thread_prefix = GetEncodedThreadPrefix();
  const MemoryBuf& encoded_callsite_prefix =
      GetEncodedCallsitePrefix(msg.location);
  const size_t estimated_bytes = EstimateEncodedMessageBytes(msg);
  const size_t exact_encoded_bytes =
      GetExactEncodedMessageBytes(encoded_level_prefix,
                                  static_cast<uint64_t>(timestamp_ms),
                                  encoded_thread_prefix, encoded_callsite_prefix,
                                  msg.message);

  const size_t stable_reserve_bytes =
      ResolveStableReserveBytes(std::max(estimated_bytes, exact_encoded_bytes));
  if (dest->capacity() < stable_reserve_bytes) {
    dest->reserve(stable_reserve_bytes);
  }
  dest->resize(exact_encoded_bytes);
  char* write_cursor = dest->data();
  if (!encoded_level_prefix.empty()) {
    std::memcpy(write_cursor, encoded_level_prefix.data(),
                encoded_level_prefix.size());
    write_cursor += encoded_level_prefix.size();
  }
  write_cursor = WriteOptionalVarintFieldToBuffer(
      kTimestampFieldTag, static_cast<uint64_t>(timestamp_ms), write_cursor);
  if (!encoded_thread_prefix.empty()) {
    std::memcpy(write_cursor, encoded_thread_prefix.data(),
                encoded_thread_prefix.size());
    write_cursor += encoded_thread_prefix.size();
  }
  if (!encoded_callsite_prefix.empty()) {
    std::memcpy(write_cursor, encoded_callsite_prefix.data(),
                encoded_callsite_prefix.size());
    write_cursor += encoded_callsite_prefix.size();
  }
  write_cursor = WriteOptionalLengthDelimitedFieldToBuffer(
      kLogInfoFieldTag, msg.message, write_cursor);
  if (static_cast<size_t>(write_cursor - dest->data()) != exact_encoded_bytes) {
    throw std::runtime_error(
        "EffectiveFormatter::Format encoded size mismatch");
  }
}

} // namespace logger
