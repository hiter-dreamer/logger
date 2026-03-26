#pragma once

#include <type_traits>
#include <utility>

namespace logger {
template <typename F> class ScopeExit {
public:
  explicit ScopeExit(F &&f) noexcept(std::is_nothrow_move_constructible_v<F>)
      : func_(std::forward<F>(f)), active_(true) {}
  ScopeExit(ScopeExit &&other) noexcept(std::is_nothrow_constructible_v<F>)
      : func_(std::move(other.func_)), active_(other.active_) {
    other.active_ = false;
  }
  ScopeExit(const ScopeExit &) = delete;
  ScopeExit &operator=(const ScopeExit &) = delete;
  ScopeExit &&operator=(ScopeExit &&) = delete;

  ~ScopeExit() noexcept {
    if (active_) {
      func_();
    }
  }

  void Release() noexcept { active_ = false; }

private:
  F func_;
  bool active_;
};

template <typename F> auto MakeScopeExit(F &&f) {
  return ScopeExit<std::decay_t<F>>(std::forward<F>(f));
}
} // namespace logger

#define LOGGER_CONCAT_IMPL(a, b) a##b
#define LOGGER_CONCAT(a, b) LOGGER_CONCAT_IMPL(a, b)
#define LOG_DEFER                                                              \
  auto LOGGER_CONCAT(logger_defer_, __LINE__) = ::logger::MakeScopeExit([&]()
