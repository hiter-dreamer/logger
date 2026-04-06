#pragma once

#include <cstdint>
#include <ctime>

namespace logger {

size_t GetProcessId();

size_t GetThreadId();

void LocalTime(std::tm* tm, const std::time_t* now);

size_t GetPageSize();

} // namespace logger
