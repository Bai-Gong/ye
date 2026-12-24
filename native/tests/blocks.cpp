#include "../src/h264/block.hpp"
#include "check.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <ye/png.hpp>
using namespace ye;
using namespace ye::avc;
namespace {
void legacy() {
  Bytes actual;
  for (unsigned seed = 1; seed <= 7; seed++) {
    Bytes p(32 * 32);
    for (unsigned i = 0; i < p.size(); i++)
      p[i] = uint8_t((i * seed * 13) ^ (i * seed * seed / 17));
    auto edges = [&](int n) {
      return gather(p.data() + 33, 32, n, true, true, true, n < 16);
    };
    auto append = [&](Bytes b) {
      actual.insert(actual.end(), b.begin(), b.end());
    };
    for (unsigned m = 0; m <= 8; m++)
      for (int n : {4, 8}) {
        Bytes b(size_t(n * n));
        predictSmall(b.data(), n, n, m, edges(n));
        append(b);
      }
    for (unsigned m = 0; m <= 3; m++)
      for (int n : {16, 8}) {
        Bytes b(size_t(n * n));
        predictLarge(b.data(), n, n == 8, m, edges(n));
        append(b);
      }
    Block4 c4;
    Block8 c8;
    for (unsigned i = 0; i < 64; i++) {
      c8[i] = p[i] - 127;
      if (i < 16)
        c4[i] = c8[i];
    }
    Bytes a(16, 128), b(64, 128);
    add4(a.data(), 4, c4);
    add8(b.data(), 8, c8);
    append(a);
    append(b);
  }
  if (auto file = std::getenv("YE_BLOCK_DATA")) {
    std::ifstream in(file, std::ios::binary);
    Bytes ref(std::istreambuf_iterator<char>(in), {});
    CHECK(ref.size() == actual.size());
    for (size_t i = 0; i < ref.size(); i++)
      if (ref[i] != actual[i]) {
        std::cerr << "at " << i << ": expected " << unsigned(ref[i]) << " got "
                  << unsigned(actual[i]) << "\n";
        CHECK(false);
      }
  }
  CHECK(actual.size() == 14560 && crc32(actual) == 0x3f287dde);
}
void transforms() {
  Pps p;
  Block4 coeff{};
  for (unsigned i = 0; i < 16; i++)
    coeff[i] = int(i * 3) - 17;
  auto original = hadamard4(hadamard4(coeff));
  for (unsigned i = 0; i < 16; i++)
    CHECK(original[i] == 16 * coeff[i]);
  CHECK(hadamard2(hadamard2({3, -5, 7, 8})) == Dc2{12, -20, 28, 32});
  for (int qp = 0; qp < 52; qp++) {
    CHECK(chromaQp(qp, 0) >= 0 && chromaQp(qp, 0) <= 39);
    auto mult = multiplier4(p, qp, 0);
    auto values = forward4(coeff);
    Block4 scan{}, decoded{};
    for (unsigned k = 0; k < 16; k++) {
      auto j = scan4[k];
      scan[k] = quantize(values[j], mult[j]);
    }
    dequant4(decoded, mult, scan);
    Bytes dest(16, 128);
    add4(dest.data(), 4, decoded);
    for (unsigned i = 0; i < 16; i++)
      CHECK(abs(int(dest[i]) - 128 - coeff[i]) <= (1 << (qp / 6)));
  }
  Bytes a(16);
  rejects([&] { predictSmall(a.data(), 4, 4, 0, {}); });
  predictSmall(a.data(), 4, 4, 2, {});
  CHECK(a == Bytes(16, 128));
  auto q = multiplier4(p, 51, 0);
  Block4 x{};
  x[0] = 32767;
  rejects([&] { dequant4(x, q, x); });
}
} // namespace
int main() {
  legacy();
  transforms();
}
