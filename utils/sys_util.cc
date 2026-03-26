#include "utils/sys_util.h"

#if defined(_WIN32)
#include <sysinfoapi.h>
#include <windows.h>
#else
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace logger {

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

void LocalTime(std::tm *tm, std::time_t *now) {
#if defined(_WIN32)
  localtime_s(tm, now);
#else
  localtime_r(now, tm);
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
