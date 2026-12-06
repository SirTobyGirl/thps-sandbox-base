#include "experiments/ghosts/ghost_recorder.h"

#include <utility>

namespace thps::experiments::ghosts {

GhostRecorder::GhostRecorder(size_t max_ghosts)
    : buffer_(kClipLength), max_ghosts_(max_ghosts) {}

GhostFrame GhostRecorder::capture_from_skater(const phys::SkaterState& s) {
  GhostFrame f{};
  f.pos = s.pos;
  f.up = s.up;
  f.front = s.front;
  f.rot = s.rot_mat;
  f.anim_id = s.anim_id;
  f.anim_frame = s.anim_frame;
  f.flip_angle = s.flip_angle;
  f.state = static_cast<uint8_t>(s.state);
  return f;
}

void GhostRecorder::reset() {
  tick_idx_ = 0;
  next_wave_id_ = 0;
  buffer_.assign(kClipLength, GhostFrame{});
  ghosts_.clear();
}

void GhostRecorder::record_frame(const GhostFrame& frame) {
  // Advance already-active ghosts first so a ghost finalized on this tick starts at age 0 (frame 0).
  for (auto& g : ghosts_) {
    g.age_ticks++;
  }

  buffer_[tick_idx_] = frame;
  tick_idx_++;

  if (tick_idx_ == kClipLength) {
    GhostClip clip;
    clip.frames = buffer_;
    clip.age_ticks = 0;
    clip.wave_id = next_wave_id_++;
    ghosts_.push_back(std::move(clip));
    if (max_ghosts_ > 0 && ghosts_.size() > max_ghosts_) {
      ghosts_.erase(ghosts_.begin());  // optional cap: replace oldest when a non-zero limit is configured
    }
    tick_idx_ = 0;
  }
}

}  // namespace thps::experiments::ghosts
