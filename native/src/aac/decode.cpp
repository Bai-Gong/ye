#include "common.hpp"
#include <limits>
namespace ye::aac {
namespace {
class Huffman {
  struct Node {
    unsigned next[2]{};
    int symbol = -1;
  };
  std::vector<Node> tree{Node{}};

public:
  template <class Code> void build(const Code *codes, ByteView lengths) {
    for (unsigned i = 0; i < lengths.size(); i++) {
      unsigned node = 0;
      for (unsigned j = lengths[i]; j > 0; j--) {
        auto bit = (unsigned(codes[i]) >> (j - 1)) & 1;
        if (!tree[node].next[bit]) {
          tree[node].next[bit] = unsigned(tree.size());
          tree.emplace_back();
        }
        node = tree[node].next[bit];
      }
      tree[node].symbol = int(i);
    }
  }
  int read(BitReader &r) const {
    unsigned n = 0;
    while (tree[n].symbol < 0) {
      n = tree[n].next[r.get(1)];
      expect(n != 0, "invalid AAC Huffman code");
    }
    return tree[n].symbol;
  }
};
const auto huff = [] {
  std::array<Huffman, 12> h;
  h[0].build(SCALEFACTOR_CODE, SCALEFACTOR_BITS);
  for (unsigned i = 1; i < 12; i++)
    h[i].build(books[i].codes.data(), books[i].bits);
  return h;
}();
struct Windows {
  unsigned sequence{}, groups = 1, count{}, maxTns{};
  bool shape{};
  std::array<unsigned, 8> lengths{1};
  Bands swb;
  bool small() const { return sequence == 2; }
  template <class Visit> void each(Visit visit) const {
    for (unsigned g = 0, base = 0; g < groups; g++) {
      for (unsigned b = 0; b < count; b++) {
        for (unsigned w = 0; w < lengths[g]; w++) {
          unsigned offset = base + w * swb.back();
          visit(g * count + b, offset + swb[b], offset + swb[b + 1]);
        }
      }
      base += lengths[g] * swb.back();
    }
  }
};
Windows readWindows(BitReader &r, unsigned rate) {
  Windows w;
  expect(!r.get(1), "invalid reserved bit in AAC window");
  w.sequence = r.get(2);
  w.shape = r.get(1) != 0;
  w.count = r.get(w.small() ? 4 : 6);
  w.swb = bands(rate, w.small());
  expect(w.count < w.swb.size(), "invalid AAC scalefactor band count");
  w.maxTns = std::min(w.count, unsigned(w.small() ? TNS_MAX_BANDS_128[rate]
                                                  : TNS_MAX_BANDS_1024[rate]));
  if (w.small()) {
    for (int i = 0; i < 7; i++) {
      if (!r.get(1))
        ++w.groups;
      w.lengths[w.groups - 1]++;
    }
  } else
    expect(!r.get(1), "AAC prediction is not supported");
  return w;
}
struct Filter {
  unsigned begin, end, order;
  bool reverse;
  std::array<double, 12> lpc{};
  void apply(Spectrum &s) const {
    for (unsigned j = 0; j < end - begin; j++) {
      auto i = reverse ? end - 1 - j : begin + j;
      for (unsigned k = 1; k <= std::min(order, j); k++) {
        s[i] -= s[reverse ? i + k : i - k] * lpc[k - 1];
      }
    }
  }
};
std::vector<Filter> readTns(BitReader &r, const Windows &w) {
  const float *maps[] = {TNS_MAP_0_3, TNS_MAP_0_4, TNS_MAP_1_3, TNS_MAP_1_4};
  std::vector<Filter> out;
  for (unsigned win = 0; win < (w.small() ? 8u : 1u); win++) {
    unsigned n = r.get(w.small() ? 1 : 2);
    if (!n)
      continue;
    auto resolution = r.get(1), top = unsigned(w.swb.size() - 1);
    auto pos = [&](unsigned band) {
      return win * w.swb.back() + w.swb[std::min(w.maxTns, band)];
    };
    while (n--) {
      unsigned len = r.get(w.small() ? 4 : 6), order = r.get(w.small() ? 3 : 5);
      expect(order <= (w.small() ? 7u : 12u), "invalid AAC TNS order");
      unsigned end = pos(top);
      top -= std::min(len, top);
      if (!order)
        continue;
      Filter f{pos(top), end, order, r.get(1) != 0};
      auto compressed = r.get(1);
      const float *map = maps[compressed * 2 + resolution];
      for (unsigned i = 0; i < order; i++) {
        auto k = -map[r.get(3 + resolution - compressed)];
        auto old = f.lpc;
        for (unsigned j = 0; j < i; j++)
          f.lpc[j] += k * old[i - 1 - j];
        f.lpc[i] = k;
      }
      out.push_back(f);
    }
  }
  return out;
}
void readGroup(BitReader &r, unsigned cb, int *q) {
  const auto &book = books[cb];
  int n = huff[cb].read(r);
  for (auto i = book.dimension; i > 0; i--) {
    q[i - 1] = n % book.base - book.offset;
    n /= book.base;
  }
  if (!book.offset)
    for (unsigned i = 0; i < book.dimension; i++)
      if (q[i] && r.get(1))
        q[i] = -q[i];
  if (cb == 11)
    for (unsigned i = 0; i < 2; i++) {
      if (std::abs(q[i]) == 16) {
        unsigned width = 4;
        while (r.get(1))
          expect(++width <= 12, "invalid AAC escape length");
        q[i] = (q[i] < 0 ? -1 : 1) * int((1u << width) + r.get(width));
      }
    }
}
struct Channel {
  Windows win;
  std::array<unsigned, 128> cb{};
  std::array<double, 128> scale{};
  Spectrum coeffs{};
  std::vector<Filter> tns;
  void sections(BitReader &r) {
    unsigned width = win.small() ? 3 : 5, escape = (1u << width) - 1;
    for (unsigned group = 0; group < win.groups; group++) {
      unsigned end = (group + 1) * win.count;
      for (unsigned b = group * win.count; b < end;) {
        unsigned book = r.get(4), len = 0;
        expect(book != 12, "reserved AAC codebook");
        for (unsigned part = escape; part == escape;) {
          part = r.get(width);
          len += part;
          expect(len <= end - b, "bad AAC section length");
        }
        expect(len > 0, "empty AAC section");
        std::fill_n(cb.begin() + b, len, book);
        b += len;
      }
    }
  }
  void factors(BitReader &r, int gain, bool right) {
    auto delta = [&]() { return huff[0].read(r) - 60; };
    int intensity = 0, noise = gain - 90;
    bool first = true;
    for (unsigned b = 0; b < win.count * win.groups; b++) {
      if (!cb[b])
        continue;
      int exponent;
      if (cb[b] == 13) {
        noise += first ? int(r.get(9)) - 256 : delta();
        first = false;
        exponent = std::clamp(noise, -100, 155);
      } else if (cb[b] >= 14) {
        expect(right, "AAC intensity stereo without right channel");
        intensity += delta();
        exponent = -std::clamp(intensity, -155, 100);
      } else {
        gain += delta();
        expect(gain >= 0 && gain <= 255, "invalid AAC scalefactor");
        exponent = gain - 100;
      }
      scale[b] = std::exp2(exponent * .25);
    }
  }
  void read(BitReader &r, unsigned rate, const Windows *shared, uint32_t &noise,
            bool right = false) {
    auto gain = int(r.get(8));
    win = shared ? *shared : readWindows(r, rate);
    sections(r);
    factors(r, gain, right);
    std::array<unsigned, 4> positions{}, amplitudes{};
    unsigned pulses = 0;
    if (r.get(1)) {
      expect(!win.small(), "pulse in short window");
      pulses = r.get(2) + 1;
      unsigned band = r.get(6);
      expect(band < win.count, "invalid AAC pulse band");
      unsigned p = win.swb[band];
      for (unsigned i = 0; i < pulses; i++) {
        p += r.get(5);
        expect(p < win.swb[win.count], "invalid AAC pulse offset");
        positions[i] = p;
        amplitudes[i] = r.get(4);
      }
    }
    if (r.get(1))
      tns = readTns(r, win);
    if (r.get(1)) {
      auto maxBand = r.get(2);
      auto windows = win.small() ? 8u : (win.sequence ? 2u : 1u);
      for (unsigned b = 0; b < maxBand; b++)
        for (unsigned w = 0; w < windows; w++) {
          auto width =
              (windows == 2 && !w)
                  ? 4u
                  : ((win.sequence == 0 || win.sequence == 3) ? 5u : 2u);
          r.skip(r.get(3) * (4 + width));
        }
    }
    std::array<int, 1024> q{};
    win.each([&](unsigned b, unsigned start, unsigned end) {
      if (cb[b] == 13) {
        double energy = 0;
        for (auto i = start; i < end; i++) {
          noise ^= noise << 13;
          noise ^= noise >> 17;
          noise ^= noise << 5;
          coeffs[i] = double(std::bit_cast<int32_t>(noise)) / 2147483648.;
          energy += coeffs[i] * coeffs[i];
        }
        auto gain = scale[b] / std::sqrt(energy);
        for (auto i = start; i < end; i++)
          coeffs[i] *= gain;
      } else if (cb[b] >= 1 && cb[b] <= 11) {
        auto dim = books[cb[b]].dimension;
        expect((end - start) % dim == 0, "misaligned AAC group");
        for (auto i = start; i < end; i += dim)
          readGroup(r, cb[b], q.data() + i);
        for (unsigned j = 0; j < pulses; j++) {
          auto pos = positions[j];
          if (pos >= start && pos < end)
            q[pos] += (q[pos] > 0 ? 1 : -1) * int(amplitudes[j]);
        }
        for (auto i = start; i < end; i++) {
          if (q[i])
            coeffs[i] = q[i] * std::cbrt(double(std::abs(q[i]))) * scale[b];
        }
      }
    });
  }
};
void pair(BitReader &r, unsigned rate, Channel &l, Channel &right,
          uint32_t &noise) {
  std::array<bool, 128> ms{};
  Windows shared;
  const bool common = r.get(1) != 0;
  if (common) {
    shared = readWindows(r, rate);
    auto mode = r.get(2);
    expect(mode != 3, "reserved AAC stereo mode");
    for (unsigned i = 0; i < shared.groups * shared.count; i++)
      ms[i] = mode == 2 || (mode == 1 && r.get(1));
  }
  l.read(r, rate, common ? &shared : nullptr, noise);
  right.read(r, rate, common ? &shared : nullptr, noise, true);
  right.win.each([&](unsigned b, unsigned start, unsigned end) {
    double sign = (right.cb[b] == 14 ? -1. : 1.) * (ms[b] ? -1. : 1.);
    for (auto i = start; i < end; i++) {
      auto &mid = l.coeffs[i];
      auto &side = right.coeffs[i];
      if (right.cb[b] >= 14)
        side = mid * right.scale[b] * sign;
      else if (ms[b] && l.cb[b] == 13 && right.cb[b] == 13)
        side = mid * (right.scale[b] / l.scale[b]);
      else if (ms[b] && l.cb[b] < 13 && right.cb[b] < 13) {
        double left = mid + side;
        side = mid - side;
        mid = left;
      }
    }
  });
}
void parse(ByteView raw, AacConfig c, Channel *ch, uint32_t &noise) {
  BitReader r(raw);
  const unsigned rate = index(c);
  unsigned n = 0;
  while (true) {
    auto type = r.get(3);
    if (type == 7)
      break;
    if (type != 6)
      r.skip(4);
    if (type == 0 || type == 3) {
      expect(n < c.channels, "unexpected AAC channel");
      ch[n++].read(r, rate, nullptr, noise);
    } else if (type == 1) {
      expect(!n && c.channels == 2, "unexpected AAC channel pair");
      pair(r, rate, ch[0], ch[1], noise);
      n = 2;
    } else if (type == 4) {
      auto align = r.get(1);
      auto count = r.get(8);
      if (count == 255)
        count += r.get(8);
      if (align)
        r.align();
      r.skip(count * 8);
    } else if (type == 6) {
      auto count = r.get(4);
      if (count == 15)
        count = 14 + r.get(8);
      if (count) {
        auto extension = r.peek(4);
        expect(extension != 13 && extension != 14, "unsupported HE-AAC");
        r.skip(count * 8);
      }
    } else
      throw std::invalid_argument(
          "unsupported AAC coupling or program element");
  }
  expect(n == c.channels, "missing AAC channel");
}
} // namespace
} // namespace ye::aac
namespace ye {
AacDecoder::AacDecoder(AacConfig config) : config_(config) {
  aac::index(config);
}
Audio AacDecoder::decode(ByteView raw) {
  aac::Channel channels[2];
  auto noise = noise_;
  aac::parse(raw, config_, channels, noise);
  Audio block{config_.rate, config_.channels,
              std::vector<float>(1024u * config_.channels)};
  auto tails = tail_;
  for (unsigned c = 0; c < block.channels; c++) {
    auto &ch = channels[c];
    for (auto &filter : ch.tns)
      filter.apply(ch.coeffs);
    auto samples = aac::synthesize(ch.coeffs, ch.win.sequence, previous_[c],
                                   ch.win.shape, tails[c]);
    for (unsigned i = 0; i < samples.size(); i++) {
      detail::expect(std::isfinite(samples[i]) &&
                         std::abs(samples[i]) <=
                             std::numeric_limits<float>::max() &&
                         std::isfinite(tails[c][i]),
                     "invalid AAC sample");
      block.samples[i * block.channels + c] = float(samples[i]);
    }
  }
  tail_ = tails;
  noise_ = noise;
  for (unsigned c = 0; c < block.channels; c++)
    previous_[c] = channels[c].win.shape;
  return block;
}
} // namespace ye
