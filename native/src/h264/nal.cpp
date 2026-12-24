#include "bits.hpp"
namespace ye::avc {
NalHeader NalHeader::parse(ByteView nal) {
  expect(!nal.empty() && !(nal[0] & 0x80), "H264: invalid NAL header");
  return {unsigned(nal[0] >> 5), nal[0] & 31u};
}
namespace {
void check(unsigned width) {
  expect(width >= 1 && width <= 4, "H264: invalid NAL length size");
}
void append(Nals &out, ByteView nal) {
  expect(out.size() < 1024 * 1024, "H264: too many NAL units");
  out.push_back(nal);
}
void writeNal(Bytes &out, ByteView nal, unsigned width) {
  expect(!nal.empty() && nal.size() < (uint64_t(1) << (8 * width)),
         "H264: invalid NAL length");
  for (unsigned i = width; i; i--)
    out.push_back(uint8_t(nal.size() >> (8 * (i - 1))));
  out.insert(out.end(), nal.begin(), nal.end());
}
ByteView takeNal(ByteView &data, unsigned width) {
  expect(data.size() >= width, "H264: truncated length");
  size_t n = 0;
  for (auto b : data.first(width))
    n = (n << 8) | b;
  data = data.subspan(width);
  expect(n && n <= data.size(), "H264: empty or truncated NAL unit");
  auto nal = data.first(n);
  data = data.subspan(n);
  return nal;
}
} // namespace
Nals splitAnnexB(ByteView data) {
  Nals out;
  if (data.empty())
    return out;
  size_t start = SIZE_MAX, zeros = 0;
  for (size_t i = 0; i < data.size(); i++) {
    if (!data[i]) {
      zeros++;
      continue;
    }
    if (data[i] == 1 && zeros >= 2) {
      if (start != SIZE_MAX && i - zeros > start)
        append(out, data.subspan(start, i - zeros - start));
      start = i + 1;
    } else
      expect(start != SIZE_MAX, "H264: garbage before start code");
    zeros = 0;
  }
  expect(start != SIZE_MAX, "H264: no start code");
  if (start < data.size())
    append(out, data.subspan(start));
  return out;
}
Nals splitAvcc(ByteView data, unsigned width) {
  check(width);
  Nals out;
  while (!data.empty())
    append(out, takeNal(data, width));
  return out;
}
Bytes annexB(const Nals &units) {
  Bytes out;
  for (auto nal : units)
    if (!nal.empty()) {
      out.insert(out.end(), {0, 0, 0, 1});
      out.insert(out.end(), nal.begin(), nal.end());
    }
  return out;
}
Bytes avcc(const Nals &units, unsigned width) {
  check(width);
  Bytes out;
  for (auto nal : units)
    if (!nal.empty())
      writeNal(out, nal, width);
  return out;
}
Bytes unescape(ByteView data) {
  Bytes out;
  out.reserve(data.size());
  unsigned zeros = 0;
  for (auto b : data) {
    if (zeros == 2 && b == 3) {
      zeros = 0;
      continue;
    }
    out.push_back(b);
    zeros = b ? 0 : std::min(2u, zeros + 1);
  }
  return out;
}
Bytes escape(ByteView data) {
  Bytes out;
  out.reserve(data.size());
  unsigned zeros = 0;
  for (auto b : data) {
    if (zeros == 2 && b <= 3) {
      out.push_back(3);
      zeros = 0;
    }
    out.push_back(b);
    zeros = b ? 0 : zeros + 1;
  }
  return out;
}
Config Config::parse(ByteView data) {
  expect(data.size() >= 7 && data[0] == 1, "H264: invalid avcC");
  Config c;
  c.profile = data[1];
  c.compatibility = data[2];
  c.level = data[3];
  c.lengthSize = 1u + (data[4] & 3u);
  auto take = [&](std::vector<Bytes> &dest, unsigned mask, unsigned type) {
    expect(!data.empty(), "H264: missing parameter count");
    unsigned count = data.front() & mask;
    data = data.subspan(1);
    for (unsigned i = 0; i < count; i++) {
      auto unit = takeNal(data, 2);
      expect(NalHeader::parse(unit).type == type, "H264: parameter type");
      dest.emplace_back(unit.begin(), unit.end());
    }
  };
  data = data.subspan(5);
  take(c.sequences, 31, 7);
  take(c.pictures, 255, 8);
  c.extension.assign(data.begin(), data.end());
  return c;
}
Bytes Config::serialize() const {
  check(lengthSize);
  expect(sequences.size() <= 31 && pictures.size() <= 255,
         "H264: parameter count");
  Bytes out{1,
            profile,
            compatibility,
            level,
            uint8_t(0xfc | (lengthSize - 1)),
            uint8_t(0xe0 | sequences.size())};
  for (auto &nal : sequences)
    writeNal(out, nal, 2);
  out.push_back(uint8_t(pictures.size()));
  for (auto &nal : pictures)
    writeNal(out, nal, 2);
  out.insert(out.end(), extension.begin(), extension.end());
  return out;
}
} // namespace ye::avc
