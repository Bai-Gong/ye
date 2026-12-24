#include "common.hpp"
#include <algorithm>
#include <cstring>
#include <vector>
namespace ye::mp3 {
namespace {
struct Granule {
  unsigned length = 0, pairs = 0, gain = 0, compress = 0, type = 0, table[3]{},
           subgain[3]{}, edge1 = 0, edge2 = 0;
  bool mixed = false, pre = false, scale = false, quads = false;
  unsigned longCount(const Header &h) const {
    return type != 2 ? 22 : mixed ? (h.mpeg1() ? 8 : 6) : 0;
  }
  unsigned shortStart() const { return type != 2 ? 13 : mixed ? 3 : 0; }
  void read(BitReader &r, const Header &h, unsigned ch) {
    length = r.get(12);
    pairs = r.get(9);
    gain = r.get(8);
    compress = r.get(h.mpeg1() ? 4 : 9);
    expect(pairs <= 288, "invalid Layer III pair count");
    auto offsets = h.bands();
    if (r.get(1)) {
      type = r.get(2);
      expect(type != 0, "invalid MP3 window");
      mixed = r.get(1) != 0;
      table[0] = r.get(5);
      table[1] = r.get(5);
      for (auto &v : subgain)
        v = r.get(3);
      edge1 = type == 2 && !mixed ? 3 * h.shortBands()[3] : offsets[8];
      edge2 = 576;
    } else {
      for (auto &t : table)
        t = r.get(5);
      unsigned first = r.get(4) + 1, second = first + r.get(3) + 1;
      edge1 = offsets[first];
      edge2 = offsets[std::min(22u, second)];
    }
    pre = h.mpeg1() ? r.get(1) != 0
                    : compress >= 500 && !(ch == 1 && h.intensity());
    scale = r.get(1) != 0;
    quads = r.get(1) != 0;
  }
};
struct Factors {
  struct Factor {
    unsigned value = 0, illegal = 0;
  };
  Factor full[22]{}, shorter[3][13]{};
  void read(BitReader &r, const Header &h, const Granule &g, unsigned reuse,
            bool intensity) {
    auto get = [&](unsigned n) { return Factor{r.get(n), (1u << n) - 1}; };
    if (h.mpeg1()) {
      auto bits = SCALEFAC_COMPRESS_V1[g.compress];
      if (g.type == 2) {
        if (g.mixed)
          for (unsigned i = 0; i < 8; i++)
            full[i] = get(bits[0]);
        for (unsigned i = g.shortStart(); i < 12; i++)
          for (auto &w : shorter)
            w[i] = get(bits[i >= 6]);
      } else {
        constexpr unsigned start[] = {0, 6, 11, 16, 21};
        for (unsigned i = 0; i < 4; i++)
          if (!(reuse & (8 >> i)))
            for (unsigned j = start[i]; j < start[i + 1]; j++)
              full[j] = get(bits[i >= 2]);
      }
      return;
    }
    // Lower sampling frequencies use four groups with block-dependent lengths.
    unsigned v = intensity ? g.compress / 2 : g.compress;
    unsigned group;
    std::array<unsigned, 4> widths{};
    if (intensity) {
      if (v < 180) {
        group = 3;
        widths = {v / 36, v % 36 / 6, v % 6, 0};
      } else if (v < 244) {
        v -= 180;
        group = 4;
        widths = {v / 16, v % 16 / 4, v % 4, 0};
      } else {
        v -= 244;
        group = 5;
        widths = {v / 3, v % 3, 0, 0};
      }
    } else {
      if (v < 400) {
        group = 0;
        widths = {v / 80, v / 16 % 5, v % 16 / 4, v % 4};
      } else if (v < 500) {
        v -= 400;
        group = 1;
        widths = {v / 20, v / 4 % 5, v % 4, 0};
      } else {
        v -= 500;
        group = 2;
        widths = {v / 3, v % 3, 0, 0};
      }
    }
    auto sizes = NR_OF_SFB_BLOCK[group][g.type != 2 ? 0 : g.mixed ? 2 : 1];
    unsigned count = 0, split = g.longCount(h);
    for (unsigned i = 0; i < 4; i++)
      for (unsigned j = 0; j < sizes[i]; j++, count++) {
        auto v = get(widths[i]);
        if (count < split)
          full[count] = v;
        else {
          auto index = count - split;
          auto band = g.shortStart() + index / 3;
          expect(band < 13, "invalid MP3 scalefactor group");
          shorter[index % 3][band] = v;
        }
      }
  }
};
struct Tree {
  struct Node {
    unsigned next[2]{};
    int symbol = -1;
  };
  std::vector<Node> nodes{Node{}};
  explicit Tree(const Book &book) {
    for (unsigned i = 0; i < book.dim * book.dim; i++) {
      unsigned at = 0;
      for (unsigned k = book.lengths[i]; k > 0; k--) {
        auto bit = (book.codes[i] >> (k - 1)) & 1;
        if (!nodes[at].next[bit]) {
          nodes[at].next[bit] = unsigned(nodes.size());
          nodes.emplace_back();
        }
        at = nodes[at].next[bit];
      }
      nodes[at].symbol = int(i);
    }
  }
  int read(BitReader &r, size_t end) const {
    unsigned i = 0;
    while (nodes[i].symbol < 0) {
      if (r.position() >= end)
        return -1;
      i = nodes[i].next[r.get(1)];
      expect(i, "invalid Layer III entropy code");
    }
    return nodes[i].symbol;
  }
};
const Tree &tree(unsigned id) {
  static const auto trees = [] {
    std::vector<Tree> result;
    for (auto &book : books)
      result.emplace_back(book);
    return result;
  }();
  return trees[id];
}
void unpack(BitReader &r, const Granule &g, size_t end, int (&q)[576]) {
  unsigned i = 0;
  for (; i < g.pairs * 2; i += 2) {
    unsigned id = g.table[i < g.edge1 ? 0 : i < g.edge2 ? 1 : 2];
    if (!id)
      continue;
    auto &book = books[id];
    expect(book.dim, "reserved MP3 codebook");
    int sym = tree(id).read(r, end);
    expect(sym >= 0, "truncated MP3 pair");
    auto get = [&](unsigned v) {
      if (book.extra && v == 15)
        v += r.get(book.extra);
      return v && r.get(1) ? -int(v) : int(v);
    };
    q[i] = get(unsigned(sym) / book.dim);
    q[i + 1] = get(unsigned(sym) % book.dim);
    expect(r.position() <= end, "pair exceeds granule length");
  }
  auto &quad = tree(g.quads ? 33 : 32);
  for (; i <= 572 && r.position() < end; i += 4) {
    auto bits = quad.read(r, end);
    if (bits < 0 || r.position() + size_t(std::popcount(unsigned(bits))) > end)
      break;
    for (unsigned b = 0; b < 4; b++)
      if (bits & (8 >> b))
        q[i + b] = r.get(1) ? -1 : 1;
  }
  r.position(end);
}
Lines spectrum(BitReader &r, const Header &h, const Granule &g, Factors &sf,
               unsigned reuse, bool intensity) {
  expect(g.length <= r.remaining(), "MP3 main data missing");
  size_t end = r.position() + g.length;
  sf.read(r, h, g, reuse, intensity);
  expect(r.position() <= end, "MP3 scale factors too long");
  int q[576]{};
  unpack(r, g, end, q);
  static const auto powers = [] {
    std::array<double, 8207> result{};
    for (unsigned i = 1; i < result.size(); i++)
      result[i] = std::pow(i, 4. / 3.);
    return result;
  }();
  Lines v{};
  auto scale = [&](unsigned factor, unsigned window) {
    return std::exp2(
        (double(g.gain) - 210 - 8 * window - (g.scale ? 4 : 2) * factor) * .25);
  };
  auto sample = [&](int x, double factor) {
    return powers[size_t(std::abs(x))] * (x < 0 ? -factor : factor);
  };
  auto full = h.bands(), small = h.shortBands();
  for (unsigned i = 0; i < g.longCount(h); i++) {
    auto m = scale(sf.full[i].value + (g.pre ? PRETAB[i] : 0), 0);
    for (unsigned j = full[i]; j < full[i + 1]; j++)
      v[j] = sample(q[j], m);
  }
  for (unsigned i = g.shortStart(); i < 13; i++) {
    auto n = small[i + 1] - small[i];
    for (unsigned w = 0; w < 3; w++) {
      auto m = scale(sf.shorter[w][i].value, g.subgain[w]);
      for (unsigned j = 0; j < n; j++)
        v[3 * (small[i] + j) + w] = sample(q[3 * small[i] + w * n + j], m);
    }
  }
  return v;
}
void stereo(const Header &h, const Granule &g, const Factors &sf, Lines &l,
            Lines &r) {
  if (!h.ms() && !h.intensity())
    return;
  auto nonzero = [&](unsigned begin, unsigned end, unsigned step) {
    for (unsigned i = begin; i < end; i += step)
      if (r[i] != 0)
        return true;
    return false;
  };
  auto band = [&](bool &seen, unsigned first, unsigned end, unsigned step,
                  Factors::Factor f) {
    seen |= nonzero(first, end, step);
    bool pan = h.intensity() && !seen &&
               (h.mpeg1() ? f.value < 7 : f.value != f.illegal && f.value < 32);
    if (pan) {
      double a = 1, b = 1;
      if (h.mpeg1()) {
        double angle = f.value * pi / 12;
        a = std::sin(angle) / (std::sin(angle) + std::cos(angle));
        b = 1 - a;
      } else {
        auto attenuation =
            std::exp2((g.compress & 1 ? -.5 : -.25) * ((f.value + 1) / 2));
        if (f.value & 1)
          a = attenuation;
        else
          b = attenuation;
      }
      for (unsigned i = first; i < end; i += step) {
        r[i] = l[i] * b;
        l[i] *= a;
      }
    } else if (h.ms()) {
      constexpr auto factor = std::numbers::sqrt2 / 2;
      for (unsigned i = first; i < end; i += step) {
        auto m = l[i], s = r[i];
        l[i] = (m + s) * factor;
        r[i] = (m - s) * factor;
      }
    }
  };
  bool any = false;
  Factors::Factor middle{h.mpeg1() ? 3u : 0u, 255};
  auto full = h.bands(), small = h.shortBands();
  for (unsigned w = 0; w < 3; w++) {
    bool found = false;
    for (unsigned i = 13; i-- > g.shortStart();) {
      auto val = sf.shorter[w][i];
      if (i == 12)
        val = nonzero(3 * small[i - 1] + w, 3 * small[i], 3)
                  ? middle
                  : sf.shorter[w][i - 1];
      band(found, 3 * small[i] + w, 3 * small[i + 1], 3, val);
    }
    any |= found;
  }
  for (unsigned i = g.longCount(h); i-- > 0;) {
    auto val = sf.full[i];
    if (i == 21)
      val = nonzero(full[20], full[21], 1) ? middle : sf.full[20];
    band(any, full[i], full[i + 1], 1, val);
  }
}
struct Synth {
  double history[32][18]{};
  double fifo[1024]{};
  unsigned head = 0;
  void decode(const Header &h, const Granule &g, Lines &v, float *dst) {
    auto &m = matrices();
    auto longBands = g.type != 2 ? 32u
                     : g.mixed   ? (h.rate == 8000 ? 4u : 2u)
                                 : 0u;
    alias(v, longBands, false);
    double hybrid[18][32]{};
    for (unsigned band = 0; band < 32; band++) {
      double sum[36]{};
      auto src = v.data() + 18 * band;
      auto type = g.type == 2 && band < longBands ? 0 : g.type;
      if (type == 2) {
        for (unsigned w = 0; w < 3; w++)
          for (unsigned i = 0; i < 12; i++)
            for (unsigned k = 0; k < 6; k++)
              sum[6 + w * 6 + i] += m.shortBlock[i][k] * src[k * 3 + w];
      } else {
        for (unsigned i = 0; i < 36; i++)
          for (unsigned k = 0; k < 18; k++)
            sum[i] += m.block[type][i][k] * src[k];
      }
      for (unsigned i = 0; i < 18; i++) {
        hybrid[i][band] =
            (history[band][i] + sum[i]) * ((i & band & 1) ? -1 : 1);
        history[band][i] = sum[18 + i];
      }
    }
    for (unsigned i = 0; i < 18; i++) {
      head = (head + 960) & 1023;
      for (unsigned j = 0; j < 64; j++) {
        double sum = 0;
        for (unsigned b = 0; b < 32; b++)
          sum += m.synthesis[j][b] * hybrid[i][b];
        fifo[head + j] = sum;
      }
      for (unsigned k = 0; k < 32; k++) {
        double sum = 0;
        for (unsigned j = 0; j < 8; j++) {
          sum += fifo[(head + 128 * j + k) & 1023] * SYNTH_D[64 * j + k];
          sum +=
              fifo[(head + 128 * j + 96 + k) & 1023] * SYNTH_D[64 * j + 32 + k];
        }
        dst[(i * 32 + k) * h.channels] = float(sum);
      }
    }
  }
};
} // namespace
Audio decode(ByteView data, size_t budget) {
  auto [body, info] = scan(data);
  expect(info.frames <= budget / info.channels, "MP3 exceeds sample budget");
  auto samples = info.frames + info.delay + info.padding;
  expect(samples <= SIZE_MAX / sizeof(float) / info.channels, "MP3 too large");
  Audio output{info.rate, info.channels,
               std::vector<float>(size_t(samples) * info.channels)};
  size_t pos = 0;
  Synth synth[2];
  Bytes reservoir;
  while (!body.empty()) {
    auto h = header(body);
    auto frame = body.first(h.bytes);
    body = body.subspan(h.bytes);
    BitReader side(frame.subspan(4 + h.crc, h.side()));
    auto borrow = side.get(h.mpeg1() ? 9 : 8);
    side.skip(h.mpeg1() ? (h.channels == 1 ? 5 : 3) : h.channels);
    unsigned scfsi[2]{};
    if (h.mpeg1())
      for (unsigned c = 0; c < h.channels; c++)
        scfsi[c] = side.get(4);
    Granule gr[2][2]{};
    for (unsigned i = 0; i < (h.mpeg1() ? 2 : 1); i++)
      for (unsigned c = 0; c < h.channels; c++)
        gr[i][c].read(side, h, c);
    expect(borrow <= reservoir.size(), "missing MP3 bit reservoir");
    auto start = reservoir.size() - borrow;
    auto payload = frame.subspan(4 + h.crc + h.side());
    reservoir.insert(reservoir.end(), payload.begin(), payload.end());
    BitReader bits(ByteView(reservoir).subspan(start));
    Factors sf[2]{};
    for (unsigned i = 0; i < (h.mpeg1() ? 2 : 1); i++) {
      Lines v[2]{};
      for (unsigned c = 0; c < h.channels; c++)
        v[c] = spectrum(bits, h, gr[i][c], sf[c], i ? scfsi[c] : 0,
                        c == 1 && h.intensity());
      if (h.channels == 2)
        stereo(h, gr[i][1], sf[1], v[0], v[1]);
      for (unsigned c = 0; c < h.channels; c++)
        synth[c].decode(h, gr[i][c], v[c], output.samples.data() + pos + c);
      pos += 576 * h.channels;
    }
    if (reservoir.size() > 511)
      reservoir.erase(reservoir.begin(), reservoir.end() - 511);
  }
  size_t count = size_t(info.frames) * info.channels;
  if (info.delay)
    std::memmove(output.samples.data(),
                 output.samples.data() + size_t(info.delay) * info.channels,
                 sizeof(float) * count);
  output.samples.resize(count);
  return output;
}
} // namespace ye::mp3
namespace ye {
Audio decodeMp3(ByteView file, size_t budget) {
  return mp3::decode(file, budget);
}
} // namespace ye
