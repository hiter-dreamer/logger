#include "utils/sys_utils.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace logger
{
    size_t GetProcessId() {
#ifdef _WIN32
        return static_cast<size_t>(::GetCurrentProcessId());
#else
        return 0;
#endif
    }

    size_t GetThreadId() {
#ifdef _WIN32
        return static_cast<size_t>(::GetCurrentThreadId());
#else
        return 0;
#endif
    }

    void LocalTime(std::tm* tm, std::time_t* now) {
#ifdef _WIN32
        localtime_s(tm, now);
#else
        localtime_r(now, tm);
#endif
    }
} // namespace logger
