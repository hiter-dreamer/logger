#include <memory>

#include "logger/log_common.h"
#include "logger/log_handle.h"
#include "logger/sinks/console_sink.h"

int main() {
    auto console_sink = std::make_shared<logger::ConsoleSink>();
    logger::LogHandle logger_handle(console_sink);

    logger_handle.SetLevel(logger::LogLevel::kInfo);

    logger_handle.Log(
        logger::SourceLocation{__FILE__, __LINE__, __func__},
        logger::LogLevel::kInfo,
        "logger demo started");

    logger_handle.Log(
        logger::SourceLocation{__FILE__, __LINE__, __func__},
        logger::LogLevel::kDebug,
        "this debug log is filtered out at info level");

    return 0;
}
