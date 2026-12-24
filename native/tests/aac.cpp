#include "../src/bitstream.hpp"
#include "check.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <ye/aac.hpp>
using namespace ye;
namespace {
Bytes loas(AacConfig c, ByteView packet, bool repeat) {
  detail::BitWriter w;
  w.put(repeat, 1);
  if (!repeat) {
    w.put(1, 2);
    w.zero(13);
    for (auto b : c.asc())
      w.put(b, 8);
    w.zero(3);
    w.put(255, 8);
    w.zero(2);
  }
  auto n = packet.size();
  while (n >= 255) {
    w.put(255, 8);
    n -= 255;
  }
  w.put(n, 8);
  for (auto b : packet)
    w.put(b, 8);
  detail::BitWriter out;
  out.put(0x2b7, 11);
  out.put(w.bytes().size(), 13);
  out.append(w.bytes());
  return out.take();
}
void save(const char *path, ByteView data) {
  std::ofstream f(path, std::ios::binary);
  f.write(reinterpret_cast<const char *>(data.data()),
          std::streamsize(data.size()));
  CHECK(f.good());
}
} // namespace
int main(int argc, char **argv) {
  for (unsigned rate : {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
                        16000, 12000, 11025, 8000, 7350}) {
    for (uint16_t channels : {1, 2}) {
      AacConfig c{rate, channels};
      CHECK(AacConfig::parseAsc(c.asc()) == c);
      CHECK(c.esds().size() == 31);
      Audio a{rate, channels, std::vector<float>(3421u * channels)};
      a.samples[137 * channels] = .6f;
      a.samples.back() = -.4f;
      auto packet = encodeAac(a, 192);
      auto info = inspectAac(packet);
      CHECK(info.config == c && info.packets == 5);
      auto result = decodeAac(packet);
      CHECK(result.frames() == 5120);
      auto peak =
          std::max_element(result.samples.begin(), result.samples.end());
      auto tail =
          std::min_element(result.samples.begin(), result.samples.end());
      CHECK(*peak > .06f && *tail < -.03f);
      CHECK(size_t(peak - result.samples.begin()) ==
            (137 + AacEncoder::delay) * channels);
      CHECK(size_t(tail - result.samples.begin()) ==
            a.samples.size() - 1 + AacEncoder::delay * channels);
      if (rate == 48000 && channels == 2 && argc > 1)
        save(argv[1], packet);
      rejects([&] { decodeAac(packet, result.samples.size() - 1); });
      packet.pop_back();
      rejects([&] { decodeAac(packet); });
    }
  }
  AacConfig c{44100, 2};
  CHECK(c.asc() == Bytes{0x12, 0x10});
  AacEncoder encoder(c);
  auto raw = encoder.encode(std::vector<float>(2048));
  auto stream = loas(c, raw, false);
  auto next = loas(c, raw, true);
  rejects([&] { decodeAac(next); });
  stream.insert(stream.end(), next.begin(), next.end());
  CHECK(decodeAac(stream).samples == std::vector<float>(4096));
  AacDecoder d(c);
  rejects([&] { d.decode(Bytes{0xff}); });
  CHECK(d.decode(raw).samples == std::vector<float>(2048));
  auto block = c.adts(raw);
  block.insert(block.begin(), {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0});
  CHECK(inspectAac(block).packets == 1);
  rejects([&] { AacConfig::parseAsc(Bytes{0x12, 0x14}); });
  rejects([&] { AacConfig::parseAsc(Bytes{0x12}); });
  rejects([&] { AacConfig::parseAsc(Bytes{0x02, 0x10}); });
  rejects([&] { decodeAac(Bytes{0xff, 0xf1, 0x50, 0x80, 0, 0, 0}); });
  rejects([&] { encodeAac({48000, 1, {NAN}}); });
  rejects([&] { encodeAac({48000, 3, {0, 0, 0}}); });
  rejects([&] { encodeAac({48001, 1, {1}}); });
  for (size_t i = 0; i < raw.size(); i += 5) {
    auto bad = raw;
    bad[i] ^= 0xff;
    try {
      auto partial = d.decode(bad);
      for (float f : partial.samples)
        CHECK(std::isfinite(f));
    } catch (const std::invalid_argument &) {
    }
  }
}
