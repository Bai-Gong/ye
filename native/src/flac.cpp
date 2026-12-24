#include "bitstream.hpp"
#include <array>
#include <cmath>
#include <limits>
#include <ye/flac.hpp>
namespace ye {
namespace {
using namespace detail;
using Samples = std::vector<int64_t>;
template <unsigned Width, unsigned Polynomial> unsigned crc(ByteView data) {
  static constexpr auto table = [] {
    std::array<unsigned, 256> values{};
    for (unsigned i = 0; i < 256; i++) {
      unsigned x = i << (Width - 8);
      for (int j = 0; j < 8; j++)
        x = (x << 1) ^ ((x & (1u << (Width - 1))) ? Polynomial : 0);
      values[i] = x & ((1u << Width) - 1);
    }
    return values;
  }();
  unsigned result = 0;
  for (auto x : data)
    result = ((result << 8) ^ table[((result >> (Width - 8)) ^ x) & 255]) &
             ((1u << Width) - 1);
  return result;
}
auto crc8 = crc<8, 0x07>;
auto crc16 = crc<16, 0x8005>;
void writeNumber(BitWriter &writer, uint64_t value) {
  if (value < 128) {
    writer.put(value, 8);
    return;
  }
  unsigned bytes = 2;
  while (bytes < 7 && value >= (1ULL << (5 * bytes + 1)))
    ++bytes;
  expect(value < (1ULL << 36), "FLAC frame index too large");
  writer.put((0xffu << (8 - bytes)) | (value >> (6 * (bytes - 1))), 8);
  while (--bytes)
    writer.put(0x80 | ((value >> (6 * (bytes - 1))) & 63), 8);
}
uint64_t readNumber(BitReader &r) {
  unsigned first = r.get(8);
  if (first < 128)
    return first;
  unsigned bytes = unsigned(std::countl_one(uint8_t(first)));
  expect(bytes >= 2 && bytes <= 7, "invalid FLAC sequence number");
  uint64_t n = first & ((1u << (7 - bytes)) - 1);
  for (unsigned i = 1; i < bytes; i++) {
    auto part = r.get(8);
    expect((part & 0xc0) == 0x80, "invalid FLAC continuation");
    n = (n << 6) | (part & 63);
  }
  expect(n >= (bytes == 2 ? 128ULL : 1ULL << (5 * (bytes - 1) + 1)),
         "overlong FLAC sequence number");
  return n;
}
uint64_t fold(int64_t value) {
  return value < 0 ? uint64_t(-(value + 1)) * 2 + 1 : uint64_t(value) * 2;
}
bool fits(int64_t v, unsigned bits) {
  auto half = int64_t(1) << (bits - 1);
  return v >= -half && v < half;
}
constexpr int fixed[5][4] = {
    {0, 0, 0, 0}, {1, 0, 0, 0}, {2, -1, 0, 0}, {3, -3, 1, 0}, {4, -6, 4, -1}};
int64_t predict(const Samples &values, size_t i, unsigned order) {
  int64_t sum = 0;
  for (unsigned j = 0; j < order; j++)
    sum += values[i - 1 - j] * fixed[order][j];
  return sum;
}
void encodeChannel(BitWriter &w, const Samples &samples, unsigned depth) {
  auto count = samples.size();
  if (std::all_of(samples.begin(), samples.end(),
                  [&](auto v) { return v == samples[0]; })) {
    w.put(0, 8);
    w.signedBits(samples.front(), depth);
    return;
  }
  // Select fixed prediction order and Rice parameter by coded length.
  auto best = count * depth;
  unsigned order = 5, parameter = 0;
  for (unsigned n = 0; n <= 4 && n < count; n++) {
    uint64_t sum = 0;
    for (size_t i = n; i < count; i++)
      sum += fold(samples[i] - predict(samples, i, n));
    auto mean = sum / (count - n);
    unsigned k = unsigned(std::min(30, int(std::bit_width(mean))));
    for (unsigned p = k ? k - 1 : 0; p <= std::min(k + 1, 30u); p++) {
      size_t size = n * depth + 6 + (p <= 14 ? 4 : 5) + (count - n) * (p + 1);
      for (size_t i = n; i < count && size < best; i++)
        size += size_t(fold(samples[i] - predict(samples, i, n)) >> p);
      if (size < best) {
        order = n;
        parameter = p;
        best = size;
      }
    }
  }
  if (order > 4) {
    w.put(2, 8);
    for (auto sample : samples)
      w.signedBits(sample, depth);
    return;
  }
  w.put((8 + order) << 1, 8);
  for (unsigned j = 0; j < order; j++)
    w.signedBits(samples[j], depth);
  w.put(parameter > 14, 2);
  w.put(0, 4);
  w.put(parameter, parameter > 14 ? 5 : 4);
  for (size_t i = order; i < count; i++) {
    auto code = fold(samples[i] - predict(samples, i, order));
    w.zero(size_t(code >> parameter));
    w.put(1, 1);
    w.put(code, parameter);
  }
}
void residual(BitReader &r, Samples &samples, unsigned order) {
  auto method = r.get(2);
  expect(method <= 1, "unsupported FLAC residual type");
  auto parts = 1u << r.get(4);
  auto width = samples.size() / parts;
  expect(width >= order && width && samples.size() % parts == 0,
         "invalid FLAC partition order");
  for (unsigned j = 0; j < parts; j++) {
    auto k = r.get(4 + method);
    bool raw = k == (1u << (4 + method)) - 1;
    auto bits = raw ? r.get(5) : 0;
    for (size_t i = j ? j * width : order; i < (j + 1) * width; i++) {
      if (raw) {
        samples[i] = bits ? r.signedBits(bits) : 0;
        continue;
      }
      auto q = r.unary(1u << 26);
      auto code = (uint64_t(q) << k) | r.read(k);
      expect(code <= UINT32_MAX, "FLAC residual out of range");
      samples[i] = code & 1 ? -1 - int64_t(code >> 1) : int64_t(code >> 1);
    }
  }
}
Samples decodeChannel(BitReader &r, unsigned frames, unsigned depth) {
  expect(!r.get(1), "invalid FLAC subframe");
  auto type = r.get(6);
  auto wasted = r.get(1) ? r.unary(depth - 1) + 1 : 0;
  expect(wasted < depth, "invalid wasted bits");
  depth -= wasted;
  Samples channel(frames);
  if (type == 0)
    std::fill(channel.begin(), channel.end(), r.signedBits(depth));
  else if (type == 1)
    for (auto &x : channel)
      x = r.signedBits(depth);
  else {
    bool lpc = type >= 32;
    expect(lpc || (type >= 8 && type <= 12), "unsupported FLAC predictor");
    unsigned order = lpc ? type - 31 : type - 8;
    expect(order <= frames, "FLAC predictor exceeds block");
    for (unsigned i = 0; i < order; i++)
      channel[i] = r.signedBits(depth);
    std::array<int64_t, 32> coeff{};
    unsigned shift = 0;
    if (lpc) {
      auto precision = r.get(4) + 1;
      expect(precision <= 15, "reserved LPC precision");
      auto delta = r.signedBits(5);
      expect(delta >= 0, "negative LPC shift");
      shift = unsigned(delta);
      for (unsigned i = 0; i < order; i++)
        coeff[i] = r.signedBits(precision);
    }
    residual(r, channel, order);
    for (size_t i = order; i < frames; i++) {
      int64_t prediction = 0;
      if (lpc) {
        // 33 sample bits + 15 coefficient bits + five bits for accumulation.
        for (unsigned j = 0; j < order; j++)
          prediction += channel[i - 1 - j] * coeff[j];
        prediction >>= shift;
      } else
        prediction = predict(channel, i, order);
      channel[i] += prediction;
      expect(fits(channel[i], depth), "invalid reconstructed FLAC sample");
    }
  }
  if (wasted)
    for (auto &x : channel)
      x *= int64_t(1) << wasted;
  return channel;
}
unsigned blockLength(BitReader &r, unsigned code) {
  expect(code != 0, "reserved FLAC block size");
  if (code == 1)
    return 192;
  if (code <= 5)
    return 576u << (code - 2);
  if (code <= 7)
    return 1 + r.get(code == 6 ? 8 : 16);
  return 256u << (code - 8);
}
unsigned sampleRate(BitReader &r, unsigned code, unsigned fallback) {
  constexpr unsigned rates[] = {0,     88200, 176400, 192000, 8000,  16000,
                                22050, 24000, 32000,  44100,  48000, 96000};
  if (code == 0)
    return fallback;
  if (code <= 11)
    return rates[code];
  expect(code < 15, "invalid FLAC frame rate");
  if (code == 12)
    return r.get(8) * 1000;
  return r.get(16) * (code == 14 ? 10u : 1u);
}
} // namespace
FlacInfo inspectFlac(ByteView data) {
  BitReader r(data);
  expect(r.get(32) == 0x664c6143, "missing FLAC signature");
  bool last = r.get(1) != 0;
  expect(r.get(7) == 0 && r.get(24) == 34, "expected FLAC STREAMINFO");
  auto min = r.get(16), max = r.get(16);
  expect(min >= 16 && max >= min, "invalid FLAC block bounds");
  r.skip(48);
  auto rate = r.get(20), channels = r.get(3) + 1, bits = r.get(5) + 1;
  expect(rate && rate <= 655350 && bits >= 4, "invalid FLAC format");
  auto count = r.read(36);
  r.skip(128);
  while (!last) {
    last = r.get(1) != 0;
    auto type = r.get(7);
    expect(type && type < 127, "invalid FLAC metadata type");
    r.skip(r.get(24) * 8);
  }
  return {rate, uint16_t(channels), bits, count, r.position() / 8};
}
Audio decodeFlac(ByteView data, size_t maxSamples) {
  auto info = inspectFlac(data);
  expect(info.totalFrames <= maxSamples / info.channels,
         "FLAC exceeds sample budget");
  Audio out{info.rate, info.channels, {}};
  auto pos = info.dataOffset;
  uint64_t block = 0;
  auto maxBlock = unsigned(data[10]) * 256 + data[11];
  while (pos < data.size()) {
    auto frame = data.subspan(pos);
    BitReader reader(frame);
    expect(reader.get(15) == 0x7ffc, "invalid FLAC frame");
    bool variable = reader.get(1) != 0;
    auto sizeCode = reader.get(4), rateCode = reader.get(4),
         layout = reader.get(4);
    unsigned depthTable[] = {info.depth, 8, 12, 0, 16, 20, 24, 32};
    auto depth = depthTable[reader.get(3)];
    expect(!reader.get(1) && depth == info.depth && layout <= 10 &&
               (layout <= 7 ? layout + 1 : 2) == out.channels,
           "inconsistent FLAC format");
    expect(readNumber(reader) ==
               (variable ? out.samples.size() / out.channels : block),
           "FLAC sequence gap");
    ++block;
    auto length = blockLength(reader, sizeCode);
    expect(length <= maxBlock &&
               length <= (maxSamples - out.samples.size()) / out.channels,
           "invalid FLAC frame size");
    if (info.totalFrames)
      expect(out.samples.size() / out.channels + length <= info.totalFrames,
             "FLAC exceeds stated length");
    expect(sampleRate(reader, rateCode, info.rate) == info.rate,
           "FLAC sample rate changed");
    auto check = crc8(frame.first(reader.position() / 8));
    expect(reader.get(8) == check, "invalid FLAC header CRC");
    std::array<Samples, 8> planes;
    for (unsigned c = 0; c < out.channels; c++) {
      auto extra =
          ((layout == 8 || layout == 10) && c == 1) || (layout == 9 && c == 0);
      planes[c] = decodeChannel(reader, length, depth + unsigned(extra));
    }
    reader.align(true);
    check = crc16(frame.first(reader.position() / 8));
    expect(reader.get(16) == check, "invalid FLAC frame CRC");
    pos += reader.position() / 8;
    auto scale = std::ldexp(1.f, 1 - int(depth));
    for (size_t i = 0; i < length; i++) {
      if (layout == 8)
        planes[1][i] = planes[0][i] - planes[1][i];
      else if (layout == 9)
        planes[0][i] += planes[1][i];
      else if (layout == 10) {
        auto side = planes[1][i], mid = 2 * planes[0][i] + (side & 1);
        planes[0][i] = (mid + side) / 2;
        planes[1][i] = (mid - side) / 2;
      }
      for (unsigned c = 0; c < out.channels; c++) {
        auto value = planes[c][i];
        expect(fits(value, depth), "invalid FLAC channel");
        out.samples.push_back(float(value) * scale);
      }
    }
  }
  expect(!out.samples.empty() &&
             (!info.totalFrames || out.frames() == info.totalFrames),
         "incomplete FLAC stream");
  return out;
}
Bytes encodeFlac(const Audio &a, unsigned depth) {
  auto n = a.frames();
  expect(n && n < (1ULL << 36) && a.rate <= 655350 && a.channels <= 8 &&
             (depth == 16 || depth == 24),
         "expected 16- or 24-bit FLAC input");
  BitWriter stream;
  constexpr unsigned block = 4096;
  stream.put(0x664c6143, 32);
  stream.put(0x80, 8);
  stream.put(34, 24);
  stream.put(block, 16);
  stream.put(block, 16);
  stream.zero(48);
  stream.put(a.rate, 20);
  stream.put(a.channels - 1, 3);
  stream.put(depth - 1, 5);
  stream.put(n, 36);
  stream.zero(128); // No whole-stream MD5. Every frame carries both CRCs.
  double scale = std::ldexp(1., int(depth) - 1);
  for (size_t i = 0; i < n; i += block) {
    auto size = std::min(size_t(block), n - i);
    BitWriter frame;
    frame.put(0xfff8, 16);
    frame.put(size == block ? 12 : 7, 4);
    frame.put(0, 4);
    frame.put(a.channels - 1, 4);
    frame.put(0, 4);
    writeNumber(frame, i / block);
    if (size != block)
      frame.put(size - 1, 16);
    frame.put(crc8(frame.bytes()), 8);
    Samples channel(size);
    for (unsigned c = 0; c < a.channels; c++) {
      for (size_t j = 0; j < size; j++) {
        auto sample = a.samples[(i + j) * a.channels + c];
        expect(std::isfinite(sample), "non-finite PCM sample");
        channel[j] =
            int64_t(std::clamp(std::round(sample * scale), -scale, scale - 1));
      }
      encodeChannel(frame, channel, depth);
    }
    frame.align();
    frame.put(crc16(frame.bytes()), 16);
    stream.append(frame.bytes());
  }
  return stream.take();
}
} // namespace ye
