#include "detail.hpp"
#include <map>
#include <string_view>
namespace ye::mp4 {
namespace {
using Name = std::string_view;
struct Cursor {
  ByteView data;
  size_t offset = 0;
  ByteView take(size_t n) {
    expect(n <= data.size(), "truncated MP4 box");
    auto p = data.first(n);
    data = data.subspan(n);
    offset += n;
    return p;
  }
  void skip(size_t n) { take(n); }
  uint64_t num(unsigned width) {
    uint64_t value = 0;
    for (auto b : take(width))
      value = value * 256 + b;
    return value;
  }
  uint32_t u32() { return uint32_t(num(4)); }
  uint16_t u16() { return uint16_t(num(2)); }
  unsigned u8() { return unsigned(num(1)); }
  int32_t i32() { return std::bit_cast<int32_t>(u32()); }
  unsigned version() {
    unsigned v = u8();
    skip(3);
    expect(v <= 1, "unsupported MP4 box version");
    return v;
  }
  Name tag() {
    auto p = take(4);
    return {reinterpret_cast<const char *>(p.data()), 4};
  }
};
struct Box {
  Name type;
  size_t start;
  Cursor body;
};
Box readBox(Cursor &c) {
  auto start = c.offset;
  uint64_t size = c.u32();
  auto type = c.tag();
  if (size == 1)
    size = c.num(8);
  else if (size == 0)
    size = c.offset - start + c.data.size();
  auto pos = c.offset;
  expect(size >= pos - start && size - (pos - start) <= c.data.size(),
         "invalid MP4 box size");
  return {type, start, {c.take(size_t(size) - (pos - start)), pos}};
}
struct Children {
  std::vector<Box> list;
  explicit Children(Cursor c) {
    while (!c.data.empty()) {
      expect(list.size() < 262144, "too many MP4 boxes");
      list.push_back(readBox(c));
    }
  }
  const Box *find(Name name) const {
    const Box *out = nullptr;
    for (auto &b : list)
      if (b.type == name) {
        expect(!out, "duplicate MP4 box");
        out = &b;
      }
    return out;
  }
  Cursor need(Name name) const {
    auto box = find(name);
    if (!box)
      throw std::invalid_argument("missing MP4 box " + std::string(name));
    return box->body;
  }
};
struct Limit {
  size_t remaining;
  std::map<size_t, size_t> ranges;
  void allocate(size_t n) {
    expect(n <= remaining, "MP4 sample limit exceeded");
    remaining -= n;
  }
  void check(size_t pos, uint32_t n) const {
    auto it = ranges.upper_bound(pos);
    expect(it != ranges.begin(), "MP4 sample outside mdat");
    --it;
    expect(pos <= it->second && n <= it->second - pos,
           "MP4 sample exceeds mdat");
  }
};
Cursor descriptor(Cursor &c, unsigned expected) {
  expect(c.u8() == expected, "unexpected MPEG descriptor");
  size_t n = 0;
  for (unsigned i = 0; i < 4; i++) {
    unsigned b = c.u8();
    n = n * 128 + (b & 127);
    if (b < 128)
      return {c.take(n)};
  }
  throw std::invalid_argument("invalid MPEG descriptor length");
}
Bytes readAsc(Cursor c) {
  c.skip(4);
  auto es = descriptor(c, 3);
  es.skip(2);
  auto flags = es.u8();
  if (flags & 128)
    es.skip(2);
  if (flags & 64)
    es.skip(es.u8());
  if (flags & 32)
    es.skip(2);
  auto audio = descriptor(es, 4);
  auto type = audio.u8();
  if (type == 0x6b || type == 0x69)
    return {};
  expect(type == 0x40 || type == 0x67, "unsupported MPEG audio object");
  audio.skip(12);
  auto asc = descriptor(audio, 5).data;
  expect(asc.size() <= 65536, "AAC configuration too large");
  return {asc.begin(), asc.end()};
}
void entry(Mp4Track &t, Cursor c) {
  c.skip(4);
  expect(c.u32() == 1, "multiple MP4 sample descriptions");
  auto box = readBox(c);
  t.codec = box.type;
  auto body = box.body;
  body.skip(8);
  if (t.kind == TrackKind::Video) {
    body.skip(16);
    t.width = body.u16();
    t.height = body.u16();
    body.skip(50);
    Children entries(body);
    if (auto color = entries.find("colr")) {
      auto col = color->body;
      auto kind = col.tag();
      if (kind == "nclx" || kind == "nclc") {
        t.color.primaries = uint8_t(col.u16());
        t.color.transfer = uint8_t(col.u16());
        t.color.matrix = uint8_t(col.u16());
        if (kind == "nclx")
          t.color.range = (col.u8() & 128) ? 2 : 1;
      }
    }
    auto config = entries.find(
        (t.codec == "avc1" || t.codec == "avc3") ? "avcC" : "hvcC");
    if (config) {
      auto p = config->body.data;
      expect(p.size() <= 16 * 1024 * 1024, "video configuration too large");
      t.config.assign(p.begin(), p.end());
    }
  } else if (t.kind == TrackKind::Audio) {
    auto base = body;
    auto version = body.u16();
    expect(version <= 1 || t.codec != "mp4a",
           "unsupported QuickTime audio description");
    if (version > 1)
      return;
    body.skip(6);
    t.channels = body.u16();
    body.skip(6);
    t.rate = body.u32() >> 16;
    if ((!t.rate || !t.channels || t.channels > 64) && version == 0) {
      auto channels = base.u16();
      base.skip(6);
      auto rate = base.u32() >> 16;
      if (rate && channels && channels <= 32) {
        body = base;
        t.channels = channels;
        t.rate = rate;
      }
    }
    if (version == 1)
      body.skip(16);
    if (t.codec != "mp4a")
      return;
    Children entries(body);
    if (auto wave = entries.find("wave")) {
      expect(!entries.find("esds"), "duplicate audio configuration");
      entries = Children(wave->body);
    }
    if (auto esds = entries.find("esds")) {
      t.config = readAsc(esds->body);
      if (t.config.empty()) {
        t.codec = ".mp3";
        return;
      }
      try {
        auto asc = AacConfig::parseAsc(t.config);
        t.rate = asc.rate;
        t.channels = asc.channels;
      } catch (const std::invalid_argument &) {
        // Preserve metadata for unsupported tracks while probing a video.
      }
    }
  }
}
void timing(Mp4Track &t, Cursor c, bool composition) {
  auto version = c.version();
  auto count = c.u32();
  size_t index = 0;
  int64_t dts = 0;
  for (unsigned i = 0; i < count; i++) {
    auto n = c.u32();
    expect(n && n <= t.samples.size() - index, "invalid MP4 timing run");
    int64_t value =
        composition && version ? int64_t(c.i32()) : int64_t(c.u32());
    for (unsigned j = 0; j < n; j++) {
      auto &s = t.samples[index++];
      if (composition)
        s.pts = add(s.dts, value);
      else {
        s.dts = s.pts = dts;
        s.duration = uint32_t(value);
        dts = add(dts, value);
      }
    }
  }
  expect(index == t.samples.size(), "MP4 timing table does not cover samples");
}
void samples(Mp4Track &t, const Children &st, Limit &limit) {
  auto sizes = st.need("stsz");
  sizes.skip(4);
  auto common = sizes.u32(), n = sizes.u32();
  if (!n)
    return;
  limit.allocate(n);
  expect(common || n <= sizes.data.size() / 4, "truncated MP4 sizes");
  t.samples.resize(n);
  for (auto &s : t.samples) {
    s.size = common ? common : sizes.u32();
    s.keyframe = true;
  }
  timing(t, st.need("stts"), false);
  if (auto b = st.find("ctts"))
    timing(t, b->body, true);
  if (auto b = st.find("stss"); b && t.kind != TrackKind::Audio) {
    for (auto &s : t.samples)
      s.keyframe = false;
    auto c = b->body;
    c.skip(4);
    auto count = c.u32();
    expect(count <= n, "invalid MP4 keyframe count");
    uint32_t previous = 0;
    for (unsigned i = 0; i < count; i++) {
      unsigned index = c.u32();
      expect(index > previous && index <= n, "invalid MP4 sync sample");
      t.samples[index - 1].keyframe = true;
      previous = index;
    }
  }
  auto table = st.need("stsc");
  table.skip(4);
  auto runs = table.u32();
  bool large = st.find("co64") != nullptr;
  expect(!large || !st.find("stco"), "duplicate MP4 chunk offsets");
  auto offsets = st.need(large ? "co64" : "stco");
  offsets.skip(4);
  size_t chunks = offsets.u32();
  expect(chunks && chunks <= n && runs && runs <= chunks, "invalid MP4 chunks");
  size_t sample = 0, first = table.u32();
  expect(first == 1, "invalid MP4 first chunk");
  for (unsigned i = 0; i < runs; i++) {
    auto perChunk = table.u32();
    expect(perChunk && table.u32() == 1, "invalid MP4 sample description");
    size_t last = i + 1 == runs ? chunks + 1 : table.u32();
    expect(last > first && last <= chunks + 1, "invalid MP4 chunk run");
    for (auto j = first; j < last; j++) {
      auto pos = offsets.num(large ? 8 : 4);
      expect(pos <= SIZE_MAX && perChunk <= n - sample,
             "MP4 chunk exceeds samples");
      for (unsigned k = 0; k < perChunk; k++) {
        auto &s = t.samples[sample++];
        limit.check(size_t(pos), s.size);
        s.offset = size_t(pos);
        pos += s.size;
      }
    }
    first = last;
  }
  expect(sample == n, "incomplete MP4 chunk table");
}
void edit(Mp4Track &t, Cursor c, uint32_t movieRate) {
  auto version = c.version();
  auto count = c.u32();
  expect(count <= 2, "unsupported multi-segment edit list");
  for (unsigned i = 0; i < count; i++) {
    auto duration =
        rescale(asTime(c.num(version ? 8 : 4)), movieRate, t.timescale);
    int64_t start =
        version ? std::bit_cast<int64_t>(c.num(8)) : int64_t(c.i32());
    expect(c.u32() == 65536, "variable MP4 edit speed");
    if (start == -1 && i == 0) {
      t.leadIn = duration;
      continue;
    }
    expect(start >= 0 && i + 1 == count, "unsupported MP4 edit list");
    t.mediaStart = start;
    if (duration)
      t.presentationDuration = add(t.leadIn, duration);
  }
}
Mp4Track track(Cursor c, uint32_t movieRate, Limit &limit) {
  Children trak(c);
  Mp4Track t;
  auto tk = trak.need("tkhd");
  auto v = tk.version();
  tk.skip(v ? 16 : 8);
  t.id = tk.u32();
  expect(t.id > 0, "invalid MP4 track id");
  tk.skip(4 + (v ? 8 : 4) + 16);
  if (tk.data.size() >= 36) {
    auto a = tk.i32();
    auto b = tk.i32();
    tk.skip(4);
    auto x = tk.i32();
    auto y = tk.i32();
    if (a == 0 && b == 65536 && x == -65536 && y == 0)
      t.rotation = 90;
    else if (a == -65536 && y == -65536)
      t.rotation = 180;
    else if (a == 0 && b == -65536 && x == 65536 && y == 0)
      t.rotation = 270;
  }
  Children mdia(trak.need("mdia"));
  auto mdhd = mdia.need("mdhd");
  v = mdhd.version();
  mdhd.skip(v ? 16 : 8);
  t.timescale = mdhd.u32();
  expect(t.timescale && t.timescale <= INT32_MAX, "invalid MP4 timescale");
  auto duration = mdhd.num(v ? 8 : 4);
  if (duration != (v ? UINT64_MAX : UINT32_MAX))
    t.presentationDuration = asTime(duration);
  auto handler = mdia.need("hdlr");
  handler.skip(4);
  auto kind = handler.tag();
  if (kind != "vide" && kind != "soun")
    kind = handler.tag();
  t.kind = kind == "vide"
               ? TrackKind::Video
               : (kind == "soun" ? TrackKind::Audio : TrackKind::Other);
  Children minf(mdia.need("minf"));
  Children st(minf.need("stbl"));
  entry(t, st.need("stsd"));
  if (auto box = trak.find("edts")) {
    Children edts(box->body);
    if (auto elst = edts.find("elst"))
      edit(t, elst->body, movieRate);
  }
  samples(t, st, limit);
  return t;
}
struct Defaults {
  uint32_t duration{}, size{}, flags{};
};
using Map = std::map<uint32_t, Defaults>;
Map defaults(const Children &moov) {
  Map result;
  if (auto b = moov.find("mvex")) {
    Children mvex(b->body);
    for (auto &child : mvex.list)
      if (child.type == "trex") {
        auto c = child.body;
        c.skip(4);
        auto id = c.u32();
        expect(c.u32() == 1, "unsupported fragment sample description");
        Defaults d{c.u32(), c.u32(), c.u32()};
        expect(result.emplace(id, d).second, "duplicate MP4 track defaults");
      }
  }
  return result;
}
void fragment(Mp4Movie &movie, const Box &moof, const Map &trex, Limit &limit) {
  auto end = asTime(moof.start);
  Children boxes(moof.body);
  for (auto &b : boxes.list)
    if (b.type == "traf") {
      Children traf(b.body);
      auto header = traf.need("tfhd");
      auto flags = header.u32(), id = header.u32();
      auto it = std::find_if(movie.tracks.begin(), movie.tracks.end(),
                             [&](auto &t) { return t.id == id; });
      expect(it != movie.tracks.end(), "unknown MP4 fragment track");
      auto &t = *it;
      int64_t base = (flags & 1)
                         ? asTime(header.num(8))
                         : ((flags & 0x20000) ? asTime(moof.start) : end);
      if (flags & 2)
        expect(header.u32() == 1, "unsupported MP4 fragment description");
      auto def = trex.contains(id) ? trex.at(id) : Defaults{};
      if (flags & 8)
        def.duration = header.u32();
      if (flags & 16)
        def.size = header.u32();
      if (flags & 32)
        def.flags = header.u32();
      auto dts = t.mediaDuration();
      if (auto box = traf.find("tfdt")) {
        auto c = box->body;
        auto version = c.version();
        dts = asTime(c.num(version ? 8 : 4));
        expect(dts >= t.mediaDuration(), "overlapping MP4 fragment");
      }
      auto pos = base;
      for (auto &trun : traf.list)
        if (trun.type == "trun") {
          auto c = trun.body;
          auto version = c.u8();
          expect(version <= 1, "invalid MP4 trun version");
          auto f = c.num(3);
          auto n = c.u32();
          limit.allocate(n);
          if (f & 1)
            pos = add(base, c.i32());
          auto first = f & 4 ? c.u32() : def.flags;
          for (unsigned j = 0; j < n; j++) {
            auto duration = f & 0x100 ? c.u32() : def.duration;
            auto size = f & 0x200 ? c.u32() : def.size;
            auto sampleFlags = f & 0x400 ? c.u32() : (j ? def.flags : first);
            int64_t offset = 0;
            if (f & 0x800)
              offset = version ? int64_t(c.i32()) : int64_t(c.u32());
            expect(pos >= 0 && uint64_t(pos) <= SIZE_MAX && size && duration,
                   "bad MP4 fragment sample");
            limit.check(size_t(pos), size);
            t.samples.push_back(
                {size_t(pos), size, duration, dts, add(dts, offset),
                 t.kind == TrackKind::Audio || !(sampleFlags & 0x10000)});
            pos = add(pos, size);
            dts = add(dts, duration);
          }
        }
      end = pos;
    }
}
} // namespace
} // namespace ye::mp4
namespace ye {
Mp4Movie inspectMp4(ByteView file, size_t maxSamples) {
  using namespace mp4;
  Children top({file});
  Limit limit{maxSamples, {}};
  Mp4Movie movie;
  movie.quickTime = !top.find("ftyp");
  for (auto &b : top.list) {
    if (b.type == "mdat")
      limit.ranges.emplace(b.body.offset, b.body.offset + b.body.data.size());
    else if (b.type == "ftyp") {
      auto c = b.body;
      movie.quickTime = c.tag() == "qt  ";
    }
  }
  Children moov(top.need("moov"));
  auto mvhd = moov.need("mvhd");
  auto version = mvhd.version();
  mvhd.skip(version ? 16 : 8);
  movie.timescale = mvhd.u32();
  expect(movie.timescale && movie.timescale <= INT32_MAX,
         "invalid MP4 movie timescale");
  auto length = mvhd.num(version ? 8 : 4);
  if (length != (version ? UINT64_MAX : UINT32_MAX))
    movie.duration = asTime(length);
  for (auto &b : moov.list)
    if (b.type == "trak") {
      expect(movie.tracks.size() < 256, "too many MP4 tracks");
      auto t = track(b.body, movie.timescale, limit);
      for (auto &other : movie.tracks)
        expect(t.id != other.id, "duplicate MP4 track");
      movie.tracks.push_back(std::move(t));
    }
  expect(!movie.tracks.empty(), "no MP4 tracks");
  auto trex = defaults(moov);
  for (auto &b : top.list)
    if (b.type == "moof") {
      movie.fragmented = true;
      fragment(movie, b, trex, limit);
    }
  if (!movie.duration)
    for (auto &t : movie.tracks)
      movie.duration = std::max(
          movie.duration, rescale(t.duration(), t.timescale, movie.timescale));
  return movie;
}
} // namespace ye
