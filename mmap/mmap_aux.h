#pragma once

#include <filesystem>
#include <memory>

namespace logger {
class MmapAux {
public:
  using fpath = std::filesystem::path;
  explicit MmapAux(fpath file_path);

  ~MmapAux() = default;

  MmapAux(const MmapAux &) = delete;

  MmapAux &operator=(const MmapAux &) = delete;

  void Resize(size_t new_size);

  uint8_t *Data() const;

  size_t Size() const;

  void Clear();

  void Push(const void *data, size_t size);

  double GetRatio() const;

  bool Empty() const;

private:
  // ===== Internal structures =====
  struct MmapHeader {
    static constexpr uint32_t kMagic = 0xdeadbeef;
    uint32_t magic = kMagic; //初始化即合法
    uint32_t size;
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

  void Init_();

private:
  // ===== Data members =====
  fpath file_path_;
  void *handle_;
  size_t capacity_;
};
} // namespace logger
