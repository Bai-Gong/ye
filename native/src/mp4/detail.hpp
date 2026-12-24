#pragma once
#include "../bitstream.hpp"
#include <limits>
#include <ye/mp4.hpp>
namespace ye::mp4 {
using detail::expect;
inline int64_t asTime(uint64_t value) {
  expect(value <= INT64_MAX, "MP4 timestamp overflow");
  return int64_t(value);
}
inline int64_t add(int64_t a, int64_t b) {
  expect(b > 0 ? a <= INT64_MAX - b : a >= INT64_MIN - b,
         "MP4 time or offset overflow");
  return a + b;
}
inline int64_t rescale(int64_t value, uint32_t from, uint32_t to) {
  return Timestamp{value, {1, from}}.rescale({1, to}).ticks;
}
inline uint32_t narrow(size_t n) {
  expect(n <= UINT32_MAX, "MP4 field too large");
  return uint32_t(n);
}
} // namespace ye::mp4
