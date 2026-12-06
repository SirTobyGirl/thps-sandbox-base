// Software SPU mixer (clean-room, spec the clean-room format spec Part B1.1): 24 voices, VAB tone playback
// with the SPU's ADSR envelope, the retail volume and pitch rules, and a stereo 44.1 kHz renderer. No SDL
// here: `audio_out.*` feeds `render()` to the sound device, tests call it directly.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "physics/sfx_events.h"
#include "scene.h"

namespace thps::audio {

inline constexpr int kVoices = 24, kSampleRate = 44100;

// One tone of an effect: a decoded sample (owned elsewhere), its pitch mapping and envelope.
struct SfxVoiceDef {
  const int16_t* pcm = nullptr;
  uint32_t len = 0, loop_start = 0;
  bool looping = false;
  uint8_t center = 60, shift = 0;
  uint16_t adsr1 = 0, adsr2 = 0;
};
struct SfxDef {
  uint32_t descriptor = 0, note_vol = 0;  // the two words of the effect table
  std::vector<SfxVoiceDef> voices;
  int note() const { return (note_vol >> 16) ? static_cast<int>(note_vol >> 16) : 60; }
  int vol_percent() const { return static_cast<int>(note_vol & 0xFFFF); }
};

// The effect table with its samples. `load` reads it from a package (THPS1 tables and banks).
class SfxBank {
 public:
  static std::unique_ptr<SfxBank> load(const Package& pkg, const std::string& trg_name, std::string* err);
  ~SfxBank();
  SfxBank() = default;
  SfxBank(const SfxBank&) = delete;
  SfxBank& operator=(const SfxBank&) = delete;
  std::vector<SfxDef> sfx;  // indexed by effect id
  int level_id = -1;        // the level's index in the executable's level table, -1 when unknown
 private:
  ThpsAudio* raw_ = nullptr;
};

// SsPitchFromNote with fine = 0: SPU pitch (0x1000 = native 44.1 kHz) of `note` for a tone centred on `center`
// with `shift` 128ths of a semitone.
int32_t spu_pitch(int note, int center, int shift);

class Mixer : public phys::SfxSink {
 public:
  explicit Mixer(const SfxBank* bank, int sfx_volume = 12) : bank_(bank) { set_sfx_volume(sfx_volume); }
  void set_sfx_volume(int v);  // 0..12; the master level is v * 1365
  int32_t master_level() const { return master_; }
  void set_output_scale_pct(int pct);  // 0..200 output gain percentage applied in render() (default 100)
  int output_scale_pct() const;
  void set_muted(bool muted);
  bool is_muted() const;

  // SfxSink (thread-safe).
  uint32_t play(int32_t id, int32_t vol) override;
  void modify_vol(uint32_t mask, int32_t l, int32_t r) override;
  void set_pitch(uint32_t mask, int32_t pitch) override;
  void stop(uint32_t mask) override;

  // Renders `frames` stereo frames (interleaved int16) at 44.1 kHz. Thread-safe against the calls above.
  void render(int16_t* out, int frames);
  uint32_t busy_mask() const;           // voices that are keyed on
  int32_t voice_volume(int v, int ch) const;
  int32_t voice_pitch(int v) const;

 private:
  enum class Phase : uint8_t { Off, Attack, Decay, Sustain, Release };
  struct Voice {
    Phase phase = Phase::Off;
    SfxVoiceDef def;
    double pos = 0;
    int32_t pitch = 0, base_pitch = 0, vol_l = 0, vol_r = 0;
    int32_t level = 0, counter = 0;  // envelope level 0..0x7FFF and its rate counter
  };
  static void env_step(Voice& v);
  const SfxBank* bank_;
  int32_t master_ = 16380;
  int output_scale_pct_ = 100;
  bool muted_ = false;
  mutable std::mutex m_;
  Voice voices_[kVoices];
  uint32_t busy() const;
};

}  // namespace thps::audio
