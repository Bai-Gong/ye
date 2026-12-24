#include "common.hpp"
#include <optional>
namespace ye {
using namespace aac;
namespace {
AacConfig config(unsigned freq, unsigned channels) {
  expect(freq < std::size(rates) && (channels == 1 || channels == 2),
         "unsupported AAC configuration");
  return {rates[freq], uint16_t(channels)};
}
AacConfig ascFields(BitReader &r) {
  expect(r.get(5) == 2, "only AAC-LC is supported");
  auto freq = r.get(4);
  if (freq == 15) {
    auto rate = r.get(24);
    freq = index({rate, 1});
  }
  auto channels = r.get(4);
  expect(!r.get(1), "unsupported 960-sample AAC frame");
  if (r.get(1))
    r.skip(14);
  expect(!r.get(1), "unsupported AAC extension");
  return config(freq, channels);
}
unsigned latmValue(BitReader &r) {
  unsigned width = (r.get(2) + 1) * 8;
  return r.get(width);
}
struct Latm {
  std::optional<AacConfig> format;
  unsigned lengthType = 0, fixed = 0;
  Bytes read(ByteView mux) {
    BitReader r(mux);
    if (!r.get(1)) {
      auto version = r.get(1);
      if (version) {
        expect(!r.get(1), "unsupported audioMuxVersionA");
        latmValue(r);
      }
      expect(r.get(1) && !r.get(13),
             "unsupported LATM subframe, program or layer");
      unsigned n = version ? latmValue(r) : 0;
      auto start = r.position();
      format = ascFields(r);
      if (version) {
        expect(n >= r.position() - start, "short LATM ASC");
        r.skip(n - (r.position() - start));
      }
      lengthType = r.get(3);
      expect(lengthType <= 1, "unsupported LATM frame length type");
      if (lengthType)
        fixed = r.get(9);
      else
        r.skip(8);
      if (r.get(1)) {
        if (version)
          latmValue(r);
        else
          while (true) {
            auto more = r.get(1);
            r.skip(8);
            if (!more)
              break;
          }
      }
      if (r.get(1))
        r.skip(8);
    }
    expect(format.has_value(), "missing LATM configuration");
    unsigned bits = fixed;
    if (!lengthType) {
      bits = 0;
      for (unsigned size = 255; size == 255;) {
        size = r.get(8);
        bits += size * 8;
      }
    }
    expect(bits && bits <= r.remaining(), "invalid LATM payload length");
    Bytes raw;
    raw.reserve((bits + 7) / 8);
    for (; bits >= 8; bits -= 8)
      raw.push_back(uint8_t(r.get(8)));
    if (bits)
      raw.push_back(uint8_t(r.get(bits) << (8 - bits)));
    return raw;
  }
};
template <class Receive> AacInfo walk(ByteView data, Receive receive) {
  while (data.size() >= 10 && data[0] == 'I' && data[1] == 'D' &&
         data[2] == '3') {
    size_t n = 0;
    for (unsigned i = 6; i < 10; i++) {
      expect(data[i] < 128, "invalid ID3 size");
      n = (n << 7) + data[i];
    }
    n += data[3] == 4 && (data[5] & 16) ? 20 : 10;
    expect(n <= data.size(), "truncated ID3 tag");
    data = data.subspan(n);
  }
  AacInfo info{};
  Latm latm;
  auto push = [&](AacConfig c, ByteView raw) {
    if (!info.packets)
      info.config = c;
    expect(info.config == c, "AAC format changed within stream");
    receive(c, raw);
    info.packets++;
  };
  const bool loas = !data.empty() && data.front() == 0x56;
  while (!data.empty()) {
    if (data.size() == 128 && data[0] == 'T' && data[1] == 'A' &&
        data[2] == 'G')
      break;
    BitReader r(data);
    if (loas) {
      expect(r.get(11) == 0x2b7, "invalid LOAS sync");
      auto len = r.get(13);
      expect(len + 3 <= data.size(), "truncated LOAS packet");
      auto raw = latm.read(data.subspan(3, len));
      push(*latm.format, raw);
      data = data.subspan(3 + len);
    } else {
      expect(r.get(12) == 0xfff, "invalid ADTS sync");
      r.skip(1);
      expect(!r.get(2), "invalid ADTS layer");
      unsigned header = r.get(1) ? 7 : 9;
      expect(r.get(2) == 1, "only ADTS AAC-LC is supported");
      unsigned freq = r.get(4);
      r.skip(1);
      auto c = config(freq, r.get(3));
      r.skip(4);
      auto len = r.get(13);
      r.skip(11);
      expect(!r.get(2), "multiple raw blocks per ADTS frame");
      expect(len > header && len <= data.size(), "invalid ADTS frame length");
      push(c, data.subspan(header, len - header));
      data = data.subspan(len);
    }
  }
  expect(info.packets > 0, "no AAC frames");
  return info;
}
} // namespace
Bytes AacConfig::asc() const {
  BitWriter w;
  w.put(2, 5);
  w.put(index(*this), 4);
  w.put(channels, 4);
  w.zero(3);
  return w.take();
}
AacConfig AacConfig::parseAsc(ByteView data) {
  BitReader r(data);
  auto c = ascFields(r);
  if (r.remaining() >= 17 && r.get(11) == 0x2b7 && r.get(5) == 5)
    expect(!r.get(1), "unsupported AAC SBR extension");
  return c;
}
Bytes AacConfig::esds(uint32_t bitrate, uint16_t id) const {
  BitWriter w;
  w.zero(32);
  w.put(3, 8);
  w.put(25, 8);
  w.put(id, 16);
  w.zero(8);
  w.put(4, 8);
  w.put(17, 8);
  w.put(0x4015, 16);
  w.zero(24);
  w.put(bitrate, 32);
  w.put(bitrate, 32);
  w.put(0x0502, 16);
  w.append(asc());
  w.put(0x060102, 24);
  return w.take();
}
Bytes AacConfig::adts(ByteView raw) const {
  expect(!raw.empty() && raw.size() <= 8184, "invalid ADTS payload");
  BitWriter w;
  w.put(0xfff1, 16);
  w.put(1, 2);
  w.put(index(*this), 4);
  w.put(0, 1);
  w.put(channels, 3);
  w.zero(4);
  w.put(7 + raw.size(), 13);
  w.put(0x7ff, 11);
  w.zero(2);
  w.append(raw);
  return w.take();
}
AacInfo inspectAac(ByteView data) {
  return walk(data, [](AacConfig, ByteView) {});
}
Audio decodeAac(ByteView data, size_t limit) {
  Audio out{};
  std::optional<AacDecoder> decoder;
  walk(data, [&](AacConfig c, ByteView raw) {
    expect(limit - out.samples.size() >= 1024u * c.channels,
           "AAC sample limit exceeded");
    if (!decoder) {
      decoder.emplace(c);
      out.channels = c.channels;
      out.rate = c.rate;
    }
    auto block = decoder->decode(raw);
    out.samples.insert(out.samples.end(), block.samples.begin(),
                       block.samples.end());
  });
  return out;
}
Bytes encodeAac(const Audio &audio, unsigned kbps) {
  expect(audio.frames() > 0, "empty AAC input");
  AacConfig c{audio.rate, audio.channels};
  AacEncoder encoder(c, kbps);
  Bytes out;
  auto remaining = std::span(audio.samples);
  while (true) {
    auto chunk =
        remaining.first(std::min(remaining.size(), size_t(1024) * c.channels));
    auto packet = c.adts(encoder.encode(chunk));
    out.insert(out.end(), packet.begin(), packet.end());
    if (chunk.empty())
      break;
    remaining = remaining.subspan(chunk.size());
  }
  return out;
}
} // namespace ye
