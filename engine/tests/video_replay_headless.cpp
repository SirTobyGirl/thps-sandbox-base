// Headless unit tests for VideoReplay:
// - 60-second (1,800-frame at 30 Hz) rolling ring buffer with ghost snapshots
// - Play, pause, rewind, fast-forward, speed stepping, and boundary clamping
// - All 5 camera modes (Far, Near, Cinematic, FreeCam, FixedFocus tracking player)
// - Automatic UI hiding when recording video
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "video_replay.h"

using namespace thps;

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
#define CHECK_EQ(a, b) do { ++checks; const long long x_ = (long long)(a), y_ = (long long)(b); \
  if (x_ != y_) { std::fprintf(stderr, "FAIL %s:%d %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, x_, y_); ++fails; } } while (0)

static bool contains_substr(const std::vector<std::string>& lines, const std::string& sub) {
  for (const auto& l : lines)
    if (l.find(sub) != std::string::npos) return true;
  return false;
}

static ReplayFrame make_frame(size_t tick, size_t num_ghosts = 0) {
  ReplayFrame f;
  f.p1.pos = {static_cast<float>(tick) * 10.0f, 30.0f, static_cast<float>(tick) * 20.0f};
  f.p1.heading = normalize(Vec3{1.0f, 0.0f, 2.0f});
  f.p1.anim_id = 3;
  f.p1.anim_frame = static_cast<uint32_t>(tick % 30);
  for (size_t g = 0; g < num_ghosts; ++g) {
    experiments::GhostSnapshot gs;
    gs.pos = {static_cast<float>(tick) * 5.0f + static_cast<float>(g) * 40.0f, 30.0f, 100.0f};
    gs.wave_id = g;
    gs.anim_id = 4;
    gs.anim_frame_idx = static_cast<uint32_t>((tick + g) % 12);
    f.ghosts.push_back(gs);
  }
  return f;
}

static float dist3(Vec3 a, Vec3 b) {
  const Vec3 d = a - b;
  return std::sqrt(dot(d, d));
}

int main() {
  // 1) Rolling 60-second ring buffer (1,800 frames at 30 Hz) + Ghost snapshots preserved
  {
    VideoReplay r;
    CHECK(r.empty());
    CHECK(!r.enter());

    for (size_t i = 0; i < 2400; ++i) {
      r.record_frame(make_frame(i, (i >= 1800) ? 2 : 1));
    }
    CHECK_EQ(r.frame_count(), VideoReplay::kMaxFrames);
    CHECK(std::fabs(r.duration_seconds() - (1799.0 / 30.0)) < 1e-4);

    CHECK(r.enter(ReplayCamMode::Far));
    CHECK(r.active());
    CHECK_EQ(r.current_index(), 0);
    // Oldest 600 frames were evicted -> index 0 corresponds to tick 600.
    CHECK(std::fabs(r.current_frame().p1.pos.x - 6000.0f) < 1e-3f);
    CHECK_EQ(r.current_frame().ghosts.size(), 1);

    // Jump to end -> tick 2399 with 2 recorded ghosts.
    r.jump_end();
    CHECK_EQ(r.current_index(), 1799);
    CHECK(std::fabs(r.current_frame().p1.pos.x - 23990.0f) < 1e-3f);
    CHECK_EQ(r.current_frame().ghosts.size(), 2);
    CHECK_EQ(r.current_frame().ghosts[1].wave_id, 1);
  }

  // 2) Play, pause, rewind, fast-forward, and speed stepping
  {
    VideoReplay r;
    for (size_t i = 0; i < 300; ++i) r.record_frame(make_frame(i, 1));
    CHECK(r.enter());

    // 1.0x forward for 1.0s -> frame 30
    r.update(1.0f);
    CHECK_EQ(r.current_index(), 30);

    // Pause freezes cursor
    r.toggle_pause();
    CHECK(r.paused());
    r.update(1.0f);
    CHECK_EQ(r.current_index(), 30);

    // Rewind scrub (-2x for 0.5s -> -30 frames -> back to 0)
    r.update(0.5f, -2.0f);
    CHECK_EQ(r.current_index(), 0);

    // Fast-forward scrub (+4x for 1.0s -> +120 frames)
    r.update(1.0f, 4.0f);
    CHECK_EQ(r.current_index(), 120);

    // Speed stepping: 1x -> 2x -> 4x, then down through 2x -> 1x -> 0.5x -> -1x -> -2x -> -4x
    r.set_speed(1.0f);
    r.step_speed(1);
    CHECK(std::fabs(r.speed() - 2.0f) < 1e-3f);
    r.step_speed(1);
    CHECK(std::fabs(r.speed() - 4.0f) < 1e-3f);
    for (int k = 0; k < 6; ++k) r.step_speed(-1);
    CHECK(std::fabs(r.speed() - (-4.0f)) < 1e-3f);
    CHECK(!r.paused());

    // Rewinding past 0 clamps and auto-pauses cleanly
    r.update(2.0f);
    CHECK_EQ(r.current_index(), 0);
    CHECK(r.paused());

    // Fast-forwarding past end clamps and auto-pauses; pressing Play restarts at 0
    r.set_speed(4.0f);
    r.set_paused(false);
    r.update(5.0f);
    CHECK_EQ(r.current_index(), 299);
    CHECK(r.paused());
    r.toggle_pause();
    CHECK(!r.paused());
    CHECK_EQ(r.current_index(), 0);
  }

  // 3) All 5 camera modes: Far, Near, Cinematic, FreeCam, FixedFocus
  {
    VideoReplay r;
    for (size_t i = 0; i < 180; ++i) r.record_frame(make_frame(i, 2));
    CHECK(r.enter(ReplayCamMode::Far));
    r.seek_frame(30.0);

    const Vec3 p = r.current_frame().p1.pos;
    CHECK_EQ(static_cast<int>(r.cam_mode()), static_cast<int>(ReplayCamMode::Far));
    const CamView c_far = r.compute_camera();

    r.cycle_cam_mode(1);
    CHECK_EQ(static_cast<int>(r.cam_mode()), static_cast<int>(ReplayCamMode::Near));
    const CamView c_near = r.compute_camera();
    CHECK(dist3(c_far.pos, p) > dist3(c_near.pos, p) + 150.0f);

    r.cycle_cam_mode(1);
    CHECK_EQ(static_cast<int>(r.cam_mode()), static_cast<int>(ReplayCamMode::Cinematic));
    const CamView c_cin0 = r.compute_camera();
    r.seek_frame(90.0);
    const CamView c_cin1 = r.compute_camera();
    CHECK(dist3(c_cin0.pos - p, c_cin1.pos - r.current_frame().p1.pos) > 10.0f);  // camera orbits around player

    r.cycle_cam_mode(1);
    CHECK_EQ(static_cast<int>(r.cam_mode()), static_cast<int>(ReplayCamMode::FreeCam));
    const Vec3 free_start = r.compute_camera().pos;
    r.free_cam_move(0.0f, 1.0f, 1.0f, 200.0f, 0.5f);
    r.free_cam_look(0.3f, -0.1f);
    const Vec3 free_moved = r.compute_camera().pos;
    CHECK(dist3(free_start, free_moved) > 50.0f);

    // Switching FreeCam -> FixedFocus locks tripod at the FreeCam position and tracks the moving player!
    r.cycle_cam_mode(1);
    CHECK_EQ(static_cast<int>(r.cam_mode()), static_cast<int>(ReplayCamMode::FixedFocus));
    const CamView c_fix0 = r.compute_camera();
    CHECK(dist3(c_fix0.pos, free_moved) < 1e-3f);
    const Vec3 aim0 = normalize((r.current_frame().p1.pos + Vec3{0, 44, 0}) - c_fix0.pos);
    CHECK(dot(c_fix0.fwd, aim0) > 0.999f);

    r.seek_frame(160.0);
    const CamView c_fix1 = r.compute_camera();
    CHECK(dist3(c_fix1.pos, free_moved) < 1e-3f);  // tripod stays fixed in place!
    const Vec3 aim1 = normalize((r.current_frame().p1.pos + Vec3{0, 44, 0}) - c_fix1.pos);
    CHECK(dot(c_fix1.fwd, aim1) > 0.999f);         // camera rotates to stay focused on player!
    CHECK(dot(c_fix0.fwd, c_fix1.fwd) < 0.999f);   // aim direction actually rotated as player moved

    // Cycling wraps cleanly back to Far
    r.cycle_cam_mode(1);
    CHECK_EQ(static_cast<int>(r.cam_mode()), static_cast<int>(ReplayCamMode::Far));
  }

  // 4) UI visibility: visible normally (shows camera + ghost count), completely hidden while recording!
  {
    VideoReplay r;
    for (size_t i = 0; i < 60; ++i) r.record_frame(make_frame(i, 3));
    CHECK(r.enter(ReplayCamMode::Cinematic));

    const auto status_vis = r.status_lines(false, false, 0.0f);
    const auto help_vis = r.help_lines(false);
    CHECK(!status_vis.empty() && !help_vis.empty());
    CHECK(contains_substr(status_vis, "VIDEO REPLAY"));
    CHECK(contains_substr(status_vis, "CAM: CINEMATIC"));
    CHECK(contains_substr(status_vis, "GHOSTS: 3"));

    // Recording hides ALL replay UI
    CHECK(r.status_lines(true, true, 0.0f).empty());
    CHECK(r.status_lines(false, true, 0.0f).empty());
    CHECK(r.help_lines(true).empty());
  }

  std::printf("video_replay_headless: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
