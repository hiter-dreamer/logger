#include "mmap/mmap_aux.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include "utils/defer.h"
#include "utils/file_util.h"
#include "utils/sys_utils.h"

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

std::string BuildMmapErrorMessage(const std::filesystem::path& file_path,
                                  const char* stage, size_t capacity,
                                  const std::string& detail) {
  std::ostringstream message_stream;
  message_stream << "MmapAux " << stage << " failed, file_path="
                 << file_path.string() << ", capacity=" << capacity
                 << ", detail=" << detail;
  return message_stream.str();
}

std::string BuildSimpleMmapErrorMessage(const std::filesystem::path& file_path,
                                        const char* stage,
                                        const std::string& detail) {
  std::ostringstream message_stream;
  message_stream << "MmapAux " << stage << " failed, file_path="
                 << file_path.string() << ", detail=" << detail;
  return message_stream.str();
}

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
  try {
    Sync_();
  } catch (const std::exception& ex) {
    std::fprintf(stderr, "MmapAux destructor sync failed: %s\n", ex.what());
    std::fflush(stderr);
  }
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

  std::string error_message;
  if (!TryMap_(new_size, &error_message)) {
    throw std::runtime_error(BuildMmapErrorMessage(
        file_path_, "Reserve_", new_size, error_message));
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

bool MmapAux::TryMap_(size_t capacity, std::string* error_message) {
  if (capacity < sizeof(MmapHeader)) {
    if (error_message != nullptr) {
      *error_message = "capacity is smaller than header size";
    }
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
    if (error_message != nullptr) {
      *error_message = std::system_category().message(
          static_cast<int>(GetLastError()));
    }
    return false;
  }

  LARGE_INTEGER li;
  li.QuadPart = static_cast<LONGLONG>(capacity);
  if (!SetFilePointerEx(file, li, nullptr, FILE_BEGIN) || !SetEndOfFile(file)) {
    if (error_message != nullptr) {
      *error_message = std::system_category().message(
          static_cast<int>(GetLastError()));
    }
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
    if (error_message != nullptr) {
      *error_message = std::system_category().message(
          static_cast<int>(GetLastError()));
    }
    return false;
  }

  void *mapped = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, capacity);
  if (mapped == nullptr) {
    if (error_message != nullptr) {
      *error_message = std::system_category().message(
          static_cast<int>(GetLastError()));
    }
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
    if (error_message != nullptr) {
      *error_message = std::system_category().message(errno);
    }
    return false;
  }

  if (ftruncate(fd, static_cast<off_t>(capacity)) != 0) {
    if (error_message != nullptr) {
      *error_message = std::system_category().message(errno);
    }
    return false;
  }

  void *mapped =
      mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (mapped == MAP_FAILED) {
    if (error_message != nullptr) {
      *error_message = std::system_category().message(errno);
    }
    return false;
  }

  handle_ = mapped;
  return true;
#endif
}

void MmapAux::Init_() {
  MmapHeader *header = Header_();
  if (!header) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Init_", "mapped header is null"));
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
    throw std::overflow_error(BuildSimpleMmapErrorMessage(
        file_path_, "Resize", "new_size exceeds uint32_t range"));
  }

  EnsureCapacity_(new_size);
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Resize", "mmap header is invalid"));
  }

  if (new_size > PayloadCapacity_()) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Resize", "new_size exceeds payload capacity"));
  }

  header->size = static_cast<uint32_t>(new_size);
}

void MmapAux::EnsureCapacity_(size_t new_size) {
  if (new_size > std::numeric_limits<size_t>::max() - sizeof(MmapHeader)) {
    throw std::overflow_error(BuildSimpleMmapErrorMessage(
        file_path_, "EnsureCapacity_", "new_size overflows header growth"));
  }

  const size_t real_size = new_size + sizeof(MmapHeader);
  if (real_size <= capacity_) {
    return;
  }

  Reserve_(real_size);
}

uint8_t *MmapAux::Data() const {
  if (!IsHeaderValid_(Header_())) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Data", "mmap header is invalid"));
  }
  return static_cast<uint8_t *>(handle_) + sizeof(MmapHeader);
}

size_t MmapAux::Size() const {
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Size", "mmap header is invalid"));
  }
  return static_cast<size_t>(header->size);
}

void MmapAux::Clear() {
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Clear", "mmap header is invalid"));
  }
  header->size = 0;
}

void MmapAux::Push(const void *data, size_t size) {
  if (size > 0 && data == nullptr) {
    throw std::invalid_argument(BuildSimpleMmapErrorMessage(
        file_path_, "Push", "data is null while size is non-zero"));
  }

  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Push", "mmap header is invalid"));
  }

  const size_t cur_size = static_cast<size_t>(header->size);
  if (size > std::numeric_limits<size_t>::max() - cur_size) {
    throw std::overflow_error(BuildSimpleMmapErrorMessage(
        file_path_, "Push", "payload size overflow"));
  }

  const size_t new_size = cur_size + size;
  if (!FitsU32_(new_size)) {
    throw std::overflow_error(BuildSimpleMmapErrorMessage(
        file_path_, "Push", "new payload size exceeds uint32_t range"));
  }

  EnsureCapacity_(new_size);
  header = Header_();
  if (!IsHeaderValid_(header)) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Push", "mmap header is invalid after grow"));
  }
  if (new_size > PayloadCapacity_()) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "Push", "new payload size exceeds payload capacity"));
  }

  uint8_t *dest = static_cast<uint8_t *>(handle_) + sizeof(MmapHeader);
  std::memcpy(dest + cur_size, data, size);
  header->size = static_cast<uint32_t>(new_size);
}

double MmapAux::GetRatio() const {
  MmapHeader *header = Header_();
  if (!IsHeaderValid_(header)) {
    throw std::runtime_error(BuildSimpleMmapErrorMessage(
        file_path_, "GetRatio", "mmap header is invalid"));
  }

  const size_t payload_cap = PayloadCapacity_();
  if (payload_cap == 0) {
    return 0.0;
  }

  return static_cast<double>(header->size) / static_cast<double>(payload_cap);
}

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
  if (FlushViewOfFile(handle_, capacity_) == 0) {
    throw std::runtime_error(BuildMmapErrorMessage(
        file_path_, "Sync_", capacity_,
        std::system_category().message(static_cast<int>(GetLastError()))));
  }
#else
  if (msync(handle_, capacity_, MS_SYNC) != 0) {
    throw std::runtime_error(BuildMmapErrorMessage(
        file_path_, "Sync_", capacity_,
        std::system_category().message(errno)));
  }
#endif
}

} // namespace logger
