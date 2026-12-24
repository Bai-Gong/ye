#include "motion.hpp"
namespace ye::avc {
namespace {
struct Region {
  int x = 0, y = 0, w = 4, h = 4;
  template <class F> void each(F f) const {
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++)
        f(j * 4 + i);
  }
};
struct Group {
  Region area;
  int width = 4, height = 4;
  unsigned mask = 1; // list 0, list 1, both, or 0 for B_Direct
};
int ref(const Motion *m, unsigned list) { return m ? m->ref[list] : -2; }
int16_t median(int16_t a, int16_t b, int16_t c) {
  return std::clamp(c, std::min(a, b), std::max(a, b));
}
struct Grid {
  const Neighbors &nb;
  const Motion *local[16]{};
  const Motion *get(int x, int y) const {
    if (y < 0) {
      if (x < 0)
        return nb.corner ? &nb.corner->motion[15] : nullptr;
      if (x == 4)
        return nb.right ? &nb.right->motion[12] : nullptr;
      return nb.above ? &nb.above->motion[12 + x] : nullptr;
    }
    if (x < 0)
      return nb.left ? &nb.left->motion[4 * y + 3] : nullptr;
    if (x == 4)
      return nullptr;
    return local[y * 4 + x];
  }
  Mv predict(const Region &reg, unsigned list, int which) const {
    auto [x, y, w, h] = reg;
    auto a = get(x - 1, y), b = get(x, y - 1), c = get(x + w, y - 1);
    if (!c)
      c = get(x - 1, y - 1);
    auto same = [&](const Motion *m) { return ref(m, list) == which; };
    if (w == 4 && h == 2) {
      auto p = y == 0 ? b : a;
      if (same(p))
        return p->mv[list];
    }
    if (w == 2 && h == 4) {
      auto p = x == 0 ? a : c;
      if (same(p))
        return p->mv[list];
    }
    if (same(a) + same(b) + same(c) == 1)
      return (same(a) ? a : same(b) ? b : c)->mv[list];
    if (!b && !c && a)
      return a->mv[list];
    Mv u = a ? a->mv[list] : Mv{}, v = b ? b->mv[list] : Mv{},
       t = c ? c->mv[list] : Mv{};
    return {median(u.x, v.x, t.x), median(u.y, v.y, t.y)};
  }
};
unsigned subType(SliceDecoder &d, bool b) {
  if (!d.cabac)
    return d.r.ue(b ? 12 : 3);
  auto &c = *d.cabac;
  if (!b) {
    if (c.bin(21))
      return 0;
    if (!c.bin(22))
      return 1;
    return c.bin(23) ? 2 : 3;
  }
  if (!c.bin(36))
    return 0;
  if (!c.bin(37))
    return 1 + c.bin(39);
  unsigned type = 3;
  if (c.bin(38)) {
    if (c.bin(39))
      return 11 + c.bin(39);
    type += 4;
  }
  type += 2 * c.bin(39);
  return type + c.bin(39);
}
unsigned groups(SliceDecoder &d, unsigned code, bool b, Group *out) {
  if ((!b && code >= 3) || (b && code == 22)) {
    for (int i = 0; i < 4; i++) {
      unsigned sub = subType(d, b);
      Group &g = out[i];
      g.area = {2 * (i % 2), 2 * (i / 2), 2, 2};
      if (!b) {
        g.width = sub >= 2 ? 1 : 2;
        g.height = sub % 2 ? 1 : 2;
      } else {
        g.mask = sub <= 3 ? sub : sub <= 9 ? (sub - 4) / 2 + 1 : sub - 9;
        g.width = sub <= 3 ? 2 : sub >= 10 ? 1 : sub % 2 ? 1 : 2;
        g.height = sub <= 3 ? 2 : sub >= 10 ? 1 : sub % 2 ? 2 : 1;
      }
    }
    return 4;
  }
  if ((!b && code == 0) || (b && code < 4)) {
    out[0].mask = b ? code : 1;
    return 1;
  }
  bool horizontal = b ? code % 2 == 0 : code == 1;
  int w = horizontal ? 4 : 2, h = horizontal ? 2 : 4;
  static constexpr unsigned pair[9][2] = {
      {1, 1}, {2, 2}, {1, 2}, {2, 1}, {1, 3}, {2, 3}, {3, 1}, {3, 2}, {3, 3}};
  for (int i = 0; i < 2; i++)
    out[i] = {{horizontal ? 0 : 2 * i, horizontal ? 2 * i : 0, w, h},
              w,
              h,
              b ? pair[(code - 4) / 2][i] : 1u};
  return 2;
}
unsigned readReference(SliceDecoder &d, const Grid &grid, const Region &reg,
                       unsigned list) {
  auto n = d.header.refs[list];
  expect(n, "H264: empty list");
  if (n == 1)
    return 0;
  if (!d.cabac)
    return n == 2 ? !d.r.bit() : d.r.ue(n - 1);
  auto inc = [&](const Motion *m) {
    return m && !m->direct && m->ref[list] > 0;
  };
  unsigned ctx = unsigned(inc(grid.get(reg.x - 1, reg.y))) +
                 2u * inc(grid.get(reg.x, reg.y - 1));
  unsigned refId = 0;
  while (d.cabac->bin(54 + ctx)) {
    expect(++refId < n, "H264: reference index overflow");
    ctx = 4 + (ctx >> 2);
  }
  return refId;
}
int delta(SliceDecoder &d, unsigned coord, unsigned sum) {
  if (!d.cabac)
    return d.r.se(-32768, 32767);
  auto &c = *d.cabac;
  unsigned base = coord ? 47 : 40;
  if (!c.bin(base + unsigned(sum > 2) + (sum > 32)))
    return 0;
  unsigned mag = 1;
  while (mag < 9 && c.bin(base + 2 + std::min(mag, 4u)))
    mag++;
  if (mag == 9)
    mag += c.extended(3, 15);
  expect(mag <= 32768, "H264: motion delta overflow");
  return c.sign(int(mag));
}
void readMotion(SliceDecoder &d, Mb &m, const Region &area, unsigned list,
                Grid &grid) {
  auto a = grid.get(area.x - 1, area.y), b = grid.get(area.x, area.y - 1);
  auto sum = [&](unsigned axis) {
    return unsigned(a ? a->mvd[list][axis] : 0) +
           unsigned(b ? b->mvd[list][axis] : 0);
  };
  auto pred = grid.predict(area, list, m.motion[area.y * 4 + area.x].ref[list]);
  int dx = delta(d, 0, sum(0)), dy = delta(d, 1, sum(1));
  Mv mv{int16_t(pred.x + dx), int16_t(pred.y + dy)};
  area.each([&](int k) {
    auto &part = m.motion[k];
    grid.local[k] = &part;
    part.mv[list] = mv;
    part.mvd[list][0] = uint8_t(std::min(33, std::abs(dx)));
    part.mvd[list][1] = uint8_t(std::min(33, std::abs(dy)));
  });
}
Motion spatialBase(const Neighbors &nb) {
  Grid grid{nb};
  Motion out;
  for (unsigned l = 0; l < 2; l++) {
    int lowest = 16;
    auto choose = [&](const Motion *m) {
      if (ref(m, l) >= 0)
        lowest = std::min(lowest, ref(m, l));
    };
    choose(grid.get(-1, 0));
    choose(grid.get(0, -1));
    choose(grid.get(4, -1) ? grid.get(4, -1) : grid.get(-1, -1));
    if (lowest < 16) {
      out.ref[l] = int8_t(lowest);
      out.mv[l] = grid.predict({}, l, lowest);
    }
  }
  if (out.ref[0] < 0 && out.ref[1] < 0)
    out.ref[0] = out.ref[1] = 0;
  return out;
}
void direct(SliceDecoder &d, unsigned index, Mb &m, const Neighbors &nb,
            const Region &area) {
  auto future = d.refs.list[1][0];
  expect(future.picture && index < future.picture->blocks.size(),
         "H264: unavailable colocated picture");
  const auto &col = future.picture->blocks[index];
  auto base = spatialBase(nb);
  area.each([&](int k) {
    int j = d.sps.direct8 ? (k / 8) * 12 + (k % 4 / 2) * 3 : k;
    const auto &src = col.motion[j];
    unsigned which = src.ref[0] >= 0 ? 0 : 1;
    auto mv = src.mv[which];
    auto &out = m.motion[k];
    if (d.header.spatial) {
      out = base;
      if (!future.longTerm && !col.intra && src.ref[which] == 0 &&
          std::abs(mv.x) <= 1 && std::abs(mv.y) <= 1) {
        for (unsigned l = 0; l < 2; l++)
          if (out.ref[l] == 0)
            out.mv[l] = {};
      }
    } else {
      out.ref[1] = 0;
      out.ref[0] = 0;
      if (!col.intra) {
        auto id = future.picture->refId(col, which, src.ref[which]);
        int slot = -1;
        for (unsigned i = 0; i < d.header.refs[0]; i++) {
          auto p = d.refs.list[0][i].picture;
          if (p && p->id == id) {
            slot = int(i);
            break;
          }
        }
        expect(slot >= 0, "H264: missing temporal reference");
        out.ref[0] = int8_t(slot);
        int scale = distanceScale(d.pic.poc, d.refs.list[0][slot], future);
        out.mv[0] = {int16_t((scale * mv.x + 128) >> 8),
                     int16_t((scale * mv.y + 128) >> 8)};
        out.mv[1] = {int16_t(out.mv[0].x - mv.x), int16_t(out.mv[0].y - mv.y)};
      }
    }
    out.direct = true;
  });
}
} // namespace
Mv predictor(const Neighbors &nb, unsigned list, int reference) {
  return Grid{nb}.predict({}, list, reference);
}
Mv skipVector(const Neighbors &nb) {
  Grid grid{nb};
  auto zero = [](const Motion *m) {
    return !m || (m->ref[0] == 0 && m->mv[0] == Mv{});
  };
  if (zero(grid.get(-1, 0)) || zero(grid.get(0, -1)))
    return {};
  return grid.predict({}, 0, 0);
}
unsigned SliceDecoder::macroblockType(const Neighbors &n) {
  if (header.type == Slice::I)
    return intraType(n, 3);
  if (!cabac)
    return r.ue(header.type == Slice::P ? 30 : 48);
  auto &c = *cabac;
  if (header.type == Slice::P) {
    if (c.bin(14))
      return 5 + intraType(n, 17);
    if (!c.bin(15))
      return c.bin(16) * 3;
    return 2 - c.bin(17);
  }
  unsigned inc =
      unsigned(n.left && !n.left->direct) + (n.above && !n.above->direct);
  if (!c.bin(27 + inc))
    return 0;
  if (!c.bin(30))
    return 1 + c.bin(32);
  unsigned value = c.bin(31);
  for (int k = 0; k < 3; k++)
    value = value * 2 + c.bin(32);
  if (value < 8)
    return value + 3;
  if (value == 13)
    return 23 + intraType(n, 32);
  if (value == 14)
    return 11;
  if (value == 15)
    return 22;
  return 2 * value + c.bin(32) - 4;
}
bool SliceDecoder::inter(Mb &m, unsigned index, const Neighbors &nb,
                         unsigned type) {
  bool b = header.type == Slice::B;
  if (!b && m.skip) {
    auto mv = skipVector(nb);
    for (auto &motion : m.motion) {
      motion.ref[0] = 0;
      motion.mv[0] = mv;
    }
    compensate(pic, index, m, header, refs);
    return false;
  }
  m.direct = b && type == 0;
  Group parts[4];
  unsigned count = groups(*this, type, b, parts);
  bool transformAllowed = true;
  for (unsigned i = 0; i < count; i++) {
    auto &g = parts[i];
    if (!g.mask) {
      direct(*this, index, m, nb, g.area);
      if (!sps.direct8)
        transformAllowed = false;
    } else if (g.width < 2 || g.height < 2)
      transformAllowed = false;
  }
  unsigned lists = b ? 2 : 1;
  for (unsigned list = 0; list < lists; list++) {
    Grid refsGrid{nb};
    for (unsigned i = 0; i < count; i++) {
      const auto &g = parts[i];
      if (g.mask & (1u << list)) {
        unsigned ri =
            !b && type == 4 ? 0 : readReference(*this, refsGrid, g.area, list);
        g.area.each([&](int k) { m.motion[k].ref[list] = int8_t(ri); });
      }
      g.area.each([&](int k) { refsGrid.local[k] = &m.motion[k]; });
    }
  }
  for (unsigned list = 0; list < lists; list++) {
    Grid grid{nb};
    for (unsigned i = 0; i < count; i++) {
      const auto &g = parts[i];
      if (g.mask & (1u << list)) {
        for (int y = g.area.y; y < g.area.y + g.area.h; y += g.height)
          for (int x = g.area.x; x < g.area.x + g.area.w; x += g.width)
            readMotion(*this, m, {x, y, g.width, g.height}, list, grid);
      } else
        g.area.each([&](int k) { grid.local[k] = &m.motion[k]; });
    }
  }
  compensate(pic, index, m, header, refs);
  return transformAllowed;
}
} // namespace ye::avc
