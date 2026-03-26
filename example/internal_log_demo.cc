#include "logger/internal_log.h"

#include <string>

int main() {
  LOG_INFO("service={} started, port={}", "logger", 8080);

  std::string user = "alen";
  int retries = 2;
  LOG_DEBUG("user={}, retries={}", user, retries);

  const char *err = "connection refused";
  LOG_ERROR("request failed: {}", err);

  return 0;
}
