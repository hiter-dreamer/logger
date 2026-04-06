#pragma once

#include <ratio>
#include <stdio.h>

namespace logger {
template <typename _Rep, typename _Capacity = std::ratio<1>> class space;

template <typename _ToSpace, typename _Rep, typename _Capacity>
constexpr _ToSpace space_cast(const space<_Rep, _Capacity>& __d) {
  const auto __r =
      __d.count() *
      std::ratio_divide<_Capacity, typename _ToSpace::period>::num /
      std::ratio_divide<_Capacity, typename _ToSpace::period>::den;
  return _ToSpace(__r);
}

template <typename _Rep, typename _Capacity> class space {
 public:
  // 外部调用的接口
  using rep = _Rep;
  using period = _Capacity;

  constexpr space() : _rep() {}

  template <typename _Rep2>
  explicit constexpr space(const _Rep2& __r) : _rep(__r) {}

  template <typename _Rep2, typename _Capacity2>
  constexpr space(const space<_Rep2, _Capacity2>& __d)
      : _rep(space_cast<space>(__d).count()) {}

  constexpr _Rep count() const { return _rep; }

  constexpr space operator+() const { return *this; }

  constexpr space operator-() const { return space(-count()); }

  space& operator++() {
    ++_rep;
    return *this;
  }

  space operator++(int) {
    space __tmp(*this);
    ++_rep;
    return __tmp;
  }

  space& operator--() {
    --_rep;
    return *this;
  }

  space operator--(int) {
    space __tmp(*this);
    --_rep;
    return __tmp;
  }

  space& operator+=(const space& __d) {
    _rep += __d.count();
    return *this;
  }

  space& operator-=(const space& __d) {
    _rep -= __d.count();
    return *this;
  }

  space& operator*=(const space& __d) {
    _rep *= __d.count();
    return *this;
  }

  space& operator/=(const space& __d) {
    _rep /= __d.count();
    return *this;
  }

  space& operator%=(const space& __d) {
    _rep %= __d.count();
    return *this;
  }

 private:
  _Rep _rep;
};

template <typename _Rep, typename _Capacity>
constexpr space<_Rep, _Capacity> operator+(const space<_Rep, _Capacity>& __x,
                                           const space<_Rep, _Capacity>& __y) {
  return space(__x.count() + __y.count());
}

template <typename _Rep, typename _Capacity>
constexpr space<_Rep, _Capacity> operator-(const space<_Rep, _Capacity>& __x,
                                           const space<_Rep, _Capacity>& __y) {
  return space(__x.count() - __y.count());
}

using bytes = space<size_t>;
using kilobytes = space<size_t, std::ratio<1024L, 1>>;
using megabytes = space<size_t, std::ratio<1024L * 1024, 1>>;
using gigabytes = space<size_t, std::ratio<1024L * 1024 * 1024, 1>>;
using terabytes = space<size_t, std::ratio<1024L * 1024 * 1024 * 1024, 1>>;

} // namespace logger
