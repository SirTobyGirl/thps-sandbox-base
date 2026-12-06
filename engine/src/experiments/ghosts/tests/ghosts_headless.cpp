// Headless deterministic test for Ghosts: 9,000-tick (5-minute at 30 Hz) simulation, clip spawn boundaries,
// playback pose accuracy & wrap at tick 1,800, wave tint cycling, max-ghost cap, HUD readout, and reset.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/ghosts/ghost_recorder.h"
#include "experiments/ghosts/ghost_sim.h"

namespace {

using namespace thps::experiments::ghosts;

GhostFrame make_synthetic_frame(size_t k) {
  GhostFrame f{};
  const int32_t v = static_cast<int32_t>(k);
  f.pos = {v * 4096, -(v * 1024), v * 2048};
  f.up = {0, -4096, 0};
  f.front = {0, 0, -4096};
  f.rot.m[0][0] = 4096;
  f.rot.m[1][1] = 4096;
  f.rot.m[2][2] = 4096;
  f.rot.m[0][2] = v & 0xFF;
  f.anim_id = static_cast<int32_t>(k % 12);
  f.anim_frame = static_cast<int32_t>((k % 30) << 16);
  f.flip_angle = static_cast<int32_t>((k * 17) & 4095);
  f.state = static_cast<uint8_t>(k % 9);
  return f;
}

bool frames_equal(const GhostFrame& a, const GhostFrame& b) {
  if (a.pos.x != b.pos.x || a.pos.y != b.pos.y || a.pos.z != b.pos.z) return false;
  if (a.up.x != b.up.x || a.up.y != b.up.y || a.up.z != b.up.z) return false;
  if (a.front.x != b.front.x || a.front.y != b.front.y || a.front.z != b.front.z) return false;
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      if (a.rot.m[r][c] != b.rot.m[r][c]) return false;
    }
  }
  return a.anim_id == b.anim_id && a.anim_frame == b.anim_frame && a.flip_angle == b.flip_angle && a.state == b.state;
}

}  // namespace

int main() {
  GhostSim sim;

  if (sim.active_count() != 0 || sim.recorder().tick_idx() != 0) {
    std::fprintf(stderr, "initial state invalid: active=%zu tick_idx=%zu\n", sim.active_count(), sim.recorder().tick_idx());
    return 1;
  }

  std::vector<GhostFrame> recorded;
  recorded.reserve(9000);

  // Step 9,000 ticks (5 minutes at 30 Hz), counting elapsed ticks 1..9000.
  for (size_t elapsed = 1; elapsed <= 9000; ++elapsed) {
    const size_t k = elapsed - 1;
    const GhostFrame input_frame = make_synthetic_frame(k);
    recorded.push_back(input_frame);
    sim.step(input_frame);

    // Assert exact spawn boundaries: 0 ghosts at tick 899, 1 ghost at tick 900, ..., 10 ghosts at tick 9,000.
    const size_t expected_ghosts = elapsed / GhostRecorder::kClipLength;
    if (sim.active_count() != expected_ghosts) {
      std::fprintf(stderr, "tick %zu: expected %zu ghosts, got %zu\n", elapsed, expected_ghosts, sim.active_count());
      return 1;
    }

    if (elapsed == 899 && sim.active_count() != 0) {
      std::fprintf(stderr, "expected 0 ghosts at tick 899\n");
      return 1;
    }
    if (elapsed == 900 && sim.active_count() != 1) {
      std::fprintf(stderr, "expected 1 ghost at tick 900\n");
      return 1;
    }

    // For every tick 900 + m, Ghost #1's playback pose must match recorded[m % 900],
    // wrapping cleanly at tick 1,800 (m = 900) back to frame 0.
    if (elapsed >= 900) {
      const size_t m = elapsed - 900;
      const size_t expected_frame_idx = m % GhostRecorder::kClipLength;
      const GhostClip& ghost1 = sim.recorder().ghosts()[0];
      if (ghost1.frame_index() != expected_frame_idx) {
        std::fprintf(stderr, "tick %zu: ghost #1 frame_index=%zu expected %zu\n", elapsed, ghost1.frame_index(), expected_frame_idx);
        return 1;
      }
      if (!frames_equal(ghost1.current_frame(), recorded[expected_frame_idx])) {
        std::fprintf(stderr, "tick %zu: ghost #1 pose mismatch vs recorded[%zu]\n", elapsed, expected_frame_idx);
        return 1;
      }
    }
  }

  // At tick 9,000: 10 ghosts active, distinct wave tints.
  if (sim.active_count() != 10) {
    std::fprintf(stderr, "tick 9000: expected 10 ghosts, got %zu\n", sim.active_count());
    return 1;
  }
  const std::vector<GhostPose> poses = sim.active_poses();
  if (poses.size() != 10) {
    std::fprintf(stderr, "expected 10 evaluated poses, got %zu\n", poses.size());
    return 1;
  }
  // Consecutive waves must have distinct tints.
  for (size_t i = 1; i < poses.size(); ++i) {
    const float dr = std::fabs(poses[i].tint[0] - poses[i - 1].tint[0]);
    const float dg = std::fabs(poses[i].tint[1] - poses[i - 1].tint[1]);
    const float db = std::fabs(poses[i].tint[2] - poses[i - 1].tint[2]);
    if (dr + dg + db < 0.05f) {
      std::fprintf(stderr, "wave %zu and %zu tints are not distinct\n", i - 1, i);
      return 1;
    }
  }

  // HUD readout formatting check (unlimited default shows "Ghosts: N").
  const std::vector<std::string> hud = sim.hud_lines();
  if (hud.size() != 2 || hud[0] != "Ghosts: 10" || hud[1] != "Next Ghost: 30.0s") {
    std::fprintf(stderr, "unexpected HUD lines: '%s' / '%s'\n", hud.size() > 0 ? hud[0].c_str() : "", hud.size() > 1 ? hud[1].c_str() : "");
    return 1;
  }

  // Unlimited spawning check: step 900 more ticks -> grows to 11 ghosts, keeping Ghost #1 (wave 0) intact.
  for (size_t i = 0; i < GhostRecorder::kClipLength; ++i) {
    sim.step(make_synthetic_frame(9000 + i));
  }
  if (sim.active_count() != 11 || sim.recorder().ghosts().front().wave_id != 0 || sim.recorder().ghosts().back().wave_id != 10) {
    std::fprintf(stderr, "unlimited spawning failed (count=%zu front_wave=%zu back_wave=%zu)\n", sim.active_count(),
                 sim.recorder().ghosts().front().wave_id, sim.recorder().ghosts().back().wave_id);
    return 1;
  }

  // Reset clears all ghosts and restarts the 30-second timer.
  sim.reset();
  if (sim.active_count() != 0 || sim.recorder().tick_idx() != 0 || sim.recorder().ticks_until_next_ghost() != 900) {
    std::fprintf(stderr, "reset did not restore clean state\n");
    return 1;
  }

  std::puts("ghosts_headless OK: 9,000+ tick unlimited spawn/loop/wrap, tints, HUD, and reset verified");
  return 0;
}
