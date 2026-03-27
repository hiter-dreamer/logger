#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace logger {
// MmapAux manages a file-backed memory region for append-style binary storage.
// Type choices:
// - size_t: in-memory sizes/capacities and pointer arithmetic on current
// platform.
// - uint8_t*: raw byte view of payload data.
// - uint32_t in MmapHeader: fixed-width on-disk metadata for cross-platform
// stability.
class MmapAux {
public:
  using fpath = std::filesystem::path;
  explicit MmapAux(fpath file_path);

  ~MmapAux();

  MmapAux(const MmapAux &) = delete;

  MmapAux &operator=(const MmapAux &) = delete;

  // Adjust logical payload size (not including header).
  void Resize(size_t new_size);

  // Returns payload start as a raw byte pointer, or nullptr when invalid.
  uint8_t *Data() const;

  // Current logical payload size in bytes.
  size_t Size() const;

  // Reset logical payload size to zero.
  void Clear();

  // Append raw bytes to payload, growing mapping when needed.
  void Push(const void *data, size_t size);

  // Utilization ratio in [0, 1], based on payload size / payload capacity.
  double GetRatio() const;

  bool Empty() const;

private:
  // ===== Internal structures =====
  struct MmapHeader {
    static constexpr uint32_t kMagic = 0xdeadbeef;
    uint32_t magic = kMagic; // Format signature for validity checks.
    uint32_t size; // Logical payload size (bytes), fixed-width on disk.
  };

private:
  // ===== Internal methods =====
  void Reserve_(size_t new_size);

  void EnsureCapacity_(size_t new_size);

  size_t Capacity_() const noexcept;

  bool TryMap_(size_t capacity);

  void Unmap_();

  void Sync_();

  bool IsValid_() const;

  MmapHeader *Header_() const;
  size_t PayloadCapacity_() const noexcept;
  bool IsHeaderValid_(const MmapHeader *header) const noexcept;

  void Init_();

private:
  // ===== Data members =====
  fpath file_path_;
  void *handle_;
  size_t capacity_;
};
} // namespace logger
