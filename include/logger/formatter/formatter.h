#pragma once

#include "logger/log_common.h"
#include "logger/log_msg.h"

namespace logger
{
    class Formatter
    {
    public:
        virtual ~Formatter() = default;

        // 必须完整覆盖 dest，调用方不应依赖旧内容残留。
        virtual void Format(const LogMsg &msg, MemoryBuf *dest) = 0;
    };
} // namespace logger
