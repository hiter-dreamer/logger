#pragma once

#include "log_common.h"

namespace logger
{
    struct LogMsg
    {
        LogMsg(SourceLocation loc, LoGgLevel level, StringView message);
        LogMsg(LoGgLevel level, StringView message);

        LogMsg(const LogMsg &other) = default;
        LogMsg &operator=(const LogMsg &other) = default;

        SourceLocation location;
        LoGgLevel level;
        StringView message;
    };

} // namespace logger
