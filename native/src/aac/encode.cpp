#include "common.hpp"
namespace ye::aac {
namespace {
constexpr unsigned inf = 1u << 26;
constexpr unsigned nBands = 52;
unsigned symbol(const Book &book, const int *q) {
  int n = 0;
  for (unsigned j = 0; j < book.dimension; j++) {
    n = n * book.base +
        (book.offset ? q[j] + book.offset : std::min(std::abs(q[j]), 16));
  }
  return unsigned(n);
}
unsigned cost(const int *q, unsigned begin, unsigned end, unsigned cb) {
  const auto &book = books[cb];
  unsigned count = 0;
  for (auto i = begin; i < end; i += book.dimension) {
    auto sym = symbol(book, q + i);
    count += book.bits[sym];
    if (!book.offset)
      for (unsigned j = 0; j < book.dimension; j++) {
        auto mag = unsigned(std::abs(q[i + j]));
        if (mag)
          ++count;
        if (mag >= 16)
          count += 2 * unsigned(std::bit_width(mag)) - 5;
      }
  }
  return count;
}
void writeGroup(BitWriter &w, unsigned cb, const int *q) {
  const auto &book = books[cb];
  unsigned sym = symbol(book, q);
  w.put(book.codes[sym], book.bits[sym]);
  if (!book.offset) {
    for (unsigned j = 0; j < book.dimension; j++)
      if (q[j])
        w.put(q[j] < 0, 1);
    if (cb == 11)
      for (unsigned j = 0; j < 2; j++) {
        unsigned mag = unsigned(std::abs(q[j]));
        if (mag >= 16) {
          auto width = unsigned(std::bit_width(mag)) - 1;
          w.put((1u << (width - 4)) - 1, width - 4);
          w.put(0, 1);
          w.put(mag, width);
        }
      }
  }
}
struct Analysis {
  Spectrum power{};
  std::array<int, nBands> initial{}, minimum{};
  void analyzeBands(const Spectrum &x, Bands swb) {
    // Spread neighbouring energy and use a -96 dB floor, as in ye-codec-aac.
    std::array<double, nBands + 2> energy{};
    std::array<double, nBands> roots{}, peak{};
    unsigned n = unsigned(swb.size() - 1);
    for (unsigned b = 0; b < n; b++) {
      for (unsigned i = swb[b]; i < swb[b + 1]; i++) {
        auto a = std::abs(x[i]);
        energy[b + 1] += a * a;
        roots[b] += std::sqrt(a);
        peak[b] = std::max(peak[b], a);
        power[i] = std::copysign(std::sqrt(a * std::sqrt(a)), x[i]);
      }
    }
    const double line = 65536 * 512 * std::pow(10., -96. / 20.);
    for (unsigned b = 0; b < n; b++) {
      if (peak[b] == 0) {
        initial[b] = 255;
        continue;
      }
      double spread = energy[b + 1] + .4 * (energy[b] + energy[b + 2]);
      double floor = (swb[b + 1] - swb[b]) * line * line;
      double threshold = std::max(floor, spread / 1024.);
      double sf =
          100. + (8. / 3) * std::log2(threshold / (.1484776725 * roots[b]));
      minimum[b] = std::max(
          0, int(std::ceil(100 +
                           4 * std::log2(peak[b] / std::pow(8191., 4. / 3)))));
      initial[b] = std::clamp(int(std::round(sf)), minimum[b], 255);
    }
  }
};
struct Quantized {
  std::array<int, 1024> q{};
  std::array<int, nBands> sf{};
  std::array<unsigned, nBands> code{};
  std::array<std::array<unsigned, 12>, nBands> costs{};
  int gain = 100;
  unsigned high = 0;
  void quantize(const Analysis &a, Bands swb, int shift) {
    int last = -1;
    for (unsigned b = 0; b + 1 < swb.size(); b++) {
      int scale = std::clamp(a.initial[b] + shift, a.minimum[b], 255);
      auto begin = swb[b], end = swb[b + 1];
      if (last >= 0)
        scale = std::clamp(scale, last - 60, last + 60);
      double factor = std::exp2((100 - scale) * (.75 / 4));
      int peak = 0;
      for (unsigned i = begin; i < end; i++) {
        double val = std::clamp(a.power[i] * factor, -8191., 8191.);
        q[i] = int(std::round(val));
        peak = std::max(peak, std::abs(q[i]));
      }
      costs[b].fill(inf);
      if (!peak) {
        costs[b][0] = 0;
        continue;
      }
      if (last < 0)
        gain = scale;
      sf[b] = scale;
      last = scale;
      high = b + 1;
      for (unsigned cb = 1; cb < 12; cb++) {
        auto &book = books[cb];
        if (cb != 11 && peak >= book.base - book.offset)
          continue;
        costs[b][cb] = cost(q.data(), begin, end, cb);
      }
    }
  }
  // Dynamic programming chooses the complete sections, including the extra
  // length field required for runs of 31 or more scale factor bands.
  void choose(unsigned count) {
    struct Choice {
      unsigned bits = inf, from = 0, book = 0;
    };
    std::array<Choice, nBands + 1> best{};
    best[0].bits = 0;
    for (unsigned end = 1; end <= count; end++) {
      for (unsigned cb = 0; cb < 12; cb++) {
        unsigned sum = 9;
        for (unsigned b = end; b > 0;) {
          --b;
          if (costs[b][cb] == inf)
            break;
          sum += costs[b][cb] + ((end - b) % 31 ? 0 : 5);
          if (best[b].bits + sum < best[end].bits)
            best[end] = {best[b].bits + sum, b, cb};
        }
      }
    }
    for (unsigned end = count; end;) {
      auto c = best[end];
      std::fill(code.begin() + c.from, code.begin() + end, c.book);
      end = c.from;
    }
  }
  void write(BitWriter &w, Bands swb, unsigned count) {
    choose(count);
    for (unsigned b = 0; b < count;) {
      unsigned first = b;
      do {
        ++b;
      } while (b < count && code[b] == code[first]);
      w.put(code[first], 4);
      for (unsigned j = 0; j < (b - first) / 31; j++)
        w.put(31, 5);
      w.put((b - first) % 31, 5);
    }
    int last = gain;
    for (unsigned b = 0; b < count; b++) {
      if (!code[b])
        continue;
      auto delta = unsigned(sf[b] - last + 60);
      w.put(SCALEFACTOR_CODE[delta], SCALEFACTOR_BITS[delta]);
      last = sf[b];
    }
    w.zero(3); // pulse, TNS, gain
    for (unsigned b = 0; b < count; b++) {
      if (!code[b])
        continue;
      for (unsigned i = swb[b]; i < swb[b + 1]; i += books[code[b]].dimension)
        writeGroup(w, code[b], q.data() + i);
    }
  }
};
BitWriter attempt(const Analysis *analysis, unsigned channels, Bands swb,
                  int shift, bool midSide) {
  Quantized q[2];
  unsigned high = 0;
  for (unsigned c = 0; c < channels; c++) {
    q[c].quantize(analysis[c], swb, shift);
    high = std::max(high, q[c].high);
  }
  BitWriter w;
  auto window = [&]() {
    w.zero(4);
    w.put(high, 6);
    w.zero(1);
  };
  w.put(channels == 2, 3);
  w.zero(4);
  if (channels == 2) {
    w.put(1, 1);
    window();
    w.put(midSide ? 2 : 0, 2);
  }
  for (unsigned c = 0; c < channels; c++) {
    w.put(unsigned(q[c].gain), 8);
    if (channels == 1)
      window();
    q[c].write(w, swb, high);
  }
  return w;
}
Bytes frame(const Analysis *analysis, unsigned channels, Bands swb,
            size_t target, bool midSide) {
  BitWriter best;
  int lo = -100, hi = 255;
  while (lo <= hi) {
    int mid = lo + (hi - lo) / 2;
    auto w = attempt(analysis, channels, swb, mid, midSide);
    if (w.position() + 3 <= target * 8) {
      best = std::move(w);
      hi = mid - 1;
    } else
      lo = mid + 1;
  }
  expect(best.position() != 0, "AAC bitrate too low");
  // Fill to byte budget without assuming that the last element was aligned.
  while (best.position() + 10 <= target * 8 &&
         (best.position() + 3 + 7) / 8 < target) {
    auto avail = target * 8 - best.position() - 3;
    auto count = std::min<size_t>(269, (avail - 7) / 8);
    if (count > 14)
      count = std::min<size_t>(269, (avail - 15) / 8);
    best.put(6, 3);
    if (count > 14) {
      best.put(15, 4);
      best.put(count - 14, 8);
    } else
      best.put(count, 4);
    best.zero(count * 8);
  }
  best.put(7, 3);
  best.align();
  return best.take();
}
} // namespace
} // namespace ye::aac
namespace ye {
AacEncoder::AacEncoder(AacConfig config, unsigned kbps)
    : config_(config), kbps_(kbps) {
  aac::index(config);
  detail::expect(kbps >= 8 && kbps <= 1024, "invalid AAC bitrate");
}
Bytes AacEncoder::encode(std::span<const float> input) {
  auto channels = config_.channels;
  detail::expect(input.size() <= 1024u * channels &&
                     input.size() % channels == 0,
                 "invalid AAC frame length");
  aac::Analysis analysis[2];
  std::array<aac::Spectrum, 2> current{};
  auto swb = aac::bands(aac::index(config_));
  for (size_t i = 0; i < input.size(); i++) {
    detail::expect(std::isfinite(input[i]), "invalid PCM input");
    current[i % channels][i / channels] =
        std::clamp(double(input[i]), -1., 1.) * 65536.;
  }
  std::array<aac::Spectrum, 2> spectra{};
  for (unsigned c = 0; c < channels; c++)
    spectra[c] = aac::analyze(previous_[c], current[c]);
  // Use a shared M/S mask when it substantially reduces energy in one
  // channel. This also covers anticorrelated transients and duplicated mono.
  bool midSide = false;
  if (channels == 2) {
    double cross = 0, energy = 0;
    for (size_t i = 0; i < 1024; i++) {
      auto l = spectra[0][i], r = spectra[1][i];
      cross += l * r;
      energy += l * l + r * r;
    }
    midSide = std::abs(cross) > .38 * energy;
    if (midSide)
      for (size_t i = 0; i < 1024; i++) {
        auto l = spectra[0][i], r = spectra[1][i];
        spectra[0][i] = .5 * (l + r);
        spectra[1][i] = .5 * (l - r);
      }
  }
  for (unsigned c = 0; c < channels; c++)
    analysis[c].analyzeBands(spectra[c], swb);
  auto total = uint64_t(kbps_) * 128000 + remainder_;
  // 6144 bits/channel is the per-block limit. Account for ADTS in the budget.
  auto bytes =
      std::clamp<size_t>(total / config_.rate, 16, 768u * channels + 7);
  auto result = aac::frame(analysis, channels, swb, bytes - 7, midSide);
  previous_ = current;
  remainder_ = total % config_.rate;
  return result;
}
} // namespace ye
