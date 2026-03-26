#include "mmap/mmap_aux.h"

#include "defer.h"
#include "utils/file_util.h"
#include "utils/sys_util.h"
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>

namespace logger {
static constexpr size_t kDefaultCapacity = 512 * 1024; // 512KB,避免反复扩容

MmapAux::MmapAux(fpath file_path)
    : file_path_(std::move(file_path)), handle_(nullptr), capacity_(0) {
  size_t file_size = fs::GetFileSize(file_path_);
  size_t dst_size = std::max(file_size, kDefaultCapacity);
  Reserve_(dst_size);
  Init_();
}

static size_t GetValidCapacity_(size_t size) {
  // Align the size to the page size.
  size_t page_size = GetPageSize();
  return (size + page_size - 1) / page_size * page_size;
}

void MmapAux::Reserve_(size_t new_size) {
  if (new_size <= capacity_) {
    return;
  }
  new_size = GetValidCapacity_(new_size);
  Unmap_();
  TryMap_(new_size);
  capacity_ = new_size;
}
void MmapAux::Unmap_() {
  if (handle_) {
    munmap(handle_, capacity_);
  }
  handle_ = nullptr;
}
bool MmapAux::TryMap_(size_t capacity) {
  int fd = open(file_path_.string().c_str(), O_RDWR | O_CREAT, S_IRWXU);
  LOG_DEFER {
    if (fd != -1) {
      close(fd);
    }
  });  //宏语法糖，自己补全后半边括号
  if (fd == -1) {
    return false;
  } else {
    ftruncate(fd, capacity);
  }
  handle_ = mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  return handle_ != MAP_FAILED;
}
} // namespace logger
