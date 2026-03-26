#pragma once

#include <cstdint>
#include <ctime>
#include <string>

namespace logger {

size_t GetProcessId();

size_t GetThreadId();

void LocalTime(std::tm *tm, std::time_t *now);

size_t GetPageSize();
} // namespace logger
