#pragma once
#include <istream>
#include <string>
#include <ye/avc.hpp>
namespace checks {
using namespace ye;
struct Entry {
  std::string name, codec, container, sha, set;
};
struct Manifest {
  std::vector<Entry> vectors;
  std::vector<std::string> pending;
  static Manifest parse(std::istream &);
};
avc::Nals align(const avc::Nals &, const avc::Config &);
struct Delta {
  size_t frames = 0, changed = 0;
  unsigned maxAbs = 0;
  void yuv(ByteView native, ByteView ref, unsigned width, unsigned height);
  void pcm(ByteView native, ByteView ref, unsigned channels);
};
} // namespace checks
