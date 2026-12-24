#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <ye/audio.hpp>
namespace ye {
namespace {
void require(bool valid, const char *message) {
  if (!valid)
    throw std::invalid_argument(message);
}
uint32_t le(ByteView data, size_t pos, unsigned bytes) {
  require(pos <= data.size() && bytes <= data.size() - pos, "truncated WAVE");
  uint32_t value = 0;
  for (unsigned i = 0; i < bytes; ++i)
    value |= uint32_t(data[pos + i]) << (i * 8);
  return value;
}
bool tag(ByteView data, size_t pos, const char *text) {
  return pos <= data.size() && 4 <= data.size() - pos &&
         std::memcmp(data.data() + pos, text, 4) == 0;
}
void write(Bytes &out, uint32_t value, unsigned count) {
  for (unsigned i = 0; i < count; ++i)
    out.push_back(uint8_t(value >> (8 * i)));
}
Pcm pcmFormat(uint32_t code, uint32_t depth) {
  if (code == 3 && depth == 32)
    return Pcm::F32;
  if (code == 1)
    for (auto f : {Pcm::U8, Pcm::S16, Pcm::S24, Pcm::S32})
      if (bits(f) == depth)
        return f;
  throw std::invalid_argument("unsupported PCM encoding");
}
} // namespace
unsigned bits(Pcm format) {
  constexpr std::array<unsigned, 5> depths = {8, 16, 24, 32, 32};
  return depths.at(unsigned(format));
}
size_t Audio::frames() const {
  require(rate && rate <= INT32_MAX && (channels >= 1 && channels <= 32) &&
              samples.size() % channels == 0,
          "invalid audio layout");
  return samples.size() / channels;
}
void Audio::reverse(size_t begin, size_t end) {
  require(begin <= end && end <= frames(), "invalid PCM range");
  while (begin < end) {
    --end;
    for (unsigned c = 0; c < channels; ++c)
      std::swap(samples[begin * channels + c], samples[end * channels + c]);
    ++begin;
  }
}
size_t WaveInfo::frames() const {
  require(channels >= 1 && channels <= 32, "invalid channels");
  return length / (bits(format) / 8 * channels);
}
WaveInfo inspectWave(ByteView data) {
  require(tag(data, 0, "RIFF") && tag(data, 8, "WAVE"), "not RIFF/WAVE");
  const uint64_t end = uint64_t(le(data, 4, 4)) + 8;
  require(end >= 12 && end <= data.size(), "invalid RIFF length");
  ByteView fmt;
  size_t offset = 0, length = 0;
  for (size_t pos = 12; pos < end;) {
    require(end - pos >= 8, "truncated chunk");
    size_t size = le(data, pos + 4, 4);
    require(uint64_t(size) + (size & 1) <= end - pos - 8,
            "invalid chunk length");
    if (tag(data, pos, "fmt ")) {
      require(fmt.empty() && size >= 16 && size <= 64, "invalid fmt");
      fmt = data.subspan(pos + 8, size);
    } else if (tag(data, pos, "data")) {
      require(!offset, "duplicate data");
      offset = pos + 8;
      length = size;
    }
    pos += 8 + size + (size & 1);
  }
  require(offset && !fmt.empty(), "missing fmt or data");
  uint32_t code = le(fmt, 0, 2), channels = le(fmt, 2, 2), rate = le(fmt, 4, 4);
  uint32_t bytesPerSecond = le(fmt, 8, 4), stride = le(fmt, 12, 2),
           depth = le(fmt, 14, 2);
  require(channels >= 1 && channels <= 32, "invalid channel count");
  if (fmt.size() > 16)
    require(18 + le(fmt, 16, 2) <= fmt.size(), "invalid fmt extension");
  if (code == 0xfffe) {
    require(fmt.size() >= 40 && le(fmt, 16, 2) >= 22 && le(fmt, 18, 2) == depth,
            "invalid extensible fmt");
    auto mask = le(fmt, 20, 4);
    require(!mask ||
                (channels <= 2 ? mask == (channels == 1 ? 4u : 3u)
                               : unsigned(std::popcount(mask)) == channels),
            "unsupported channel layout");
    constexpr uint8_t guid[] = {0, 0, 0,   0, 16, 0,   128,
                                0, 0, 170, 0, 56, 155, 113};
    require(!std::memcmp(fmt.data() + 26, guid, sizeof guid),
            "unknown WAVE subtype");
    code = le(fmt, 24, 2);
  }
  auto format = pcmFormat(code, depth);
  require(rate && rate <= INT32_MAX && stride == channels * (depth / 8) &&
              uint64_t(rate) * stride == bytesPerSecond && length % stride == 0,
          "invalid WAVE rate or stride");
  return {rate, uint16_t(channels), format, offset, length};
}
std::vector<float> decodePcm(ByteView data, Pcm format) {
  unsigned depth = bits(format), width = depth / 8;
  require(data.size() % width == 0, "partial sample");
  std::vector<float> samples;
  samples.reserve(data.size() / width);
  for (size_t pos = 0; pos < data.size(); pos += width) {
    uint32_t u = le(data, pos, width);
    float value;
    if (format == Pcm::F32)
      value = std::bit_cast<float>(u);
    else if (format == Pcm::U8)
      value = (float(u) - 128) / 128;
    else
      value = float(std::bit_cast<int32_t>(u << (32 - depth))) / 2147483648.f;
    require(std::isfinite(value), "non-finite PCM");
    samples.push_back(value);
  }
  return samples;
}
Bytes encodePcm(std::span<const float> samples, Pcm format) {
  auto width = bits(format) / 8;
  double scale = double(1u << (bits(format) - 1));
  require(samples.size() <= SIZE_MAX / width, "PCM too large");
  Bytes out;
  out.reserve(samples.size() * width);
  for (float value : samples) {
    require(std::isfinite(value), "non-finite PCM");
    if (format == Pcm::F32)
      write(out, std::bit_cast<uint32_t>(value), 4);
    else if (format == Pcm::U8)
      out.push_back(
          uint8_t(std::clamp(std::round(value * 128.f + 128.f), 0.f, 255.f)));
    else
      write(out,
            uint32_t(int32_t(
                std::clamp(std::round(value * scale), -scale, scale - 1))),
            width);
  }
  return out;
}
Audio decodeWave(ByteView data, size_t maxSamples) {
  auto info = inspectWave(data);
  require(info.frames() * info.channels <= maxSamples,
          "WAVE exceeds sample budget");
  return {info.rate, info.channels,
          decodePcm(data.subspan(info.offset, info.length), info.format)};
}
Bytes waveHeader(uint32_t rate, uint16_t channels, uint64_t frames,
                 Pcm format) {
  require(rate && channels && channels <= 32 && frames <= UINT32_MAX,
          "invalid WAVE layout");
  auto stride = channels * (bits(format) / 8);
  bool floating = format == Pcm::F32;
  bool extensible = channels > 2;
  unsigned header = extensible ? (floating ? 80 : 68) : (floating ? 58 : 44);
  require(frames * channels <= (UINT32_MAX - header) / (bits(format) / 8) &&
              uint64_t(rate) * stride <= UINT32_MAX,
          "WAVE too large");
  size_t length = size_t(frames) * stride;
  Bytes out;
  out.reserve(header);
  auto id = [&](const char *value) { out.insert(out.end(), value, value + 4); };
  id("RIFF");
  write(out, uint32_t(header - 8 + length + (length & 1)), 4);
  id("WAVE");
  id("fmt ");
  write(out, extensible ? 40 : (floating ? 18 : 16), 4);
  write(out, extensible ? 0xfffe : (floating ? 3 : 1), 2);
  write(out, channels, 2);
  write(out, rate, 4);
  write(out, rate * stride, 4);
  write(out, stride, 2);
  write(out, bits(format), 2);
  if (extensible) {
    write(out, 22, 2);
    write(out, bits(format), 2);
    write(out, 0, 4);
    write(out, floating ? 3 : 1, 2);
    out.insert(out.end(), {0, 0, 0, 0, 16, 0, 128, 0, 0, 170, 0, 56, 155, 113});
  }
  if (floating) {
    if (!extensible)
      write(out, 0, 2);
    id("fact");
    write(out, 4, 4);
    write(out, uint32_t(frames), 4);
  }
  id("data");
  write(out, uint32_t(length), 4);
  return out;
}
Bytes encodeWave(const Audio &audio, Pcm format) {
  auto out = waveHeader(audio.rate, audio.channels, audio.frames(), format);
  auto pcm = encodePcm(audio.samples, format);
  out.insert(out.end(), pcm.begin(), pcm.end());
  if (pcm.size() & 1)
    out.push_back(0);
  return out;
}
} // namespace ye
