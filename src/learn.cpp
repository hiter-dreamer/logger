#include "spdlog/spdlog.h"

int main() {
    spdlog::warn("注意：这是一条警告信息");
    spdlog::error("错误代码: {}", 404);
    return 0;
}