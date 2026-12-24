#pragma once
#include "audio.hpp"
namespace ye {
struct Mp3Info {
  uint32_t rate;
  uint16_t channels;
  uint64_t frames;
  uint32_t packets;
  unsigned delay, padding;
};
Mp3Info inspectMp3(ByteView file);
Audio decodeMp3(ByteView file, size_t maxSamples = 128 * 1024 * 1024);
Bytes encodeMp3(const Audio &input, unsigned kbps = 192);
} // namespace ye
