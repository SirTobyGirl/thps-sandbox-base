// SDL3 playback: opens the default device as a 44.1 kHz stereo stream and pulls the mixer from SDL's audio
// thread. Failure to open a device is not fatal: the game just runs silent.
#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "mixer.h"

struct SDL_AudioStream;

namespace thps::audio {

class AudioOut {
 public:
  using AudioTap = std::function<void(const int16_t* samples, int frames)>;

  ~AudioOut() { close(); }
  bool open(Mixer* mixer, std::string* err);
  void close();
  void pause(bool paused);
  bool is_open() const { return stream_ != nullptr; }

  // Optional thread-safe tap invoked from SDL's audio callback with each rendered stereo PCM block.
  void set_tap(AudioTap tap);

  void on_pull(SDL_AudioStream* stream, int additional);

 private:
  SDL_AudioStream* stream_ = nullptr;
  Mixer* mixer_ = nullptr;
  std::mutex tap_mu_;
  AudioTap tap_;
};

}  // namespace thps::audio
