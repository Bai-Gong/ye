#include "../src/bitstream.hpp"
#include "check.hpp"
#include <algorithm>
#include <random>
#include <ye/flac.hpp>
#include <ye/mp3.hpp>
using namespace ye;
using namespace ye::detail;
int main() {
  std::mt19937_64 rng(42);
  for (int round = 0; round < 16; round++) {
    BitWriter writer;
    std::vector<std::pair<uint64_t, unsigned>> fields;
    size_t length = 0;
    for (int i = 0; i < 80; i++) {
      unsigned n = unsigned(rng() % 65);
      auto x = rng();
      fields.emplace_back(x, n);
      writer.put(x, n);
      length += n;
      CHECK(writer.position() == length);
    }
    writer.align();
    BitReader reader(writer.bytes());
    for (auto [x, n] : fields) {
      auto mask = n == 64 ? UINT64_MAX : (1ULL << n) - 1;
      CHECK(reader.read(n) == (x & mask));
    }
    reader.align(true);
    CHECK(!reader.remaining());
    rejects([&] { reader.read(1); });
  }
  BitWriter unary;
  unary.zero(960);
  unary.put(1, 1);
  CHECK(BitReader(unary.bytes()).unary(960) == 960);
  rejects([&] { BitReader(unary.bytes()).unary(959); });
  rejects([&] { unary.put(0, 65); });
  rejects([&] { BitReader(unary.bytes()).signedBits(0); });
  Audio native{44100, 2, std::vector<float>(5000, 0.f)};
  native.samples[1200] = .25f;
  native.samples[1201] = .25f;
  for (auto rate : {32u, 40u, 48u, 56u, 64u, 80u, 96u, 112u, 128u, 160u, 192u,
                    224u, 256u, 320u}) {
    auto coded = encodeMp3(native, rate);
    auto restored = decodeMp3(coded);
    CHECK(restored.frames() == native.frames());
    for (size_t j = 0; j < restored.frames(); j++)
      CHECK(restored.samples[2 * j] == restored.samples[2 * j + 1]);
  }
  auto mp3 = encodeMp3(native, 128), flac = encodeFlac(native),
       wav = encodeWave(native);
  auto checkDamage = [&](const Bytes &file, auto read) {
    for (size_t n = 0; n < file.size();
         n += std::max(size_t(1), file.size() / 60)) {
      rejects([&] { read(ByteView(file).first(n)); });
    }
    for (size_t n = 0; n < 64; n++) {
      auto damaged = file;
      damaged[rng() % file.size()] ^= uint8_t(1u << (rng() % 8));
      try {
        auto result = read(damaged);
        CHECK(result.samples.size() <= 8192);
        CHECK(std::all_of(result.samples.begin(), result.samples.end(),
                          [](float v) { return std::isfinite(v); }));
      } catch (const std::invalid_argument &) {
      }
    }
  };
  checkDamage(mp3, [](ByteView b) { return decodeMp3(b, 8192); });
  checkDamage(flac, [](ByteView b) { return decodeFlac(b, 8192); });
  checkDamage(wav, [](ByteView b) { return decodeWave(b, 8192); });
}
