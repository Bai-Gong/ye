#include "device_queue.hpp"
#include <array>
#include <stdexcept>
#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <thread>
#include <windows.h>
// WinMM uses Win32 definitions from windows.h.
#include <mmsystem.h>
#endif

namespace ye {
struct PcmDevice::Impl : detail::DeviceQueue {
#if defined(__APPLE__)
  AudioQueueRef queue = nullptr;
  static void check(OSStatus status) {
    if (status != noErr)
      throw std::runtime_error("Core Audio device unavailable (" +
                               std::to_string(status) + ")");
  }
  static void output(void *context, AudioQueueRef,
                     AudioQueueBufferRef buffer) noexcept {
    auto &self = *static_cast<Impl *>(context);
    if (self.stopped)
      return;
    auto data = static_cast<float *>(buffer->mAudioData);
    self.consumed({data, buffer->mAudioDataByteSize / sizeof(float)});
    self.queueOutput(buffer);
  }
  void queueOutput(AudioQueueBufferRef buffer) noexcept {
    auto n = pull({static_cast<float *>(buffer->mAudioData),
                   buffer->mAudioDataBytesCapacity / sizeof(float)});
    if (!n)
      return;
    buffer->mAudioDataByteSize = UInt32(n * sizeof(float));
    if (AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) != noErr)
      error = true;
  }
  static void receive(void *context, AudioQueueRef queue,
                      AudioQueueBufferRef buffer, const AudioTimeStamp *,
                      UInt32, const AudioStreamPacketDescription *) noexcept {
    auto &self = *static_cast<Impl *>(context);
    if (self.stopped)
      return;
    self.push({static_cast<const float *>(buffer->mAudioData),
               buffer->mAudioDataByteSize / sizeof(float)});
    if (!self.error && !self.stopped &&
        AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) != noErr)
      self.error = true;
  }
  void beginInput() {
    AudioObjectPropertyAddress addr{kAudioHardwarePropertyDefaultInputDevice,
                                    kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    AudioDeviceID id = kAudioObjectUnknown;
    UInt32 size = sizeof(id);
    check(AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0,
                                     nullptr, &size, &id));
    if (id == kAudioObjectUnknown)
      throw std::runtime_error("No default microphone");
    addr = {kAudioDevicePropertyStreamFormat, kAudioDevicePropertyScopeInput,
            kAudioObjectPropertyElementMain};
    AudioStreamBasicDescription asbd{};
    size = sizeof(asbd);
    check(AudioObjectGetPropertyData(id, &addr, 0, nullptr, &size, &asbd));
    detail::expect(asbd.mSampleRate >= 7350 && asbd.mSampleRate <= 384000,
                   "invalid microphone rate");
    capture(uint32_t(std::round(asbd.mSampleRate)),
            uint16_t(std::min(asbd.mChannelsPerFrame, UInt32(2))));
    start();
  }
  void start() {
    AudioStreamBasicDescription format{};
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
    format.mChannelsPerFrame = channels;
    format.mSampleRate = rate;
    format.mFramesPerPacket = 1;
    format.mBitsPerChannel = 32;
    format.mBytesPerPacket = format.mBytesPerFrame = sizeof(float) * channels;
    if (input)
      check(AudioQueueNewInput(&format, receive, this, nullptr, nullptr, 0,
                               &queue));
    else
      check(AudioQueueNewOutput(&format, output, this, nullptr, nullptr, 0,
                                &queue));
    for (int i = 0; i < 4; i++) {
      AudioQueueBufferRef buffer = nullptr;
      check(AudioQueueAllocateBuffer(queue, (rate / 50) * format.mBytesPerFrame,
                                     &buffer));
      if (input)
        check(AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr));
      else
        queueOutput(buffer);
    }
    if (error)
      throw std::runtime_error("Audio output failed");
    check(AudioQueueStart(queue, nullptr));
  }
  ~Impl() {
    stopped = true;
    if (queue) {
      AudioQueueStop(queue, true);
      AudioQueueDispose(queue, true);
    }
  }
