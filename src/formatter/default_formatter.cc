#include "formatter/default_formatter.h"

#include <stdexcept>

#include "utils/sys_utils.h"

namespace logger
{
    void DefaultFormatter::Format(const LogMsg& msg,MemoryBuf* dest) {
        if (dest == nullptr) {
            throw std::invalid_argument("DefaultFormatter::Format dest is null");
        }
        dest->clear();
        // [2021-01-01 12:00:00.000] [INFO] [file.cc:123] [pid:tid] message
        constexpr char kLogLevelStr[] = "TDIWEFO";
        std::time_t now=std::chrono::system_clock::to_time_t(msg.timestamp);
        std::tm tm;
        LocalTime(&tm,&now);
        char time_buf[32]={0};
        size_t len=std::strftime(time_buf,sizeof(time_buf),"%Y-%m-%d %H:%M:%S",&tm);
        dest->append("[",1);
        dest->append(time_buf,len);
        dest->append("] [",3);
        dest->append(1,kLogLevelStr[static_cast<int>(msg.level)]);
        dest->append("] [",3);
        dest->append(msg.location.file_name.data(),msg.location.file_name.size());
        dest->append(":",1);
        dest->append(std::to_string(msg.location.line));
        dest->append("] [",3);
        dest->append(std::to_string(GetProcessId()));
        dest->append(":",1);
        dest->append(std::to_string(GetThreadId()));
        dest->append("] ",2);
        dest->append(msg.message.data(),msg.message.size());
    }
} // namespace logger
