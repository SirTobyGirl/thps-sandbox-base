// Gameplay sound events (clean-room, from the clean-room format spec Part B1.2 and B1.3): which effect plays
// when, the per-tick modulation of the rolling and wheel-spin loops, and the PRNG draws they take. The
// mixer is behind `SfxSink`, so this stays deterministic and testable without audio.
#pragma once
#include <cstdint>
#include <vector>

#include "skater.h"

namespace thps::phys {

// The mixer as the gameplay code sees it (effect ids index the 175-entry table; voice handles are bit masks).
class SfxSink {
 public:
  virtual ~SfxSink() = default;
  virtual uint32_t play(int32_t id, int32_t vol) = 0;       // 0: nothing played
  virtual void modify_vol(uint32_t mask, int32_t l, int32_t r) = 0;
  virtual void set_pitch(uint32_t mask, int32_t pitch) = 0;  // absolute SPU pitch, 0x1000 = native 44.1 kHz
  virtual void stop(uint32_t mask) = 0;
};

// Sound-relevant happenings raised by the skater step (drained by the session like score events).
enum class SoundKind : uint8_t { Ollie, OllieOffMetalRail, Revert };

// Effect ids of the spec's event table.
namespace sfx {
inline constexpr int32_t kRollConcrete = 0, kBrake = 2, kLand = 5, kOllie = 6, kWheelSpin = 7, kBailFemale = 8, kBailMale1 = 9, kBailMale2 = 10,
                         kBoardslide = 11, kGrindMetal = 12, kGrindTruck = 13, kWallride = 15, kOllieMetal = 16, kBonus = 18, kScoreTape = 19, kLetter = 20,
                         kLandMetal = 35, kGrindMetalStart = 36, kHandplant = 38, kGlass = 42, kGlassBank1 = 58, kSplash = 43, kHiddenTape = 159,
                         kGap = 161, kSpecialChime = 162, kGrindRoswell = 170;
}

struct SoundFrame {
  const SkaterState* s = nullptr;
  State prev_state = kInAir;
  bool prev_air_trick_ready = false, prev_bailing = false;
  bool bail_slam = false;         // the hard/medium bail's first ground tick (frame >= 15)
  int32_t max_speed = 0;          // Skater::speed_limit(50)
  int32_t level_id = -1;          // index in the executable's level table (Roswell = 8)
  bool female = false;            // combo family 0x9000 or 0xB000
  const std::vector<uint8_t>* skater_events = nullptr;  // Skater::sounds (SoundKind values)
};

class SoundEvents {
 public:
  explicit SoundEvents(SfxSink* sink) : sink_(sink) {}
  void reset();
  // One 30 Hz logic tick: loops first (wallride, grind, roll, air), then the discrete events.
  void tick(const SoundFrame& f, Prng& rng);
  // play_sfx wrapper of the spec: clamps the volume and takes the pitch-jitter draw (`prng(jitter * 2)`).
  uint32_t play(int32_t id, int32_t vol, int32_t pitch_jitter, Prng& rng);
  // Pickup effects (spec B1.2). `kind`: 'L' letter, 'S' score or goal tape, 'H' hidden tape, 100/200/500 bonus.
  void pickup_letter() { sink_->play(sfx::kLetter, 8192); }
  void pickup_score_tape() { sink_->play(sfx::kScoreTape, 8192); }
  void pickup_hidden_tape() { sink_->play(sfx::kHiddenTape, 8192); }
  void pickup_bonus(int32_t points);
  void chime() { sink_->play(sfx::kSpecialChime, 8192); }
  void gap() { sink_->play(sfx::kGap, 8192); }
  void glass(int32_t level_id);
  // Bouncy props (spec B1.2): `variant` is the drawn `prng(2)` of the event (-1: none drawn).
  void prop_hit(int type, int32_t variant, int32_t level_id);
  void prop_bounce(int type, int32_t variant, int32_t level_id);

  uint32_t roll_voice() const { return roll_voice_; }
  uint32_t air_voice() const { return air_voice_; }
  uint32_t grind_voice() const { return grind_voice_; }
  uint32_t wall_voice() const { return wall_voice_; }

  // Rolling loop lookup (spec B1.3 item 3).
  struct Roll { int32_t id, vol_scale, pitch_scale; };
  static Roll roll_for(int terrain, int32_t level_id);
  static int32_t grind_loop_id(bool boardslide, int rail_type, int32_t level_id);

 private:
  void loops(const SoundFrame& f, Prng& rng);
  void events(const SoundFrame& f, Prng& rng);
  SfxSink* sink_;
  uint32_t roll_voice_ = 0, grind_voice_ = 0, wall_voice_ = 0, air_voice_ = 0;
  int32_t roll_terrain_ = 0, roll_vol_scale_ = 100, roll_pitch_scale_ = 100;
  int32_t air_vol_ = 0;
};

}  // namespace thps::phys
