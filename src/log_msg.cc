#include "logger/log_msg.h"

namespace logger {
LogMsg::LogMsg(SourceLocation loc, LoGLevel lvl, StringView msg)
    : location(std::move(loc)), level(lvl), message(std::move(msg)) {}

LogMsg::LogMsg(LoGLevel lvl, StringView msg)
    : location{}, level(lvl), message(std::move(msg)) {}
} // namespace logger
