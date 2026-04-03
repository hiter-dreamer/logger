#include <exception>
#include <iostream>
#include <string>

#include "proto/effective_msg.pb.h"

namespace {

void PrintField(const char* const name, const std::string& value) {
  std::cout << name << ": " << value << '\n';
}

void PrintField(const char* const name, const int value) {
  std::cout << name << ": " << value << '\n';
}

void PrintField(const char* const name, const long long value) {
  std::cout << name << ": " << value << '\n';
}

bool IsRoundTripEqual(const EffectiveMsg& lhs, const EffectiveMsg& rhs) {
  return lhs.level() == rhs.level() &&
         lhs.timestamp() == rhs.timestamp() &&
         lhs.pid() == rhs.pid() &&
         lhs.tid() == rhs.tid() &&
         lhs.line() == rhs.line() &&
         lhs.file_name() == rhs.file_name() &&
         lhs.func_name() == rhs.func_name() &&
         lhs.log_info() == rhs.log_info();
}

}  // namespace

int main() {
  try {
    // 模拟一条完整日志消息，后续序列化成 protobuf 二进制。
    EffectiveMsg message;
    message.set_level(1);
    message.set_timestamp(1743687015000LL);
    message.set_pid(1024);
    message.set_tid(7);
    message.set_line(128);
    message.set_file_name("order_service.cc");
    message.set_func_name("CreateOrder");
    message.set_log_info("create order success, order_id=202604030001");

    std::string serialized;
    // SerializeToString 将 protobuf 对象编码成可传输的二进制字符串。
    if (!message.SerializeToString(&serialized)) {
      throw std::runtime_error("failed to serialize EffectiveMsg");
    }

    EffectiveMsg parsed_message;
    // ParseFromString 将二进制字符串反序列化回 protobuf 对象。
    if (!parsed_message.ParseFromString(serialized)) {
      throw std::runtime_error("failed to parse EffectiveMsg");
    }

    PrintField("serialized_size", static_cast<int>(serialized.size()));
    PrintField("level", parsed_message.level());
    PrintField("timestamp",
               static_cast<long long>(parsed_message.timestamp()));
    PrintField("pid", parsed_message.pid());
    PrintField("tid", parsed_message.tid());
    PrintField("line", parsed_message.line());
    PrintField("file_name", parsed_message.file_name());
    PrintField("func_name", parsed_message.func_name());
    PrintField("log_info", parsed_message.log_info());
    PrintField("round_trip_ok",
               IsRoundTripEqual(message, parsed_message) ? "true" : "false");
    return IsRoundTripEqual(message, parsed_message) ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
