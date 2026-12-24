#pragma once
#include <compare>
#include <cstdint>
namespace ye {
class Rational {
  std::int32_t n, d;

public:
  Rational(std::int64_t num = 0, std::int64_t den = 1);
  std::int32_t num() const { return n; }
  std::int32_t den() const { return d; }
  Rational inverse() const { return {d, n}; }
  double value() const { return double(n) / d; }
  Rational operator-() const;
  Rational operator+(Rational) const;
  Rational operator-(Rational) const;
  Rational operator*(Rational) const;
  Rational operator/(Rational) const;
  bool operator==(const Rational &) const = default;
};
inline const Rational canonical{1, 7056000};
enum class Rounding { Zero, Away, Down, Up, Nearest };
struct Timestamp {
  std::int64_t ticks;
  Rational base;
  Timestamp rescale(Rational to, Rounding mode = Rounding::Nearest) const;
  Timestamp saturate(Rational to, Rounding mode = Rounding::Nearest) const;
  double seconds() const { return double(ticks) * base.value(); }
  static Timestamp fromFrame(std::int64_t index, Rational rate) {
    return {index, rate.inverse()};
  }
  std::int64_t frameIndex(Rational rate) const;
  std::strong_ordering operator<=>(Timestamp other) const;
  bool operator==(Timestamp other) const { return (*this <=> other) == 0; }
  Timestamp operator+(Timestamp other) const;
  Timestamp operator-(Timestamp other) const;
};
// Compare a+b with c without first rounding into a common time base.
std::strong_ordering compareSum(Timestamp a, Timestamp b, Timestamp c);
} // namespace ye
