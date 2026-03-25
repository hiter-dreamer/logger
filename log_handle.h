#pragma once

#include <atomic>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>

#include <vector>

#include "log_common.h"
#include "log_msg.h"

namespace logger
{
    class LogSink;
    using LogSinkPtr = std::shared_ptr<LogSink>;
    using LogSinkPtrList = std::initializer_list<LogSinkPtr>;

    class LogHandle
    {
    public:
        //两种构造方式，单sink与多sink
        explicit LogHandle(LogSinkPtr sink);

        explicit LogHandle(LogSinkPtrList sinks);

        ~LogHandle() = default;

        LogHandle(const LogHandle &) = delete;

        LogHandle &operator=(const LogHandle &) = delete;
        //level
        void SetLevel(LoGgLevel level);

        LoGgLevel GetLevel() const;

        void Log(LoGgLevel level,SourceLocation loc,StringView message);

        protected:
            bool ShouldLog_(LoGgLevel level) const noexcept {return level>=level_ && !sinks_.empty();}

            void Log_(const LogMsg& log_msg);

        
        private:
            std::atomic<LoGgLevel> level_;
            std::vector<LogSinkPtr> sinks_;

    };
} // namespace logger
