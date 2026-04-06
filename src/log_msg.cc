#include "logger/log_msg.h"

namespace logger {
LogMsg::LogMsg(SourceLocation loc, LogLevel lvl, StringView msg,
               Timestamp msg_timestamp)
    : timestamp(msg_timestamp),
      level(lvl),
      location(std::move(loc)),
      message(msg) {}

LogMsg::LogMsg(LogLevel lvl, StringView msg, Timestamp msg_timestamp)
    : timestamp(msg_timestamp),
      level(lvl),
      location{},
      message(msg) {}
} // namespace logger
