#include "check.hpp"
#include <cstdlib>
#include <fstream>
#include <string>
#include <ye/png.hpp>
using namespace ye;
int main() {
  const Bytes digits = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  CHECK(crc32(digits) == 0xcbf43926 && adler32(digits) == 0x091e01de);
  CHECK(crc32({}) == 0 && adler32({}) == 1);
  rejects([] { encodePng(0, 1, {}); });
  rejects([] { encodePng(1, 0, {}); });
  rejects([] { encodePng(0x80000000, 0x80000000, {}); });
  rejects([&] { encodePng(1, 2, digits); });
  // Checksums of complete PNGs from ye-png 0.1, all profile/filter
  // combinations.
  constexpr std::uint32_t expected[4][6] = {
      {0x50eaa5cd, 0xe509599a, 0x50eaa5cd, 0x57082757, 0x1051b99b, 0x57082757},
      {0x731bfbdd, 0x537e5314, 0xb3b991b4, 0xcdcfdebe, 0x98e89233, 0x5bc2a4ce},
      {0xa0ddae7d, 0xbbf1619b, 0xbbf1619b, 0x83a2c12c, 0xa0b04f1d, 0xa0b04f1d},
      {0x9cbf3754, 0xeb1a00f2, 0x08c50101, 0xbdd80cd9, 0x4147e8a4, 0xfa291c55}};
  const char *dir = std::getenv("YE_PNG_VERIFY_DIR");
  for (int k = 0; k < 4; k++) {
    constexpr unsigned widths[] = {1, 257, 1920, 257},
                       heights[] = {1, 257, 1080, 193};
    unsigned w = widths[k], h = heights[k], seed = 17;
    Bytes input(w * h * 4);
    for (unsigned i = 0; i < input.size(); i++) {
      seed = seed * 1664525u + 1013904223u;
      constexpr unsigned color[] = {78, 100, 55, 250};
      const unsigned grad[] = {i, i / (w * 4), 197, 255};
      input[i] = std::uint8_t(k == 0            ? color[i]
                              : k == 1          ? seed >> 24
                              : k == 2          ? grad[i % 4]
                              : i % 7919 < 4000 ? 0
                              : i % 7919 < 4100 ? 255
                                                : i % 251);
    }
    for (int p = 0; p < 2; p++)
      for (int s = 0; s < 3; s++) {
        if (k == 2 && !dir && !(p == 1 && s == 2))
          continue;
        auto png = encodePng(w, h, input, Deflate(p), PngFilter(s));
        CHECK(crc32(png) == expected[k][p * 3 + s]);
        if (dir) {
          std::ofstream out(std::string(dir) + "/new-" + std::to_string(k) +
                                std::to_string(p) + std::to_string(s) + ".png",
                            std::ios::binary);
          CHECK(out.write(reinterpret_cast<const char *>(png.data()),
                          std::streamsize(png.size())));
        }
      }
  }
}
