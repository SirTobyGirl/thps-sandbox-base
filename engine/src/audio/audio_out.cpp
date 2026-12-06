#include "audio_out.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace thps::audio {
namespace {

void SDLCALL pull(void* user, SDL_AudioStream* stream, int additional, int /*total*/) {
  static_cast<AudioOut*>(user)->on_pull(stream, additional);
}

}  // namespace

void AudioOut::on_pull(SDL_AudioStream* stream, int additional) {
  if (!mixer_) return;
  std::vector<int16_t> buf(2048 * 2);
  while (additional > 0) {
    const int frames = std::min<int>(2048, (additional + 3) / 4);
    mixer_->render(buf.data(), frames);
    {
      std::lock_guard<std::mutex> lock(tap_mu_);
      if (tap_) tap_(buf.data(), frames);
    }
    SDL_PutAudioStreamData(stream, buf.data(), frames * 4);
    additional -= frames * 4;
  }
}

void AudioOut::set_tap(AudioTap tap) {
  std::lock_guard<std::mutex> lock(tap_mu_);
  tap_ = std::move(tap);
}

bool AudioOut::open(Mixer* mixer, std::string* err) {
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    if (err) *err = SDL_GetError();
    return false;
  }
  mixer_ = mixer;
  SDL_AudioSpec spec{};
  spec.format = SDL_AUDIO_S16;
  spec.channels = 2;
  spec.freq = kSampleRate;
  stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, pull, this);
  if (!stream_) {
    mixer_ = nullptr;
    if (err) *err = SDL_GetError();
    return false;
  }
  SDL_ResumeAudioStreamDevice(stream_);
  return true;
}

void AudioOut::close() {
  if (stream_) SDL_DestroyAudioStream(stream_);
  stream_ = nullptr;
  mixer_ = nullptr;
  set_tap(nullptr);
}

void AudioOut::pause(bool paused) {
  if (!stream_) return;
  if (paused) SDL_PauseAudioStreamDevice(stream_);
  else SDL_ResumeAudioStreamDevice(stream_);
}

}  // namespace thps::audio
