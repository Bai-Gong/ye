#include "picture.hpp"
#include <deque>
#include <numeric>
#include <ye/h264.hpp>
namespace ye {
namespace {
using namespace avc;
using Pic = std::shared_ptr<Picture>;
struct Pending {
  Pic picture;
  Sps sps;
  std::optional<Timestamp> pts, duration;
  bool idr;
};
struct Order {
  int64_t lastLsb = 0, lastMsb = 0, frameOffset = 0;
  unsigned lastNumber = 0;
  int64_t compute(const Sps &s, const Slice &h) {
    if (h.idr)
      *this = {};
    int64_t top = 0, bottom = 0;
    if (s.pocType == 0) {
      auto full = int64_t(1) << s.pocBits;
      auto msb = lastMsb;
      if (lastLsb - h.poc >= full / 2)
        msb += full;
      else if (h.poc - lastLsb > full / 2)
        msb -= full;
      top = msb + h.poc;
      bottom = top + h.delta[1];
      if (h.reference) {
        lastLsb = h.poc;
        lastMsb = msb;
      }
    } else {
      if (h.number < lastNumber)
        frameOffset += 1u << s.frameBits;
      lastNumber = h.number;
      int64_t frame = frameOffset + h.number;
      expect(frame <= INT32_MAX, "H264: frame number overflow");
      if (s.pocType == 2)
        top = bottom = h.idr ? 0 : 2 * frame - !h.reference;
      else {
        auto n = int64_t(s.referenceOffsets.size());
        int64_t abs = std::max<int64_t>(0, frame - !h.reference);
        int64_t expected = h.reference ? 0 : s.nonReferenceOffset;
        if (n) {
          int64_t sum = std::accumulate(s.referenceOffsets.begin(),
                                        s.referenceOffsets.end(), int64_t(0));
          expected += sum * (abs / n);
          for (int64_t i = 0; i < abs % n; i++)
            expected += s.referenceOffsets[size_t(i)];
        }
        top = expected + h.delta[0];
        bottom = top + s.bottomOffset + h.delta[1];
      }
    }
    expect(top >= INT32_MIN && top <= INT32_MAX && bottom >= INT32_MIN &&
               bottom <= INT32_MAX,
           "H264: picture order overflow");
    return std::min(top, bottom);
  }
};
struct ReferenceStore {
  struct Short {
    Pic pic;
    unsigned frame;
  };
  std::vector<Short> recent;
  std::array<Pic, 16> persistent{};
  Pic find(unsigned frame) const {
    for (auto &r : recent)
      if (r.frame == frame)
        return r.pic;
    return {};
  }
  void remove(unsigned frame) {
    std::erase_if(recent, [&](auto &r) { return r.frame == frame; });
  }
  Lists build(const Sps &s, const Slice &h, int64_t poc) const {
    Lists result;
    if (h.type == Slice::I)
      return result;
    std::vector<Reference> entries[2];
    if (h.type == Slice::P) {
      for (const auto &r : recent)
        entries[0].push_back({r.pic.get(), false});
    } else {
      std::vector<Reference> past, future;
      for (auto &r : recent)
        (r.pic->poc < poc ? past : future).push_back({r.pic.get(), false});
      std::sort(past.begin(), past.end(), [](auto &a, auto &b) {
        return a.picture->poc > b.picture->poc;
      });
      std::sort(future.begin(), future.end(), [](auto &a, auto &b) {
        return a.picture->poc < b.picture->poc;
      });
      entries[0] = past;
      entries[0].insert(entries[0].end(), future.begin(), future.end());
      entries[1] = future;
      entries[1].insert(entries[1].end(), past.begin(), past.end());
    }
    for (auto &list : entries)
      for (auto &p : persistent)
        if (p)
          list.push_back({p.get(), true});
    if (h.type == Slice::B && entries[1].size() > 1 &&
        std::equal(entries[0].begin(), entries[0].end(), entries[1].begin(),
                   [](const auto &a, const auto &b) {
                     return a.picture == b.picture;
                   }))
      std::swap(entries[1][0], entries[1][1]);
    unsigned mask = (1u << s.frameBits) - 1;
    for (unsigned l = 0; l < 2; l++) {
      auto &v = entries[l];
      unsigned num = h.number;
      size_t pos = 0;
      for (auto mod : h.modify[l]) {
        Reference item;
        if (mod.op == 2)
          item = {persistent.at(mod.arg).get(), true};
        else {
          num = (mod.op == 0 ? num - mod.arg - 1 : num + mod.arg + 1) & mask;
          item = {find(num).get(), false};
        }
        expect(item.picture != nullptr, "H264: missing reordered reference");
        auto at = v.begin() + ptrdiff_t(pos++);
        v.erase(
            std::remove_if(at, v.end(),
                           [&](auto a) { return item.picture == a.picture; }),
            v.end());
        v.insert(v.begin() + ptrdiff_t(pos - 1), item);
      }
      for (unsigned j = 0; j < h.refs[l] && j < v.size(); j++) {
        const auto *p = v[j].picture;
        expect(p->width == s.mbWidth && p->height == s.mbHeight,
               "H264: reference dimensions changed");
        result.list[l][j] = v[j];
      }
    }
    return result;
  }
  bool mark(const Sps &s, const Slice &h, const Pic &current) {
    if (!h.reference)
      return false;
    unsigned mask = (1u << s.frameBits) - 1;
    bool reset = false, keep = h.idr && h.longTerm;
    unsigned slot = 0;
    for (auto op : h.marks) {
      unsigned frame = (h.number - op.difference) & mask;
      switch (op.op) {
      case 1:
        remove(frame);
        break;
      case 2:
        persistent.at(op.index).reset();
        break;
      case 3:
        persistent.at(op.index) = find(frame);
        remove(frame);
        break;
      case 4:
        for (size_t i = op.index; i < persistent.size(); i++)
          persistent[i].reset();
        break;
      case 5:
        *this = {};
        reset = true;
        break;
      case 6:
        slot = op.index;
        keep = true;
        break;
      }
    }
    unsigned frame = reset ? 0 : h.number;
    remove(frame);
    size_t limit = std::max(1u, s.maxRefs);
    if (keep)
      persistent.at(slot) = current;
    else
      recent.insert(recent.begin(), {current, frame});
    size_t n = 0;
    for (auto &ref : persistent)
      n += bool(ref);
    expect(n <= limit, "H264: too many long references");
    if (recent.size() + n > limit)
      recent.resize(limit - n);
    return reset;
  }
};
} // namespace
struct H264Decoder::Impl {
  unsigned lengthSize = 0;
  std::array<std::optional<Sps>, 32> sequences;
  std::array<std::optional<Pps>, 256> pictures;
  uint64_t next = 1;
  size_t budget;
  bool drained = false, broken = false, randomAccess = true;
  std::optional<Pending> current;
  Slice first;
  Order order;
  ReferenceStore store;
  std::vector<Pending> queue;
  std::deque<Pending> ready;
  std::vector<std::weak_ptr<Picture>> live;
  explicit Impl(ByteView config, size_t limit) : budget(limit) {
    if (config.empty())
      return;
    if (config.front() == 1) {
      auto c = Config::parse(config);
      lengthSize = c.lengthSize;
      for (auto &nal : c.sequences)
        parameter(nal);
      for (auto &nal : c.pictures)
        parameter(nal);
    } else
      for (auto n : splitAnnexB(config)) {
        auto type = NalHeader::parse(n).type;
        if (type == 7 || type == 8)
          parameter(n);
      }
  }
  void parameter(ByteView nal) {
    if (NalHeader::parse(nal).type == 7) {
      auto s = Sps::parse(nal);
      sequences.at(s.id) = std::move(s);
    } else {
      expect(nal.size() <= 1024 * 1024, "H264: large PPS");
      auto data = unescape(nal.subspan(1));
      Reader r(data);
      r.ue(255);
      auto &s = sequences.at(r.ue(31));
      expect(s.has_value(), "H264: missing SPS");
      auto p = Pps::parse(nal, &*s);
      pictures.at(p.id) = std::move(p);
    }
  }
  void release(size_t retain) {
    while (queue.size() > retain) {
      auto it = std::min_element(queue.begin(), queue.end(),
                                 [](const Pending &a, const Pending &b) {
                                   return a.picture->poc < b.picture->poc;
                                 });
      ready.push_back(std::move(*it));
      queue.erase(it);
    }
  }
  void complete() {
    auto &pending = *current;
    auto &s = pending.sps;
    auto &img = *pending.picture;
    deblock(img);
    if (store.mark(s, first, pending.picture)) {
      release(0);
      order = {};
      img.poc = 0;
    }
    size_t depth =
        s.reorder.value_or(s.profile == 66 || s.pocType == 2 ? 0u : 16u);
    queue.push_back(std::move(pending));
    current.reset();
    release(depth);
  }
  void budgetFor(size_t additional) {
    std::erase_if(live, [](auto &ptr) { return ptr.expired(); });
    size_t free = budget;
    for (auto &p : live)
      if (auto pic = p.lock()) {
        size_t used = sizeof(Picture) + pic->image.bytes().size() +
                      pic->blocks.capacity() * sizeof(Mb) +
                      pic->slices.capacity() * sizeof(SliceInfo);
        expect(free >= used, "H264: picture memory budget");
        free -= used;
      }
    expect(additional <= free && live.size() < 256,
           "H264: picture memory budget, drain decoder");
  }
  void start(const Sps &s, const Slice &h, std::optional<Timestamp> pts,
             std::optional<Timestamp> duration) {
    expect(!randomAccess || h.idr, "H264: seek requires IDR");
    if (h.idr) {
      if (h.noOutput)
        queue.clear();
      else
        release(0);
      store = {};
      randomAccess = false;
    }
    expect(s.mbWidth <= 4096 && s.mbHeight <= 4096, "H264: coded dimensions");
    budgetFor(sizeof(Picture) +
              size_t(s.mbWidth) * s.mbHeight * (384 + sizeof(Mb)) +
              sizeof(SliceInfo));
    auto p = std::make_shared<Picture>(s.mbWidth, s.mbHeight);
    live.push_back(p);
    p->id = next++;
    p->poc = order.compute(s, h);
    p->image.color = s.color;
    first = h;
    current.emplace(Pending{std::move(p), s, pts, duration, h.idr});
  }
  void consume(ByteView nal, std::optional<Timestamp> pts,
               std::optional<Timestamp> duration) {
    auto nh = NalHeader::parse(nal);
    if (nh.type == 7 || nh.type == 8) {
      expect(!current, "H264: parameter change inside picture");
      parameter(nal);
      return;
    }
    if (!nh.vcl())
      return;
    expect(nh.type == 1 || nh.type == 5, "H264: unsupported VCL type");
    expect(nal.size() <= 128u * 1024 * 1024, "H264: NAL too large");
    auto buffer = unescape(nal.subspan(1));
    Reader r(buffer);
    r.ue();
    r.ue(9);
    auto &p = pictures.at(r.ue(255));
    r.position(0);
    expect(p.has_value(), "H264: missing PPS");
    const auto &s = sequences.at(p->spsId);
    expect(s.has_value() && !s->transformBypass,
           "H264: missing SPS or lossless profile");
    constexpr unsigned profiles[] = {66, 77, 88, 100, 110, 118, 122, 244,
                                     44, 83, 86, 128, 138, 139, 134, 135};
    expect(std::find(std::begin(profiles), std::end(profiles), s->profile) !=
               std::end(profiles),
           "H264: unsupported profile");
    auto h = Slice::parse(r, nh, *s, *p);
    if (!current)
      start(*s, h, pts, duration);
    else
      expect(first.number == h.number && first.pps == h.pps &&
                 first.idr == h.idr && first.reference == h.reference &&
                 first.idrId == h.idrId && first.poc == h.poc &&
                 first.delta[0] == h.delta[0] && first.delta[1] == h.delta[1],
             "H264: missing slices");
    auto &pic = *current->picture;
    if (pic.slices.size() && pic.slices.size() == pic.slices.capacity())
      budgetFor(pic.slices.capacity() * sizeof(SliceInfo));
    auto refs = store.build(*s, h, pic.poc);
    SliceDecoder(pic, *s, *p, h, r, refs).decode(dataBits(buffer));
    if (pic.decoded == pic.blocks.size())
      complete();
  }
};
H264Decoder::H264Decoder(ByteView config, size_t budget)
    : impl(std::make_unique<Impl>(config, budget)) {}
H264Decoder::~H264Decoder() = default;
void H264Decoder::push(ByteView data, std::optional<Timestamp> pts,
                       std::optional<Timestamp> duration) {
  auto &d = *impl;
  if (d.drained || d.broken)
    throw std::logic_error("H264: reset before feeding");
  d.broken = true;
  auto units = d.lengthSize ? splitAvcc(data, d.lengthSize) : splitAnnexB(data);
  for (auto n : units)
    d.consume(n, pts, duration);
  d.broken = false;
}
std::optional<VideoFrame> H264Decoder::pull() {
  auto &d = *impl;
  if (d.ready.empty())
    return {};
  auto &f = d.ready.front();
  VideoFrame frame{f.picture->display(f.sps), f.pts, f.duration, f.picture->poc,
                   f.idr};
  d.ready.pop_front();
  return frame;
}
void H264Decoder::finish() {
  auto &d = *impl;
  if (d.broken)
    throw std::logic_error("H264: decoder error");
  d.drained = true;
  expect(!d.current, "H264: incomplete picture");
  d.release(0);
  d.store = {};
}
void H264Decoder::reset() {
  auto &d = *impl;
  d.store = {};
  d.order = {};
  d.current.reset();
  d.ready.clear();
  d.queue.clear();
  d.live.clear();
  d.first = {};
  d.broken = d.drained = false;
  d.randomAccess = true;
}
} // namespace ye