#elif defined(_WIN32)
  HWAVEOUT out = nullptr;
  HWAVEIN in = nullptr;
  HANDLE event = nullptr;
  std::thread worker;
  struct Block {
    WAVEHDR header{};
    std::vector<int16_t> samples;
    std::vector<float> pcm;
  };
  std::array<Block, 4> blocks{};
  void beginInput() {
    capture(48000, 1);
    start();
  }
  bool send(Block &b) noexcept {
    if (input) {
      b.header.dwBytesRecorded = 0;
      if (waveInAddBuffer(in, &b.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
        error = true;
      return !error;
    }
    auto n = pull(b.pcm);
    if (!n)
      return false;
    for (size_t i = 0; i < n; i++)
      b.samples[i] = int16_t(std::clamp(b.pcm[i] * 32768.f, -32768.f, 32767.f));
    b.header.dwBufferLength = DWORD(n * sizeof(int16_t));
    if (waveOutWrite(out, &b.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
      error = true;
    return !error;
  }
  void pump() noexcept {
    size_t next = 0;
    while (!stopped && !error) {
      if (WaitForSingleObject(event, 250) == WAIT_FAILED) {
        error = true;
        break;
      }
      while (!stopped && active()) {
        auto &b = blocks[next];
        if (!(b.header.dwFlags & WHDR_DONE))
          break;
        if (input) {
          auto n =
              std::min(b.samples.size(), size_t(b.header.dwBytesRecorded) / 2);
          for (size_t i = 0; i < n; i++)
            b.pcm[i] = b.samples[i] / 32768.f;
          push({b.pcm.data(), n});
        } else
          consumed({b.pcm.data(), size_t(b.header.dwBufferLength) / 2});
        if (!send(b) && !active())
          return;
        next = (next + 1) % blocks.size();
      }
    }
  }
  void start() {
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event)
      throw std::runtime_error("audio event unavailable");
    WAVEFORMATEX fmt{WAVE_FORMAT_PCM,    channels, rate, rate * channels * 2,
                     WORD(2 * channels), 16,       0};
    auto callback = reinterpret_cast<DWORD_PTR>(event);
    MMRESULT rc =
        input
            ? waveInOpen(&in, WAVE_MAPPER, &fmt, callback, 0, CALLBACK_EVENT)
            : waveOutOpen(&out, WAVE_MAPPER, &fmt, callback, 0, CALLBACK_EVENT);
    if (rc != MMSYSERR_NOERROR)
      throw std::runtime_error("Windows audio device unavailable");
    for (auto &b : blocks) {
      b.samples.resize((rate / 50) * channels);
      b.pcm.resize(b.samples.size());
      b.header.lpData = reinterpret_cast<char *>(b.samples.data());
      b.header.dwBufferLength = DWORD(2 * b.samples.size());
      rc = input ? waveInPrepareHeader(in, &b.header, sizeof(WAVEHDR))
                 : waveOutPrepareHeader(out, &b.header, sizeof(WAVEHDR));
      if (rc != MMSYSERR_NOERROR)
        throw std::runtime_error("cannot prepare audio buffer");
      if (!send(b))
        break;
    }
    if (error || (input && waveInStart(in) != MMSYSERR_NOERROR))
      throw std::runtime_error("cannot start Windows audio");
    worker = std::thread([this] { pump(); });
  }
  ~Impl() {
    stopped = true;
    if (worker.joinable()) {
      SetEvent(event);
      worker.join();
    }
    if (in)
      waveInReset(in);
    if (out)
      waveOutReset(out);
    for (auto &b : blocks)
      if (b.header.dwFlags & WHDR_PREPARED) {
        if (in)
          waveInUnprepareHeader(in, &b.header, sizeof(WAVEHDR));
        if (out)
          waveOutUnprepareHeader(out, &b.header, sizeof(WAVEHDR));
      }
    if (in)
      waveInClose(in);
    if (out)
      waveOutClose(out);
    if (event)
      CloseHandle(event);
  }
#else
  void start() {
    throw std::runtime_error("no native audio backend for this platform");
  }
  void beginInput() { start(); }
#endif
};
PcmDevice::PcmDevice() = default;
PcmDevice::~PcmDevice() = default;
void PcmDevice::play(Audio pcm, bool loop) {
  stop();
  auto d = std::make_unique<Impl>();
  d->playback(std::move(pcm), loop);
  d->start();
  impl = std::move(d);
}
void PcmDevice::beginStream(Audio first, uint64_t totalFrames) {
  stop();
  auto d = std::make_unique<Impl>();
  d->beginStream(first, totalFrames);
  d->start();
  impl = std::move(d);
}
size_t PcmDevice::writableFrames() const noexcept {
  return impl ? impl->writableFrames() : 0;
}
void PcmDevice::append(std::span<const float> samples) {
  detail::expect(bool(impl), "no streaming device");
  impl->append(samples);
}
void PcmDevice::record() {
  detail::expect(!active(), "audio device busy");
  stop();
  auto d = std::make_unique<Impl>();
  d->beginInput();
  impl = std::move(d);
}
bool PcmDevice::active() const noexcept { return impl && impl->active(); }
bool PcmDevice::recording() const noexcept { return impl && impl->input; }
bool PcmDevice::failed() const noexcept { return impl && impl->error; }
void PcmDevice::stop() noexcept { impl.reset(); }
uint64_t PcmDevice::frames() const noexcept {
  return impl ? impl->frames() : 0;
}
float PcmDevice::peak() const noexcept { return impl ? impl->peak() : 0; }
uint32_t PcmDevice::rate() const noexcept { return impl ? impl->rate : 0; }
uint16_t PcmDevice::channels() const noexcept {
  return impl ? impl->channels : 0;
}
Audio PcmDevice::drain() {
  detail::expect(recording(), "microphone not active");
  return impl->drain();
}
} // namespace ye
