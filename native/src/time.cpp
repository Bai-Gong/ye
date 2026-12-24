#include <limits>
#include <numeric>
#include <stdexcept>
#include <ye/time.hpp>
#ifdef __SIZEOF_INT128__
using Wide = __int128;
#else
#include <boost/multiprecision/cpp_int.hpp>
using Wide = boost::multiprecision::int128_t;
#endif
namespace ye {
using I = std::int64_t;
namespace {
template <class T> T narrow(Wide value) {
  if (value < std::numeric_limits<T>::min() ||
      value > std::numeric_limits<T>::max())
    throw std::overflow_error("time out of range");
  return static_cast<T>(value);
}
I divide(Wide n, Wide d, Rounding mode) {
  if (!d)
    throw std::domain_error("zero time base");
  if (d < 0) {
    n = -n;
    d = -d;
  }
  Wide q = n / d, r = n % d;
  if (r && (mode == Rounding::Away || (mode == Rounding::Up && r > 0) ||
            (mode == Rounding::Down && r < 0) ||
            (mode == Rounding::Nearest && 2 * (r < 0 ? -r : r) >= d)))
    q += r > 0 ? 1 : -1;
  return narrow<I>(q);
}
Timestamp sum(Timestamp a, Timestamp b, int sign) {
  if (!b.base.num())
    return {a.base.num() ? a.ticks : 0, a.base};
  if (!a.base.num())
    return {narrow<I>(Wide(sign) * b.ticks), b.base};
  const Rational base{std::gcd(I(a.base.num()), I(b.base.num())),
                      std::lcm(I(a.base.den()), I(b.base.den()))};
  const auto scaled = [base](Timestamp t) {
    return Wide(t.ticks) * (t.base.num() / I(base.num())) *
           (base.den() / t.base.den());
  };
  return {narrow<I>(scaled(a) + sign * scaled(b)), base};
}
} // namespace
Rational::Rational(I num, I den) {
  if (!den)
    throw std::domain_error("zero denominator");
  // Unsigned magnitudes also represent INT64_MIN.
  auto mag = [](I v) {
    return v < 0 ? 0 - std::uint64_t(v) : std::uint64_t(v);
  };
  auto g = std::gcd(mag(num), mag(den));
  n = narrow<std::int32_t>((den < 0 ? -Wide(num) : Wide(num)) / g);
  d = narrow<std::int32_t>(Wide(mag(den) / g));
}
Rational Rational::operator-() const { return {-I(n), d}; }
Rational Rational::operator+(Rational o) const {
  return {I(n) * o.d + I(o.n) * d, I(d) * o.d};
}
Rational Rational::operator-(Rational o) const {
  return {I(n) * o.d - I(o.n) * d, I(d) * o.d};
}
Rational Rational::operator*(Rational o) const {
  return {I(n) * o.n, I(d) * o.d};
}
Rational Rational::operator/(Rational o) const {
  return {I(n) * o.d, I(d) * o.n};
}
Timestamp Timestamp::rescale(Rational to, Rounding mode) const {
  return {divide(Wide(ticks) * base.num() * to.den(),
                 Wide(base.den()) * to.num(), mode),
          to};
}
Timestamp Timestamp::saturate(Rational to, Rounding mode) const {
  try {
    return rescale(to, mode);
  } catch (const std::overflow_error &) {
    bool negative = (ticks < 0) ^ (base.num() < 0) ^ (to.num() < 0);
    return {negative ? INT64_MIN : INT64_MAX, to};
  }
}
I Timestamp::frameIndex(Rational rate) const {
  if (!rate.num())
    throw std::domain_error("zero frame rate");
  return divide(Wide(ticks) * base.num() * rate.num(),
                Wide(base.den()) * rate.den(), Rounding::Nearest);
}
std::strong_ordering Timestamp::operator<=>(Timestamp o) const {
  Wide a = Wide(ticks) * base.num() * o.base.den(),
       b = Wide(o.ticks) * o.base.num() * base.den();
  if (a < b)
    return std::strong_ordering::less;
  if (a > b)
    return std::strong_ordering::greater;
  return std::strong_ordering::equal;
}
Timestamp Timestamp::operator+(Timestamp other) const {
  return sum(*this, other, 1);
}
Timestamp Timestamp::operator-(Timestamp other) const {
  return sum(*this, other, -1);
}
std::strong_ordering compareSum(Timestamp a, Timestamp b, Timestamp c) {
  // Reduce each term to whole seconds and a bounded remainder. The
  // residual denominator needs at most 93 bits even for unrelated clocks.
  Wide whole = 0, frac = 0;
  Wide den = Wide(a.base.den()) * b.base.den() * c.base.den();
  auto add = [&](Timestamp t, int sign) {
    Wide n = Wide(t.ticks) * t.base.num() * sign, d = t.base.den();
    whole += n / d;
    frac += (n % d) * (den / d);
  };
  add(a, 1);
  add(b, 1);
  add(c, -1);
  if (whole > 2)
    return std::strong_ordering::greater;
  if (whole < -2)
    return std::strong_ordering::less;
  auto v = whole * den + frac;
  return v < 0   ? std::strong_ordering::less
         : v > 0 ? std::strong_ordering::greater
                 : std::strong_ordering::equal;
}
} // namespace ye
