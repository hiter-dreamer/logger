#include "utils/sys_utils.h"

#include <stdexcept>

#if defined(_WIN32)
#include <sysinfoapi.h>
#include <windows.h>
#else
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace logger {

namespace {

void ValidateLocalTimeArgs(std::tm* tm, const std::time_t* now) {
  if (tm == nullptr || now == nullptr) {
    throw std::invalid_argument("LocalTime received null argument");
  }
}

} // namespace

size_t GetProcessId() {
#if defined(_WIN32)
  return static_cast<size_t>(::GetCurrentProcessId());
#else
  return static_cast<size_t>(::getpid());
#endif
}

size_t GetThreadId() {
#if defined(_WIN32)
  return static_cast<size_t>(::GetCurrentThreadId());
#else
  return static_cast<size_t>(::syscall(SYS_gettid));
#endif
}

void LocalTime(std::tm* tm, const std::time_t* now) {
  ValidateLocalTimeArgs(tm, now);
#if defined(_WIN32)
  const errno_t result = localtime_s(tm, now);
  if (result != 0) {
    throw std::runtime_error("LocalTime localtime_s failed");
  }
#else
  if (localtime_r(now, tm) == nullptr) {
    throw std::runtime_error("LocalTime localtime_r failed");
  }
#endif
}

size_t GetPageSize() {
#if defined(_WIN32)
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return static_cast<size_t>(info.dwPageSize);
#else
  return static_cast<size_t>(::getpagesize());
#endif
}

} // namespace logger
