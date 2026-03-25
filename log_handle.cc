#include "log_handle.h"

#include "sinks/sink.h"

namespace logger
{
    LogHandle::LogHandle(LogSinkPtr sink) : level_(LoGLevel::kInfo) {
        if (sink) {
            sinks_.push_back(std::move(sink));
        }
    }
    LogHandle::LogHandle(LogSinkPtrList sinks) : level_(LoGLevel::kInfo) {
        sinks_.reserve(sinks.size());
        for (const auto& sink : sinks) {
            if (sink) {
                sinks_.push_back(sink);
            }
        }
    }

    void LogHandle::SetLevel(LoGLevel level) {
        level_ = level;
    }

    LoGLevel LogHandle::GetLevel() const {
        return level_;
    }

    void LogHandle::Log_(const LogMsg& log_msg) {
        for (const auto& sink : sinks_) {
            if (sink) {
                sink->Log(log_msg);
            }
        }
    }

    void LogHandle::Log(SourceLocation loc, LoGLevel level, StringView message) {
        if (!ShouldLog_(level)) {
            return;
        }

        LogMsg msg(loc, level, message);
        Log_(msg);
    }
} // namespace logger
