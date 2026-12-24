#include "common.hpp"
#include <cstring>
namespace ye::mp3 {
Header header(ByteView data) {
  BitReader r(data);
  expect(r.get(11) == 2047, "invalid MP3 sync");
  unsigned version = r.get(2);
  expect(version != 1 && r.get(2) == 1, "expected MPEG Layer III");
  unsigned crc = r.get(1) ? 0 : 2, br = r.get(4), index = r.get(2),
           padding = r.get(1);
  r.skip(1);
  unsigned mode = r.get(2), ext = r.get(2);
  r.skip(4);
  auto rate = SAMPLE_RATE[index] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
  auto kbps = (version == 3 ? BITRATE_V1_L3 : BITRATE_V2_L3)[br];
  expect(rate && kbps, "unsupported free-format or invalid MP3 header");
  unsigned size = kbps * (version == 3 ? 144000 : 72000) / rate + padding;
  Header h{version, index, rate, mode == 3 ? 1u : 2u, mode, ext, size, crc};
  expect(h.bytes >= 4 + crc + h.side() && h.bytes <= data.size(),
         "truncated MP3 frame");
  return h;
}
namespace {
bool tag(ByteView chunk, const char *value) {
  auto len = std::strlen(value);
  return chunk.size() >= len && std::memcmp(chunk.data(), value, len) == 0;
}
ByteView audio(ByteView bytes) {
  while (tag(bytes, "ID3")) {
    expect(bytes.size() >= 10 && bytes[3] >= 2 && bytes[3] <= 4,
           "invalid ID3 tag");
    size_t size = 0;
    for (auto n : bytes.subspan(6, 4)) {
      expect(n <= 127, "invalid ID3 size");
      size = size * 128 + n;
    }
    size += bytes[3] == 4 && (bytes[5] & 16) ? 20 : 10;
    expect(size <= bytes.size(), "truncated ID3 tag");
    bytes = bytes.subspan(size);
  }
  if (bytes.size() >= 128 && tag(bytes.last(128), "TAG"))
    bytes = bytes.first(bytes.size() - 128);
  if (bytes.size() >= 32 && tag(bytes.last(32), "APETAGEX")) {
    auto footer = bytes.last(32);
    size_t size = 0;
    for (int j = 15; j >= 12; j--)
      size = (size << 8) + footer[size_t(j)];
    expect(size >= 32 && size <= bytes.size(), "invalid APE header");
    bytes = bytes.first(bytes.size() - size);
    if (bytes.size() >= 32 && tag(bytes.last(32), "APETAGEX"))
      bytes = bytes.first(bytes.size() - 32);
  }
  return bytes;
}
bool xing(ByteView block, unsigned &count, Mp3Info &info) {
  if (!tag(block, "Xing") && !tag(block, "Info"))
    return false;
  BitReader r(block);
  r.skip(32);
  auto flags = r.get(32);
  if (flags & 1)
    count = r.get(32);
  if (flags & 2)
    r.skip(32);
  if (flags & 4)
    r.skip(800);
  if (flags & 8)
    r.skip(32);
  auto id = block.subspan(r.position() / 8);
  if (tag(id, "LAME") || tag(id, "Lavc") || tag(id, "Lavf")) {
    r.skip(168);
    auto drop = r.get(12), tail = r.get(12);
    if (drop || tail) {
      info.delay = drop + 529;
      info.padding = tail > 529 ? tail - 529 : 0;
    }
  }
  return true;
}
} // namespace
Stream scan(ByteView data) {
  auto body = audio(data), bytes = body;
  Mp3Info info{};
  unsigned count = 0;
  while (!bytes.empty()) {
    if (!bytes.front() &&
        std::all_of(bytes.begin(), bytes.end(), [](auto v) { return !v; }))
      break;
    auto h = header(bytes);
    auto frame = bytes.first(h.bytes);
    bytes = bytes.subspan(h.bytes);
    if (!info.rate) {
      info.rate = h.rate;
      info.channels = uint16_t(h.channels);
      if (xing(frame.subspan(4 + h.side()), count, info) ||
          (h.crc && xing(frame.subspan(6 + h.side()), count, info))) {
        body = bytes;
        continue;
      }
    }
    expect(h.rate == info.rate && h.channels == info.channels,
           "MP3 layout changed");
    expect(info.packets < UINT32_MAX, "too many MP3 packets");
    ++info.packets;
    info.frames += h.samples();
  }
  expect(info.packets && (!count || count == info.packets),
         "inconsistent MP3 frame count");
  expect(info.frames > info.delay + info.padding,
         "invalid gapless sample range");
  info.frames -= info.delay + info.padding;
  return {body.first(body.size() - bytes.size()), info};
}
Matrices::Matrices() {
  for (int i = 0; i < 64; i++)
    for (int k = 0; k < 32; k++) {
      analysis[k][i] = std::cos(pi / 64 * (2 * k + 1) * (i - 16));
      synthesis[i][k] = std::cos(pi / 64 * (2 * k + 1) * (i + 16));
    }
  for (unsigned n = 0; n < 36; n++)
    for (unsigned k = 0; k < 18; k++) {
      auto c = std::cos(pi / 72 * (2 * n + 19) * (2 * k + 1));
      auto full = std::sin(pi / 36 * (n + .5));
      block[0][n][k] = c * full;
      block[1][n][k] = c * (n < 18   ? full
                            : n < 24 ? 1
                            : n < 30 ? std::sin(pi / 12 * (n - 17.5))
                                     : 0);
      block[3][n][k] = c * (n < 6    ? 0
                            : n < 12 ? std::sin(pi / 12 * (n - 5.5))
                            : n < 18 ? 1
                                     : full);
    }
  for (unsigned n = 0; n < 12; n++)
    for (unsigned k = 0; k < 6; k++)
      shortBlock[n][k] = std::cos(pi / 24 * (2 * n + 7) * (2 * k + 1)) *
                         std::sin(pi / 12 * (n + .5));
  constexpr double ci[] = {-.6,   -.535, -.33,   -.185,
                           -.095, -.041, -.0142, -.0037};
  for (unsigned j = 0; j < 8; j++) {
    cosine[j] = 1 / std::sqrt(1 + ci[j] * ci[j]);
    sine[j] = ci[j] * cosine[j];
  }
}
const Matrices &matrices() {
  static const Matrices m;
  return m;
}
void alias(Lines &v, unsigned bands, bool inverse) {
  auto &m = matrices();
  for (unsigned i = 1; i < bands; i++)
    for (unsigned k = 0; k < 8; k++) {
      auto a = 18 * i - 1 - k, b = 18 * i + k;
      double s = inverse ? -m.sine[k] : m.sine[k], c = m.cosine[k], left = v[a],
             right = v[b];
      v[a] = left * c - right * s;
      v[b] = right * c + left * s;
    }
}
} // namespace ye::mp3
namespace ye {
Mp3Info inspectMp3(ByteView bytes) { return mp3::scan(bytes).info; }
} // namespace ye
