// Looping ghost playback simulation: wave tint palette, Y-up world pose evaluation, and HUD readout.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "experiments/ghosts/ghost_recorder.h"
#include "vmath.h"

namespace thps::experiments::ghosts {

// Evaluated Y-up world-space pose of one active ghost for rendering (non-solid/visual only).
struct GhostPose {
  Vec3 pos{};
  float body_mat[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // row-major 3x3 (columns: model X, Y-up, Z-front)
  bool has_body_mat = false;
  float yaw = 0.0f;       // fallback heading yaw (radians)
  float flip_rad = 0.0f;  // body flip angle (radians)
  uint32_t anim_id = 0;
  uint32_t anim_frame_idx = 0;
  uint8_t state = 0;
  float tint[3] = {0.15f, 0.95f, 1.0f};
  float alpha = 0.56f;
  size_t wave_id = 0;
  size_t frame_idx = 0;
};

class GhostSim {
 public:
  explicit GhostSim(size_t max_ghosts = GhostRecorder::kDefaultMaxGhosts);

  void step(const GhostFrame& frame);
  void reset();

  const GhostRecorder& recorder() const { return recorder_; }
  size_t active_count() const { return recorder_.ghosts().size(); }
  size_t max_ghosts() const { return recorder_.max_ghosts(); }

  std::vector<GhostPose> active_poses() const;
  std::vector<std::string> hud_lines() const;

  static GhostPose evaluate_pose(const GhostClip& clip);
  static void tint_for_wave(size_t wave_id, float out_rgb[3]);

 private:
  GhostRecorder recorder_;
};

}  // namespace thps::experiments::ghosts
