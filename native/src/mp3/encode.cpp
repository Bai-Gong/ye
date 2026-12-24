#include "common.hpp"
#include <algorithm>
#include <cstring>
#include <deque>
#include <numeric>
#include <string_view>

namespace ye::mp3 {
namespace {
// PCM -> analysis polyphase bands -> lapped long-window MDCT.
struct Analysis {
  double delay[512]{}, prior[32][18]{};
  unsigned head = 0;
  Lines analyze(const Audio &input, size_t frame, unsigned ch) {
    const auto &m = matrices();
    double block[32][36]{};
    auto total = input.frames();
    for (unsigned n = 0; n < 18; n++) {
      head = (head + 480) & 511;
      for (unsigned i = 0; i < 32; i++, frame++)
        delay[head + 31 - i] =
            frame < total
                ? std::clamp(double(input.samples[frame * input.channels + ch]),
                             -1., 1.)
                : 0.;
      double fold[64]{};
      for (unsigned i = 0; i < 512; i++)
        fold[i & 63] += delay[(head + i) & 511] * SYNTH_D[i] / 32;
      for (unsigned b = 0; b < 32; b++) {
        double x = 0;
        for (unsigned k = 0; k < 64; k++)
          x += m.analysis[b][k] * fold[k];
        block[b][n] = prior[b][n];
        prior[b][n] = block[b][n + 18] = (n & b & 1) ? -x : x;
      }
    }
    Lines output{};
    for (unsigned b = 0; b < 32; b++)
      for (unsigned k = 0; k < 18; k++) {
        double x = 0;
        for (unsigned n = 0; n < 36; n++)
          x += block[b][n] * m.block[0][n][k];
        output[b * 18 + k] = x / 9;
      }
    alias(output, 32, true);
    return output;
  }
};
using Levels = std::array<int, 576>;
unsigned magnitude(int n) { return unsigned(std::abs(n)); }
unsigned quadSymbol(const Levels &q, unsigned i) {
  return (unsigned(q[i] != 0) << 3) | (unsigned(q[i + 1] != 0) << 2) |
         (unsigned(q[i + 2] != 0) << 1) | unsigned(q[i + 3] != 0);
}
struct Coded {
  Levels q{};
  unsigned pairs = 0, last = 0, book[3]{}, quad = 0, gain = 0, bits = 0,
           compress = 0, scale[22]{};
  bool range(const Header &h, unsigned region, unsigned &begin,
             unsigned &end) const {
    auto edge = h.bands();
    begin = region == 0 ? 0 : region == 1 ? edge[8] : edge[15];
    end = std::min(2 * pairs, region == 0   ? edge[8]
                              : region == 1 ? edge[15]
                                            : 576u);
    return begin < end;
  }
  unsigned choose(unsigned a, unsigned b, unsigned &selected) {
    unsigned peak = 0, signs = 0;
    for (unsigned i = a; i < b; i++) {
      peak = std::max(peak, magnitude(q[i]));
      signs += unsigned(q[i] != 0);
    }
    if (!peak) {
      selected = 0;
      return 0;
    }
    unsigned best = UINT32_MAX;
    // Escape tables sharing a codebook differ only in the linbits width.
    for (unsigned id = 1; id < 32; id++) {
      auto &t = books[id];
      if (!t.dim || peak > t.dim - 2 + (1u << t.extra))
        continue;
      if (id >= 16 && id != 16 && id != 24 &&
          peak <= 14 + (1u << books[id - 1].extra))
        continue;
      unsigned cost = signs;
      for (unsigned i = a; i < b && cost < best; i += 2) {
        auto x = magnitude(q[i]), y = magnitude(q[i + 1]);
        if (x >= 15) {
          cost += t.extra;
          x = 15;
        }
        if (y >= 15) {
          cost += t.extra;
          y = 15;
        }
        cost += t.lengths[x * t.dim + y];
      }
      if (cost < best) {
        best = cost;
        selected = id;
      }
    }
    expect(best != UINT32_MAX, "no valid Layer III codebook");
    return best;
  }
  void measure(const Header &h) {
    last = 576;
    while (last >= 2 && !q[last - 1] && !q[last - 2])
      last -= 2;
    unsigned split = last, cost[2]{};
    while (split >= 4) {
      unsigned pos = split - 4;
      bool ok = true;
      for (unsigned i = pos; i < split; i++)
        ok &= magnitude(q[i]) <= 1;
      if (!ok)
        break;
      unsigned sym = quadSymbol(q, pos);
      for (unsigned n = 0; n < 2; n++)
        cost[n] += books[32 + n].lengths[sym] + unsigned(std::popcount(sym));
      split = pos;
    }
    quad = unsigned(cost[1] < cost[0]);
    pairs = split / 2;
    bits = cost[quad] + (compress ? 42 : 0);
    for (unsigned r = 0; r < 3; r++) {
      unsigned a, b;
      if (range(h, r, a, b))
        bits += choose(a, b, book[r]);
    }
  }
  void emit(const Header &h, BitWriter &side, BitWriter &main) const {
    side.put(bits, 12);
    side.put(pairs, 9);
    side.put(gain, 8);
    side.put(compress, h.mpeg1() ? 4 : 9);
    side.put(0, 1);
    for (auto id : book)
      side.put(id, 5);
    side.put(7, 4);
    side.put(6, 3);
    if (h.mpeg1())
      side.put(0, 1);
    side.put(0, 1);
    side.put(quad, 1);
    auto start = main.position();
    if (compress)
      for (unsigned i = 0; i < 21; i++)
        main.put(scale[i], 2);
    for (unsigned r = 0; r < 3; r++) {
      unsigned a, b;
      if (!range(h, r, a, b) || !book[r])
        continue;
      auto &t = books[book[r]];
      for (unsigned i = a; i < b; i += 2) {
        auto symbol = std::min(15u, magnitude(q[i])) * t.dim +
                      std::min(15u, magnitude(q[i + 1]));
        main.put(t.codes[symbol], t.lengths[symbol]);
        for (auto k : {i, i + 1}) {
          if (t.extra && magnitude(q[k]) >= 15)
            main.put(magnitude(q[k]) - 15, t.extra);
          if (q[k])
            main.put(q[k] < 0, 1);
        }
      }
    }
    auto &t = books[32 + quad];
    for (unsigned i = pairs * 2; i < last; i += 4) {
      auto symbol = quadSymbol(q, i);
      main.put(t.codes[symbol], t.lengths[symbol]);
      for (unsigned k = i; k < i + 4; k++)
        if (q[k])
          main.put(q[k] < 0, 1);
    }
    expect(main.position() == start + bits, "MP3 bit accounting mismatch");
  }
};
Coded quantize(const Header &h, const Lines &input, unsigned budget) {
  Coded result{};
  Lines powered{};
  auto bands = h.bands();
  double maximum = 0;
  for (unsigned i = 0; i < 576; i++) {
    powered[i] = std::pow(std::abs(input[i]), .75);
    maximum = std::max(maximum, powered[i]);
  }
  if (maximum < 1.e-14 || budget < 16)
    return result;
  // Steer quantization noise away from softer scalefactor bands. A second
  // uniform candidate is always allowed to spend those bits on coefficients.
  double bestError = std::numeric_limits<double>::infinity();
  for (unsigned profile = 0; profile <= (h.mpeg1() && budget > 320 ? 1u : 0u);
       profile++) {
    Coded trial;
    trial.compress = profile ? 9 : 0;
    auto levels = powered;
    if (profile)
      for (unsigned b = 0; b < 21; b++) {
        double local = *std::max_element(powered.begin() + bands[b],
                                         powered.begin() + bands[b + 1]);
        if (local < maximum * 1.e-5)
          continue;
        trial.scale[b] = unsigned(
            std::clamp(std::round(std::log2(maximum / local) * .8), 0., 3.));
        auto weight = std::exp2(trial.scale[b] * .375);
        for (unsigned i = bands[b]; i < bands[b + 1]; i++)
          levels[i] *= weight;
      }
    unsigned left = 0, right = 255;
    auto fit = [&](unsigned gain) {
      auto factor = std::exp2((210. - gain) * .1875);
      trial.gain = gain;
      for (unsigned i = 0; i < 576; i++) {
        auto n = levels[i] * factor + .4054;
        if (n >= 8207)
          return false;
        trial.q[i] = input[i] < 0 ? -int(n) : int(n);
      }
      trial.measure(h);
      return trial.bits <= budget;
    };
    while (left < right) {
      unsigned mid = (left + right) / 2;
      if (fit(mid))
        right = mid;
      else
        left = mid + 1;
    }
    if (!fit(left))
      continue;
    double error = 0;
    for (unsigned b = 0; b < 22; b++) {
      double step = std::exp2((double(left) - 210 - 2 * trial.scale[b]) * .25);
      for (unsigned i = bands[b]; i < bands[b + 1]; i++) {
        double delta = std::abs(input[i]) -
                       step * std::pow(magnitude(trial.q[i]), 4. / 3.);
        error += delta * delta;
      }
    }
    if (error < bestError) {
      bestError = error;
      result = trial;
    }
  }
  return result;
}
void writeHeader(BitWriter &frame, const Header &h, unsigned bitrate,
                 unsigned pad) {
  frame.put(2047, 11);
  frame.put(h.version, 2);
  frame.put(1, 2);
  frame.put(1, 1);
  frame.put(bitrate, 4);
  frame.put(h.index, 2);
  frame.put(pad, 1);
  frame.put(0, 1);
  frame.put(h.mode, 2);
  frame.put(h.extension, 2);
  frame.put(2, 4);
}
void padFrame(BitWriter &frame, size_t bytes) {
  expect(frame.position() <= bytes * 8, "MP3 frame overflow");
  frame.zero(bytes * 8 - frame.position());
}
} // namespace
Bytes encode(const Audio &input, unsigned kbps) {
  size_t frames = input.frames();
  expect(frames && input.channels <= 2 && frames <= UINT32_MAX,
         "expected complete mono or stereo MP3 input");
  for (auto sample : input.samples)
    expect(std::isfinite(sample), "non-finite PCM sample");
  Header h{};
  for (auto version : {3u, 2u, 0u})
    for (unsigned j = 0; j < 3; j++)
      if ((SAMPLE_RATE[j] >> (version == 3   ? 0
                              : version == 2 ? 1
                                             : 2)) == input.rate) {
        h.version = version;
        h.rate = input.rate;
        h.index = j;
      }
  expect(h.rate, "unsupported MP3 sample rate");
  h.channels = input.channels;
  h.mode = h.channels == 1 ? 3 : 0;
  auto rates = h.mpeg1() ? BITRATE_V1_L3 : BITRATE_V2_L3;
  unsigned br = 1;
  while (br <= 14 && rates[br] != kbps)
    ++br;
  expect(br <= 14, "unsupported CBR bitrate at this sample rate");
  const auto length = h.samples();
  constexpr unsigned delay = 528, skip = delay + 529;
  uint64_t count = std::max<uint64_t>(2, (frames + skip + length - 1) / length);
  auto padding = count * length - frames - delay;
  unsigned overhead = 4 + h.side(), factor = h.mpeg1() ? 144000 : 72000;
  auto numerator = factor * kbps;
  auto unpadded = numerator / h.rate;
  expect(unpadded > overhead && padding < 4096, "invalid MP3 packet layout");
  unsigned metaRate = br;
  while (metaRate < 14 && factor * rates[metaRate] / h.rate < overhead + 52)
    ++metaRate;
  unsigned first = factor * rates[metaRate] / h.rate;
  auto total = first + count * numerator / h.rate;
  expect(total <= UINT32_MAX, "MP3 exceeds Xing size limit");
  BitWriter out;
  writeHeader(out, h, metaRate, 0);
  out.zero(h.side() * 8);
  out.put(0x496e666f, 32);
  out.put(3, 32);
  out.put(count, 32);
  out.put(total, 32);
  for (char c : std::string_view("LAMEye010"))
    out.put(uint8_t(c), 8);
  out.put(1, 8);
  out.zero(11 * 8);
  out.put(delay, 12);
  out.put(padding, 12);
  out.zero(12 * 8);
  padFrame(out, first);
  auto file = out.take();
  std::deque<size_t> reservoir;
  Analysis analysis[2];
  unsigned phase = 0;
  for (size_t f = 0; f < count; f++) {
    phase += numerator % h.rate;
    auto padded = unsigned(phase >= h.rate);
    if (padded)
      phase -= h.rate;
    unsigned frameBytes = unpadded + padded;
    BitWriter frame, main;
    unsigned available =
        (frameBytes - overhead + unsigned(reservoir.size())) * 8;
    auto granules = h.mpeg1() ? 2u : 1u;
    unsigned units = h.channels * granules;
    std::array<Lines, 4> spectra;
    std::array<double, 4> weight{};
    double sum = 0;
    for (unsigned i = 0; i < units; i++) {
      spectra[i] = analysis[i % h.channels].analyze(
          input, f * length + (i / h.channels) * 576, i % h.channels);
    }
    if (h.channels == 2) {
      double cross = 0, energy = 0;
      for (unsigned i = 0; i < units; i += 2)
        for (unsigned k = 0; k < 576; k++) {
          auto left = spectra[i][k], right = spectra[i + 1][k];
          cross += 2 * left * right;
          energy += left * left + right * right;
        }
      bool joint = std::abs(cross) > .62 * energy;
      h.mode = joint ? 1 : 0;
      h.extension = joint ? 2 : 0;
      if (joint)
        for (unsigned i = 0; i < units; i += 2)
          for (unsigned k = 0; k < 576; k++) {
            auto left = spectra[i][k], right = spectra[i + 1][k];
            spectra[i][k] = (left + right) * std::numbers::sqrt2 * .5;
            spectra[i + 1][k] = (left - right) * std::numbers::sqrt2 * .5;
          }
    }
    writeHeader(frame, h, br, padded);
    frame.put(reservoir.size(), h.mpeg1() ? 9 : 8);
    frame.zero(h.mpeg1() ? (h.channels == 1 ? 9 : 11) : h.channels);
    for (unsigned i = 0; i < units; i++) {
      auto &coeff = spectra[i];
      auto energy =
          std::inner_product(coeff.begin(), coeff.end(), coeff.begin(), 0.);
      weight[i] = std::pow(energy + 1e-20, .15);
      sum += weight[i];
    }
    for (unsigned i = 0; i < units; i++) {
      auto pool = available - unsigned(main.position());
      auto fraction =
          std::clamp(.35 / (units - i) + .65 * weight[i] / sum, 0., 1.);
      unsigned budget = std::min(
          4095u, i + 1 == units ? pool : unsigned(std::round(pool * fraction)));
      auto coded = quantize(h, spectra[i], budget);
      coded.emit(h, frame, main);
      sum -= weight[i];
    }
    expect(frame.position() == overhead * 8, "invalid MP3 side length");
    // Keep offsets rather than pointers so vector growth cannot invalidate
    // unfilled main-data slots. Side information is never part of this queue.
    auto offset = file.size();
    file.insert(file.end(), frame.bytes().begin(), frame.bytes().end());
    file.resize(offset + frameBytes, 0);
    for (unsigned j = overhead; j < frameBytes; j++)
      reservoir.push_back(offset + j);
    expect(main.bytes().size() <= reservoir.size(),
           "MP3 frame bit budget exceeded");
    for (auto byte : main.bytes()) {
      file[reservoir.front()] = byte;
      reservoir.pop_front();
    }
    while (reservoir.size() > (h.mpeg1() ? 511u : 255u))
      reservoir.pop_front();
  }
  expect(file.size() == total, "MP3 padding mismatch");
  return file;
}
} // namespace ye::mp3
namespace ye {
Bytes encodeMp3(const Audio &a, unsigned kbps) { return mp3::encode(a, kbps); }
} // namespace ye
