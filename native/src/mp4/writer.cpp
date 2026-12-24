#include "detail.hpp"
#include <numeric>
#include <string_view>
namespace ye::mp4 {
namespace {
struct Boxes {
  Bytes data;
  void u8(unsigned x) { data.push_back(uint8_t(x)); }
  void u16(uint16_t x) {
    u8(x >> 8);
    u8(x);
  }
  void u32(uint32_t x) {
    u16(uint16_t(x >> 16));
    u16(uint16_t(x));
  }
  void u64(uint64_t x) {
    u32(uint32_t(x >> 32));
    u32(uint32_t(x));
  }
  void time(int64_t x) {
    expect(x >= 0, "negative MP4 duration");
    u64(uint64_t(x));
  }
  void zero(size_t n) { data.insert(data.end(), n, 0); }
  void bytes(ByteView v) { data.insert(data.end(), v.begin(), v.end()); }
  void tag(std::string_view name) {
    expect(name.size() == 4, "invalid MP4 tag");
    for (char ch : name)
      u8(uint8_t(ch));
  }
  void patch(size_t pos, uint32_t value) {
    for (unsigned j = 0; j < 4; j++)
      data[pos + j] = uint8_t(value >> (24 - 8 * j));
  }
  template <class F> void box(std::string_view name, F write) {
    auto pos = data.size();
    u32(0);
    tag(name);
    write();
    patch(pos, narrow(data.size() - pos));
  }
  void matrix(unsigned rotation = 0, uint32_t width = 0, uint32_t height = 0) {
    auto emit = [&](int a, int b, uint32_t z) {
      u32(uint32_t(a) * 65536);
      u32(uint32_t(b) * 65536);
      u32(z);
    };
    switch (rotation) {
    case 90:
      emit(0, 1, 0);
      emit(-1, 0, 0);
      u32(height << 16);
      u32(0);
      break;
    case 180:
      emit(-1, 0, 0);
      emit(0, -1, 0);
      u32(width << 16);
      u32(height << 16);
      break;
    case 270:
      emit(0, -1, 0);
      emit(1, 0, 0);
      u32(0);
      u32(width << 16);
      break;
    default:
      emit(1, 0, 0);
      emit(0, 1, 0);
      zero(8);
    }
    u32(0x40000000);
  }
};
struct Track : Mp4Track {
  int64_t next = 0;
  Bytes buffer;
  size_t pending = 0;
};
void entry(Boxes &w, const Track &t) {
  w.box("stsd", [&] {
    w.u32(0);
    w.u32(1);
    w.box(t.codec, [&] {
      w.zero(6);
      w.u16(1);
      if (t.kind == TrackKind::Video) {
        w.zero(16);
        w.u16(t.width);
        w.u16(t.height);
        w.u32(72u << 16);
        w.u32(72u << 16);
        w.u32(0);
        w.u16(1);
        w.zero(32);
        w.u16(24);
        w.u16(65535);
        w.box("avcC", [&] { w.bytes(t.config); });
        if (t.color.range || t.color.primaries != 2 || t.color.matrix != 2 ||
            t.color.transfer != 2)
          w.box("colr", [&] {
            w.tag("nclx");
            w.u16(t.color.primaries);
            w.u16(t.color.transfer);
            w.u16(t.color.matrix);
            w.u8(t.color.range == 2 ? 128 : 0);
          });
      } else {
        w.zero(8);
        w.u16(t.channels);
        w.u16(16);
        w.zero(4);
        w.u32(t.rate > 65535 ? 0 : t.rate << 16);
        w.box("esds", [&] {
          w.bytes(AacConfig::parseAsc(t.config).esds(0, uint16_t(t.id)));
        });
      }
    });
  });
}
void tables(Boxes &w, const Track &t, bool fragmented) {
  entry(w, t);
  size_t count = fragmented ? 0 : t.samples.size();
  auto runs = [&](std::string_view name, unsigned version, auto value) {
    w.box(name, [&] {
      w.u32(version << 24);
      auto p = w.data.size();
      w.u32(0);
      uint32_t nruns = 0;
      for (size_t i = 0; i < count;) {
        auto v = value(t.samples[i]);
        size_t j = i + 1;
        while (j < count && value(t.samples[j]) == v)
          ++j;
        w.u32(narrow(j - i));
        w.u32(v);
        i = j;
        nruns++;
      }
      w.patch(p, nruns);
    });
  };
  runs("stts", 0, [](auto &s) { return s.duration; });
  if (count) {
    bool reordered = false, negative = false;
    for (auto &s : t.samples) {
      if (s.pts != s.dts)
        reordered = true;
      if (s.pts < s.dts)
        negative = true;
    }
    if (reordered)
      runs("ctts", negative ? 1 : 0,
           [](auto &s) { return uint32_t(s.pts - s.dts); });
    if (t.kind == TrackKind::Video)
      w.box("stss", [&] {
        w.u32(0);
        auto pos = w.data.size();
        w.u32(0);
        uint32_t n = 0;
        for (size_t i = 0; i < count; i++)
          if (t.samples[i].keyframe) {
            w.u32(narrow(i + 1));
            n++;
          }
        w.patch(pos, n);
      });
  }
  w.box("stsc", [&] {
    w.u32(0);
    w.u32(count ? 1 : 0);
    if (count) {
      w.u32(1);
      w.u32(1);
      w.u32(1);
    }
  });
  w.box("stsz", [&] {
    w.zero(8);
    w.u32(narrow(count));
    for (size_t i = 0; i < count; i++)
      w.u32(t.samples[i].size);
  });
  bool large = count && t.samples.back().offset > UINT32_MAX;
  w.box(large ? "co64" : "stco", [&] {
    w.u32(0);
    w.u32(narrow(count));
    for (size_t i = 0; i < count; i++) {
      if (large)
        w.u64(t.samples[i].offset);
      else
        w.u32(narrow(t.samples[i].offset));
    }
  });
}
void trak(Boxes &w, const Track &t, uint32_t movieRate, bool fragmented) {
  const bool video = t.kind == TrackKind::Video;
  auto duration = t.duration();
  auto movieLength = rescale(duration, t.timescale, movieRate);
  w.box("trak", [&] {
    w.box("tkhd", [&] {
      w.u32(0x01000007);
      w.zero(16);
      w.u32(t.id);
      w.u32(0);
      w.time(movieLength);
      w.zero(12);
      w.u16(video ? 0 : 256);
      w.u16(0);
      w.matrix(t.rotation, t.width, t.height);
      w.u32(uint32_t(t.width) << 16);
      w.u32(uint32_t(t.height) << 16);
    });
    if (t.mediaStart || t.leadIn ||
        (!fragmented && duration != t.mediaDuration())) {
      w.box("edts", [&] {
        w.box("elst", [&] {
          w.u32(1 << 24);
          auto initial = rescale(t.leadIn, t.timescale, movieRate);
          w.u32(initial ? 2 : 1);
          if (initial) {
            w.time(initial);
            w.u64(UINT64_MAX);
            w.u32(65536);
          }
          w.time(movieLength - initial);
          w.time(t.mediaStart);
          w.u32(65536);
        });
      });
    }
    w.box("mdia", [&] {
      w.box("mdhd", [&] {
        w.u32(1 << 24);
        w.zero(16);
        w.u32(t.timescale);
        w.time(fragmented ? 0 : t.mediaDuration());
        w.u16(0x55c4);
        w.u16(0);
      });
      w.box("hdlr", [&] {
        w.zero(8);
        w.tag(video ? "vide" : "soun");
        w.zero(12);
        w.tag(video ? "Ye V" : "Ye A");
        w.u8(0);
      });
      w.box("minf", [&] {
        if (video)
          w.box("vmhd", [&] {
            w.u32(1);
            w.zero(8);
          });
        else
          w.box("smhd", [&] { w.zero(8); });
        w.box("dinf", [&] {
          w.box("dref", [&] {
            w.u32(0);
            w.u32(1);
            w.box("url ", [&] { w.u32(1); });
          });
        });
        w.box("stbl", [&] { tables(w, t, fragmented); });
      });
    });
  });
}
Boxes metadata(const std::vector<Track> &tracks, bool fragmented) {
  Boxes w;
  uint32_t rate = 1, next = 1;
  for (auto &t : tracks) {
    auto common = std::lcm(uint64_t(rate), uint64_t(t.timescale));
    rate = common > INT32_MAX ? 1000000u : uint32_t(common);
    next = std::max(next, t.id + 1);
  }
  int64_t length = 0;
  for (auto &t : tracks)
    length = std::max(length, rescale(t.duration(), t.timescale, rate));
  w.box("moov", [&] {
    w.box("mvhd", [&] {
      w.u32(1 << 24);
      w.zero(16);
      w.u32(rate);
      w.time(length);
      w.u32(65536);
      w.u16(256);
      w.zero(10);
      w.matrix();
      w.zero(24);
      w.u32(next);
    });
    for (auto &t : tracks)
      trak(w, t, rate, fragmented);
    if (fragmented)
      w.box("mvex", [&] {
        for (auto &t : tracks)
          w.box("trex", [&] {
            w.u32(0);
            w.u32(t.id);
            w.u32(1);
            w.zero(12);
          });
      });
  });
  return w;
}
Boxes fragment(const std::vector<Track> &tracks, uint32_t sequence) {
  Boxes w;
  std::vector<std::pair<size_t, size_t>> offsets;
  size_t offset = 8;
  w.box("moof", [&] {
    w.box("mfhd", [&] {
      w.u32(0);
      w.u32(sequence);
    });
    for (auto &t : tracks) {
      if (t.samples.empty())
        continue;
      w.box("traf", [&] {
        w.box("tfhd", [&] {
          w.u32(0x020000);
          w.u32(t.id);
        });
        w.box("tfdt", [&] {
          w.u32(1 << 24);
          w.time(t.samples.front().dts);
        });
        w.box("trun", [&] {
          w.u32(0x01000f01);
          w.u32(narrow(t.samples.size()));
          offsets.emplace_back(w.data.size(), offset);
          w.u32(0);
          for (auto &s : t.samples) {
            w.u32(s.duration);
            w.u32(s.size);
            w.u32(s.keyframe ? 0x02000000 : 0x01010000);
            w.u32(uint32_t(s.pts - s.dts));
          }
        });
      });
      offset += t.buffer.size();
    }
  });
  for (auto [pos, delta] : offsets) {
    expect(w.data.size() + delta <= INT32_MAX, "MP4 fragment too large");
    w.patch(pos, uint32_t(w.data.size() + delta));
  }
  return w;
}
} // namespace
} // namespace ye::mp4
namespace ye {
using namespace mp4;
struct Mp4Writer::Impl {
  ByteSink sink;
  std::vector<Track> tracks;
  size_t position = 0, pending = 0;
  uint32_t sequence = 0;
  bool fragmented, closed = false;
  Impl(ByteSink s, std::vector<Mp4Format> formats, Mp4Layout layout)
      : sink(std::move(s)), fragmented(layout == Mp4Layout::Fragmented) {
    expect(sink && !formats.empty() && formats.size() <= 256,
           "invalid MP4 output");
    for (auto &cfg : formats) {
      expect(cfg.timescale > 0 && cfg.timescale <= INT32_MAX &&
                 cfg.mediaStart >= 0 && cfg.leadIn >= 0 &&
                 cfg.presentationDuration >= 0,
             "invalid MP4 track timing");
      if (cfg.presentationDuration)
        expect(cfg.presentationDuration > cfg.leadIn, "empty MP4 presentation");
      expect(cfg.rotation % 90 == 0 && cfg.rotation <= 270,
             "invalid track rotation");
      if (cfg.kind == TrackKind::Audio) {
        expect(cfg.codec == "mp4a" && AacConfig::parseAsc(cfg.config) ==
                                          AacConfig{cfg.rate, cfg.channels},
               "invalid MP4 audio format");
      } else {
        expect(cfg.kind == TrackKind::Video &&
                   (cfg.codec == "avc1" || cfg.codec == "avc3") && cfg.width &&
                   cfg.height && cfg.config.size() >= 7,
               "invalid MP4 video format");
      }
      if (!cfg.id)
        cfg.id = narrow(tracks.size() + 1);
      expect(cfg.id < UINT32_MAX, "invalid MP4 track id");
      for (auto &t : tracks)
        expect(t.id != cfg.id, "duplicate MP4 track id");
      static_cast<Mp4Format &>(tracks.emplace_back()) = std::move(cfg);
    }
    Boxes file;
    file.box("ftyp", [&] {
      file.tag("isom");
      file.u32(512);
      file.tag("isom");
      file.tag("iso6");
      file.tag("mp41");
      file.tag("avc1");
    });
    emit(file.data);
    if (fragmented)
      emit(metadata(tracks, true).data);
  }
  void emit(ByteView v) {
    expect(v.size() <= SIZE_MAX - position, "MP4 output too large");
    try {
      sink(v);
    } catch (...) {
      closed = true;
      throw;
    }
    position += v.size();
  }
  void flush() {
    expect(!closed, "MP4 output closed");
    if (!pending)
      return;
    Boxes header;
    header.u32(narrow(pending + 8));
    header.tag("mdat");
    if (fragmented)
      emit(fragment(tracks, ++sequence).data);
    emit(header.data);
    for (auto &t : tracks)
      if (!t.buffer.empty()) {
        if (!fragmented) {
          size_t pos = position;
          for (size_t j = t.pending; j < t.samples.size(); j++) {
            t.samples[j].offset = pos;
            pos += t.samples[j].size;
          }
        }
        emit(t.buffer);
        t.buffer.clear();
        if (fragmented)
          t.samples.clear();
        t.pending = t.samples.size();
      }
    pending = 0;
  }
  void write(size_t stream, ByteView bytes, int64_t dts, int64_t pts,
             uint32_t duration, bool keyframe) {
    expect(!closed && stream < tracks.size(), "invalid MP4 stream");
    auto &t = tracks[stream];
    expect(!bytes.empty() && bytes.size() <= INT32_MAX - 8 && duration > 0,
           "empty or oversized MP4 sample");
    expect(dts >= 0 && dts == t.next, "non-contiguous MP4 decode time");
    auto delta = add(pts, -dts);
    expect(delta >= INT32_MIN && delta <= INT32_MAX,
           "invalid MP4 composition offset");
    if (pending && (pending + bytes.size() > 16 * 1024 * 1024 ||
                    (t.pending < t.samples.size() &&
                     dts - t.samples[t.pending].dts >= t.timescale)))
      flush();
    auto end = add(dts, duration);
    t.buffer.insert(t.buffer.end(), bytes.begin(), bytes.end());
    t.samples.push_back({0, narrow(bytes.size()), duration, dts, pts,
                         keyframe || t.kind == TrackKind::Audio});
    t.next = end;
    pending += bytes.size();
  }
};
Mp4Writer::Mp4Writer(ByteSink sink, std::vector<Mp4Format> formats,
                     Mp4Layout mode)
    : impl(std::make_unique<Impl>(std::move(sink), std::move(formats), mode)) {}
Mp4Writer::~Mp4Writer() = default;
void Mp4Writer::write(size_t stream, ByteView bytes, int64_t dts, int64_t pts,
                      uint32_t duration, bool keyframe) {
  impl->write(stream, bytes, dts, pts, duration, keyframe);
}
void Mp4Writer::write(const Packet &p) {
  expect(p.stream < impl->tracks.size() && p.dts && p.pts && p.duration,
         "incomplete MP4 packet");
  auto base = impl->tracks[p.stream].timeBase();
  auto duration = p.duration->rescale(base).ticks;
  expect(duration > 0 && duration <= UINT32_MAX, "invalid MP4 sample duration");
  write(p.stream, p.data, p.dts->rescale(base).ticks,
        p.pts->rescale(base).ticks, uint32_t(duration), p.keyframe);
}
void Mp4Writer::flush() { impl->flush(); }
void Mp4Writer::finish() {
  for (auto &t : impl->tracks)
    expect(t.next > 0, "empty MP4 track");
  impl->flush();
  if (!impl->fragmented)
    impl->emit(metadata(impl->tracks, false).data);
  impl->closed = true;
}
} // namespace ye
