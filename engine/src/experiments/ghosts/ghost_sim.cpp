#include "experiments/ghosts/ghost_sim.h"

#include <cmath>
#include <cstdio>

#include "skate_session.h"

namespace thps::experiments::ghosts {

namespace {

constexpr float kPi = 3.14159265358979f;

// Cycling translucent ghost wave tints: Cyan, Magenta, Lime, Orange, Gold, Violet, Coral, Aqua, Hot Pink, Mint.
constexpr float kWavePalette[][3] = {
    {0.10f, 0.92f, 1.00f},  // Cyan
    {1.00f, 0.22f, 0.85f},  // Magenta
    {0.42f, 1.00f, 0.24f},  // Lime
    {1.00f, 0.52f, 0.12f},  // Orange
    {1.00f, 0.86f, 0.18f},  // Gold
    {0.66f, 0.34f, 1.00f},  // Violet
    {1.00f, 0.36f, 0.36f},  // Coral
    {0.18f, 1.00f, 0.78f},  // Aqua
    {1.00f, 0.45f, 0.72f},  // Pink
    {0.58f, 1.00f, 0.68f},  // Mint
};

constexpr size_t kWavePaletteCount = sizeof(kWavePalette) / sizeof(kWavePalette[0]);

}  // namespace

GhostSim::GhostSim(size_t max_ghosts) : recorder_(max_ghosts) {}

void GhostSim::step(const GhostFrame& frame) {
  recorder_.record_frame(frame);
}

void GhostSim::reset() {
  recorder_.reset();
}

void GhostSim::tint_for_wave(size_t wave_id, float out_rgb[3]) {
  const size_t idx = wave_id % kWavePaletteCount;
  out_rgb[0] = kWavePalette[idx][0];
  out_rgb[1] = kWavePalette[idx][1];
  out_rgb[2] = kWavePalette[idx][2];
}

GhostPose GhostSim::evaluate_pose(const GhostClip& clip) {
  GhostPose out{};
  if (clip.frames.empty()) return out;

  out.wave_id = clip.wave_id;
  out.frame_idx = clip.frame_index();
  const GhostFrame& f = clip.frames[out.frame_idx];

  // PS1 Q20.12 (+Y down) -> Y-up world units (matches SkateSession::position).
  out.pos = {
      static_cast<float>(f.pos.x) / 4096.0f,
      -static_cast<float>(f.pos.y) / 4096.0f,
      static_cast<float>(f.pos.z) / 4096.0f,
  };

  out.has_body_mat = SkateSession::body_matrix_of(f.up, f.front, out.body_mat);

  // Fallback heading yaw matching main.cpp (travel direction is -front).
  const float hx = -static_cast<float>(f.front.x);
  const float hz = -static_cast<float>(f.front.z);
  const float hlen = std::sqrt(hx * hx + hz * hz);
  if (hlen > 1.0f) {
    out.yaw = kPi + std::atan2(hx / hlen, hz / hlen);
  } else {
    out.yaw = kPi;
  }

  out.flip_rad = static_cast<float>(f.flip_angle & 4095) * (2.0f * kPi / 4096.0f);
  out.anim_id = f.anim_id >= 0 ? static_cast<uint32_t>(f.anim_id) : 0u;
  out.anim_frame_idx = f.anim_frame >= 0 ? static_cast<uint32_t>(f.anim_frame >> 16) : 0u;
  out.state = f.state;
  tint_for_wave(clip.wave_id, out.tint);
  out.alpha = 0.56f;
  return out;
}

std::vector<GhostPose> GhostSim::active_poses() const {
  std::vector<GhostPose> poses;
  poses.reserve(recorder_.ghosts().size());
  for (const GhostClip& clip : recorder_.ghosts()) {
    poses.push_back(evaluate_pose(clip));
  }
  return poses;
}

std::vector<std::string> GhostSim::hud_lines() const {
  char line1[64];
  char line2[64];
  if (recorder_.max_ghosts() == 0) {
    std::snprintf(line1, sizeof line1, "Ghosts: %zu", recorder_.ghosts().size());
  } else {
    std::snprintf(line1, sizeof line1, "Ghosts: %zu/%zu", recorder_.ghosts().size(), recorder_.max_ghosts());
  }
  std::snprintf(line2, sizeof line2, "Next Ghost: %.1fs", static_cast<double>(recorder_.seconds_until_next_ghost()));
  return {line1, line2};
}

}  // namespace thps::experiments::ghosts
