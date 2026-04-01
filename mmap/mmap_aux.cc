#include "mmap/mmap_aux.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include "utils/defer.h"
#include "utils/file_util.h"
#include "utils/sys_util.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace logger {
namespace {

constexpr size_t kDefaultCapacity = 512 * 1024;

bool FitsU32_(size_t value) {
  return value <= static_cast<size_t>(std::numeric_limits<uint32_t>::max());
}

size_t GetValidCapacity_(size_t size) {
  const size_t page_size = GetPageSize();
  if (page_size == 0) {
    return size;
  }
  return (size + page_size - 1) / page_size * page_size;
}

} // namespace

MmapAux::MmapAux(fpath file_path)
    : file_path_(std::move(file_path)), handle_(nullptr), capacity_(0) {
  const size_t file_size = fs::GetFileSize(file_path_);
  const size_t dst_size = std::max(file_size, kDefaultCapacity);
  Reserve_(dst_size);
  Init_();
}

MmapAux::~MmapAux() {
  Sync_();
  Unmap_();
}

void MmapAux::Reserve_(size_t new_size) {
  if (new_size <= capacity_) {
    return;
  }

  new_size = GetValidCapacity_(new_size);
  if (new_size <= capacity_) {
    return;
  }

  Sync_();
  Unmap_();

  if (!TryMap_(new_size)) {
    return;
  }
  capacity_ = new_size;
}

void MmapAux::Unmap_() {
  if (!handle_) {
    return;
  }

#if defined(_WIN32)
  UnmapViewOfFile(handle_);
#else
  munmap(handle_, capacity_);
#endif

  handle_ = nullptr;
  capacity_ = 0;
}

bool MmapAux::TryMap_(size_t capacity) {
  if (capacity < sizeof(MmapHeader)) {
    return false;
  }

#if defined(_WIN32)
  const std::wstring wide_path = file_path_.wstring();
  HANDLE file = CreateFileW(wide_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  LOG_DEFER {
    if (file != INVALID_HANDLE_VALUE) {
      CloseHandle(file);
    }
  });

  if (file == INVALID_HANDLE_VALUE) {
    return false;
  }

  LARGE_INTEGER li;
  li.QuadPart = static_cast<LONGLONG>(capacity);
  if (!SetFilePointerEx(file, li, nullptr, FILE_BEGIN) || !SetEndOfFile(file)) {
    return false;
  }

  HANDLE mapping = CreateFileMappingW(
      file, nullptr, PAGE_READWRITE, static_cast<DWORD>(li.QuadPart >> 32),
      static_cast<DWORD>(li.QuadPart & 0xffffffffu), nullptr);
  LOG_DEFER {
    if (mapping != nullptr) {
      CloseHandle(mapping);
    }
  });

  if (mapping == nullptr) {
    return false;
  }

  void *mapped = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, capacity);
  if (mapped == nullptr) {
    return false;
  }

  handle_ = mapped;
  return true;
#else
  int fd =
      open(file_path_.string().c_str(), O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
  LOG_DEFER {
    if (fd != -1) {
      close(fd);
    }
  });

  if (fd == -1) {
    return false;
  }

  if (ftruncate(fd, static_cast<off_t>(capacity)) != 0) {
    return false;
  }

  void *mapped =
      mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (mapped == MAP_FAILED) {
    return false;
  }

  handle_ = mapped;
  return true;
#endif
}

void MmapAux::Init_() {
  MmapHeader *header = Header_();
  if (!header) {
    return;
  }

  if (!IsHeaderValid_(header)) {
    header->magic = MmapHeader::kMagic;
    header->size = 0;
  }
}

MmapAux::MmapHeader *MmapAux::Header_() const {
  if (!handle_ || capacity_ < sizeof(MmapHeader)) {
    return nullptr;
  }
  return static_cast<MmapHeader *>(handle_);
}

void MmapAux::Resize(size_t new_size) {
  if (!FitsU32_(new_size)) {
    return;
  }

  EnsureCapacity_(new_size);
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    return;
  }

  if (new_size > PayloadCapacity_()) {
    return;
  }

  header->size = static_cast<uint32_t>(new_size);
}

bool MmapAux::IsValid_() const { return IsHeaderValid_(Header_()); }

void MmapAux::EnsureCapacity_(size_t new_size) {
  if (new_size > std::numeric_limits<size_t>::max() - sizeof(MmapHeader)) {
    return;
  }

  const size_t real_size = new_size + sizeof(MmapHeader);
  if (real_size <= capacity_) {
    return;
  }

  Reserve_(real_size);
}

uint8_t *MmapAux::Data() const {
  if (!IsHeaderValid_(Header_())) {
    return nullptr;
  }
  return static_cast<uint8_t *>(handle_) + sizeof(MmapHeader);
}

size_t MmapAux::Size() const {
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    return 0;
  }
  return static_cast<size_t>(header->size);
}

void MmapAux::Clear() {
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    return;
  }
  header->size = 0;
}

void MmapAux::Push(const void *data, size_t size) {
  if (size > 0 && data == nullptr) {
    return;
  }

  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    return;
  }

  const size_t cur_size = static_cast<size_t>(header->size);
  if (size > std::numeric_limits<size_t>::max() - cur_size) {
    return;
  }

  const size_t new_size = cur_size + size;
  if (!FitsU32_(new_size)) {
    return;
  }

  EnsureCapacity_(new_size);
  header = Header_();
  if (!IsHeaderValid_(header)) {
    return;
  }
  if (new_size > PayloadCapacity_()) {
    return;
  }

  uint8_t *dest = static_cast<uint8_t *>(handle_) + sizeof(MmapHeader);
  std::memcpy(dest + cur_size, data, size);
  header->size = static_cast<uint32_t>(new_size);
}

double MmapAux::GetRatio() const {
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    return 0.0;
  }

  const size_t payload_cap = PayloadCapacity_();
  if (payload_cap == 0) {
    return 0.0;
  }

  return static_cast<double>(header->size) / static_cast<double>(payload_cap);
}

size_t MmapAux::Capacity_() const noexcept { return capacity_; }
size_t MmapAux::PayloadCapacity_() const noexcept {
  return capacity_ > sizeof(MmapHeader) ? (capacity_ - sizeof(MmapHeader)) : 0;
}

bool MmapAux::IsHeaderValid_(const MmapHeader *header) const noexcept {
  return header && header->magic == MmapHeader::kMagic &&
         static_cast<size_t>(header->size) <= PayloadCapacity_();
}

bool MmapAux::Empty() const { return Size() == 0; }

void MmapAux::Sync_() {
  if (!handle_ || capacity_ == 0) {
    return;
  }

#if defined(_WIN32)
  FlushViewOfFile(handle_, capacity_);
#else
  msync(handle_, capacity_, MS_SYNC);
#endif
}

} // namespace logger
