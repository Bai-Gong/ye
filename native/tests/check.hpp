#pragma once
#include <stdexcept>
#define CHECK(...)                                                             \
  do {                                                                         \
    if (!(__VA_ARGS__))                                                        \
      throw std::logic_error(#__VA_ARGS__);                                    \
  } while (false)
template <class E = std::exception, class F> void rejects(F f) {
  try {
    f();
  } catch (const E &) {
    return;
  }
  throw std::logic_error("expected rejection");
}
