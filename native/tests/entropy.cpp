#include "../src/h264/cabac.hpp"
#include "check.hpp"
#include <random>
using namespace ye;
using namespace ye::avc;
namespace {
void cavlc() {
  std::mt19937 rng(159);
  constexpr int levels[] = {
      0, 0,  0,  0,   0,  0,   1,   -1,   1,    2,    -2,    -3,    4,     -5,
      8, -9, 16, -17, 32, -63, 130, -255, 2048, 4096, -8192, 32767, -32768};
  for (unsigned n : {4u, 15u, 16u}) {
    for (unsigned nc = 0; nc <= 16; nc++) {
      for (unsigned i = 0; i < 256; i++) {
        std::vector<int> block(n), other(n, -7);
        for (unsigned j = 0; j < n; j++)
          block[j] = i > j ? levels[rng() % (1 + i % std::size(levels))] : 0;
        Writer w;
        auto count = writeCavlc(w, nc, block);
        auto stop = w.position();
        w.bit(true);
        Reader r(w.bytes());
        CHECK(readCavlc(r, nc, other) == count);
        CHECK(block == other && r.position() == stop && r.bit());
      }
    }
  }
  std::vector<int> block(16);
  block[0] = 1;
  Writer w;
  writeCavlc(w, 0, block);
  CHECK(w.position() == 4 && w.bytes()[0] == 0x50);
  rejects([&] {
    Bytes b(3);
    Reader r(b);
    readCavlc(r, 0, block);
  });
  rejects([&] {
    block[1] = INT_MIN;
    writeCavlc(w, 0, block);
  });
}
void cabac() {
  Bytes seed{0xba, 0x80};
  Reader r(seed);
  Cabac c(r, Slice{});
  uint8_t state = 0;
  CHECK(c.decision(state) == 1 && state == 1 && r.position() == 10);
  CHECK(c.decision(state) == 1 && state == 3 && r.position() == 11);
  CHECK(c.bypass() == 1 && !c.terminate());
  rejects([] {
    Bytes v{255, 255};
    Reader b(v);
    Cabac d(b, Slice{});
  });
  rejects([] {
    Bytes v{0};
    Reader b(v);
    Cabac d(b, Slice{});
  });
  std::mt19937 rng(1117);
  for (unsigned i = 0; i < 1024; i++) {
    Bytes in(64);
    for (auto &x : in)
      x = uint8_t(rng());
    Reader bits(in);
    Slice s;
    s.type = Slice::Kind(i % 3);
    s.qp = int(rng() % 52);
    s.init = unsigned(rng() % 3);
    try {
      Cabac d(bits, s);
      for (unsigned j = 0; j < 12; j++) {
        constexpr unsigned sizes[] = {16, 15, 16, 4, 15, 64};
        std::vector<int> residual(sizes[j % 6]);
        auto count = d.residual(j % 6, i & 1, i & 2, residual);
        CHECK(size_t(std::count_if(residual.begin(), residual.end(),
                                   [](int x) { return x != 0; })) == count);
        if (d.terminate())
          break;
      }
    } catch (const std::invalid_argument &) {
    }
  }
}
} // namespace
int main() {
  cavlc();
  cabac();
}
