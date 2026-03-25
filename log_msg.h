#pragma once

#include "log_common.h"

namespace logger
{
    struct LogMsg
    {
        LogMsg(SourceLocation loc, LoGLevel level, StringView message);
        LogMsg(LoGLevel level, StringView message);

        LogMsg(const LogMsg &other) = default;
        LogMsg &operator=(const LogMsg &other) = default;

        SourceLocation location;
        LoGLevel level;
        StringView message;
    };

} // namespace logger
