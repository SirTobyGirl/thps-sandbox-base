// 30-second (900-tick at 30 Hz) deterministic skater clip recorder for the Ghosts experiment.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "physics/skater.h"

namespace thps::experiments::ghosts {

// One 30 Hz snapshot of the live skater's pose (PS1 fixed-point space, +Y down).
struct GhostFrame {
  phys::Vec3i pos{};
  phys::Vec3i up{0, -4096, 0};
  phys::Vec3i front{0, 0, -4096};
  phys::Mat3 rot{};
  int32_t anim_id = 0;
  int32_t anim_frame = 0;  // Q16.16 animation frame clock
  int32_t flip_angle = 0;  // body flip angle in brads
  uint8_t state = 0;       // phys::State
};

// One finalized 900-tick clip that loops continuously once spawned.
struct GhostClip {
  std::vector<GhostFrame> frames;
  size_t age_ticks = 0;
  size_t wave_id = 0;  // 0 for Ghost #1, 1 for Ghost #2, ...

  size_t frame_index() const {
    return frames.empty() ? 0 : (age_ticks % frames.size());
  }

  const GhostFrame& current_frame() const {
    return frames[frame_index()];
  }
};

// Pure deterministic recorder: captures 900 ticks per clip, spawns a new active ghost every 900 ticks
// (unlimited by default when `max_ghosts == 0`; if non-zero, replaces the oldest ghost once exceeded),
// and advances active ghosts.
class GhostRecorder {
 public:
  static constexpr size_t kClipLength = 900;       // 30 seconds at 30 Hz
  static constexpr size_t kDefaultMaxGhosts = 0;   // 0 = unlimited ghosts until reset/exit

  explicit GhostRecorder(size_t max_ghosts = kDefaultMaxGhosts);

  static GhostFrame capture_from_skater(const phys::SkaterState& s);

  // Records one 30 Hz tick of skater pose, advances already-active ghosts by 1 tick,
  // and finalizes a new ghost whenever 900 ticks have been captured.
  void record_frame(const GhostFrame& frame);

  // Clears all active ghosts and restarts the 30-second capture timer.
  void reset();

  const std::vector<GhostClip>& ghosts() const { return ghosts_; }
  size_t tick_idx() const { return tick_idx_; }
  size_t max_ghosts() const { return max_ghosts_; }
  size_t ticks_until_next_ghost() const { return kClipLength - tick_idx_; }
  float seconds_until_next_ghost() const { return static_cast<float>(ticks_until_next_ghost()) / 30.0f; }

 private:
  std::vector<GhostFrame> buffer_;
  size_t tick_idx_ = 0;
  std::vector<GhostClip> ghosts_;
  size_t max_ghosts_ = kDefaultMaxGhosts;
  size_t next_wave_id_ = 0;
};

}  // namespace thps::experiments::ghosts
