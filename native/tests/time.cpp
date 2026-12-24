#include "check.hpp"
#include <initializer_list>
#include <ye/time.hpp>
using namespace ye;
int main() {
  CHECK(Rational(-6, -9) == Rational(2, 3));
  CHECK(Rational(INT64_MIN, INT64_MIN) == Rational(1));
  rejects<std::domain_error>([] { Rational(1, 0); });
  rejects<std::overflow_error>([] { Rational(INT32_MIN, -1); });
  CHECK(Rational(1, 2) + Rational(1, 3) == Rational(5, 6));
  CHECK(Rational(4, 3) / Rational(-2) == Rational(-2, 3));
  CHECK(Timestamp{1, {1, 48000}}.rescale(canonical).ticks == 147);
  CHECK(Timestamp{1, {1, 44100}}.rescale(canonical).ticks == 160);
  CHECK(Timestamp{1, {1, 2}} + Timestamp{1, {1, 3}} == Timestamp{5, {1, 6}});
  CHECK(Timestamp{1, {1, 3}} < Timestamp{1, {1, 2}});
  CHECK(Timestamp{INT64_MAX, {1, 2}} > Timestamp{INT64_MAX - 1, {1, 2}});
  for (auto rate :
       {Rational{30000, 1001}, Rational{24}, Rational{60000, 1001}}) {
    for (int i = -10000; i < 10000; ++i)
      CHECK(Timestamp::fromFrame(i, rate).rescale(canonical).frameIndex(rate) ==
            i);
  }
  CHECK(compareSum({1, {1001, 30000}}, {-33366, {1, 1000000}},
                   {1, {1, 1234567891}}) > 0);
  CHECK(compareSum({INT64_MAX, {INT32_MAX - 1, INT32_MAX}},
                   {INT64_MIN, {INT32_MAX - 1, INT32_MAX}},
                   {-1, {INT32_MAX - 1, INT32_MAX}}) == 0);
  CHECK(compareSum({INT64_MIN, {INT32_MAX, 1}}, {INT64_MAX, {1, INT32_MAX}},
                   {0, {1, 3}}) < 0);
  Timestamp t{-3, {1, 2}};
  CHECK(t.rescale(1).ticks == -2);
  CHECK(t.rescale(1, Rounding::Zero).ticks == -1);
  CHECK(t.rescale(1, Rounding::Away).ticks == -2);
  CHECK(t.rescale(1, Rounding::Up).ticks == -1);
  CHECK(t.rescale(1, Rounding::Down).ticks == -2);
  CHECK(Timestamp{INT64_MIN, 2}.saturate(1).ticks == INT64_MIN);
  rejects<std::overflow_error>([] { Timestamp{INT64_MAX, 2}.rescale(1); });
  rejects<std::overflow_error>(
      [] { (void)(Timestamp{INT64_MAX, 1} + Timestamp{1, 1}); });
}
