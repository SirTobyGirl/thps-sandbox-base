// 60-second (1,800-tick at 30 Hz) rolling gameplay replay buffer, playback scrubber
// (play, pause, rewind, fast-forward), and 5 replay camera angles (Far, Near, Cinematic,
// Free Cam, Fixed-in-Place Focus on Player). Pure logic (no SDL/GL), unit-tested headless.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "camera.h"
#include "camera_view.h"
#include "experiments/experiment_hook.h"
#include "vmath.h"

namespace thps {

enum class ReplayCamMode : uint8_t {
  Far = 0,
  Near = 1,
  Cinematic = 2,
  FreeCam = 3,
  FixedFocus = 4,
};

struct ReplaySkaterPose {
  Vec3 pos{0, 0, 0};
  Vec3 heading{0, 0, 1};
  Vec3 up{0, 1, 0};
  float body_mat[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  bool has_body_mat = false;
  uint32_t anim_id = 0;
  uint32_t anim_frame = 0;
  float flip_rad = 0.0f;
  bool grinding = false;
  bool hide_board = false;
  bool manual_lift = false;
  int level_slot = 0;
};

struct ReplayFrame {
  ReplaySkaterPose p1;
  bool has_p2 = false;
  ReplaySkaterPose p2;
  CamView game_cam;
  std::vector<FxLine> fx;
  std::vector<experiments::GhostSnapshot> ghosts;
};

class VideoReplay {
 public:
  static constexpr float kFps = 30.0f;
  static constexpr size_t kMaxFrames = 60 * 30;  // last 60 seconds at 30 Hz

  // Appends one live 30 Hz gameplay snapshot to the rolling 60-second buffer.
  void record_frame(ReplayFrame frame);
  void clear();

  size_t frame_count() const { return frames_.size(); }
  bool empty() const { return frames_.empty(); }
  double duration_seconds() const;

  // Enters / exits interactive replay playback mode.
  bool enter(ReplayCamMode initial_cam = ReplayCamMode::Far);
  void exit();
  bool active() const { return active_; }

  // Transport controls.
  void toggle_pause();
  void set_paused(bool paused) { paused_ = paused; }
  bool paused() const { return paused_; }
  void step_speed(int dir);  // -1 slower/rewind, +1 faster/fast-forward
  float speed() const { return speed_; }
  void set_speed(float spd) { speed_ = spd; }
  void jump_start();
  void jump_end();
  void seek_frame(double frame_idx);

  // Advances playback by `dt` seconds. `scrub_speed != 0` overrides playback speed while held (e.g. -2x/-4x or +2x/+4x).
  void update(float dt, float scrub_speed = 0.0f);

  size_t current_index() const;
  double current_seconds() const { return cursor_ / static_cast<double>(kFps); }
  const ReplayFrame& current_frame() const;

  // Camera controls.
  ReplayCamMode cam_mode() const { return cam_mode_; }
  void set_cam_mode(ReplayCamMode mode);
  void cycle_cam_mode(int dir = 1);
  static const char* cam_mode_name(ReplayCamMode mode);

  // Free Cam controls (effective when cam_mode() == FreeCam).
  void free_cam_look(float dyaw, float dpitch) { free_cam_.look(dyaw, dpitch); }
  void free_cam_move(float mx, float my, float mz, float move_speed, float dt) { free_cam_.move(mx, my, mz, move_speed, dt); }
  const FlyCamera& free_cam() const { return free_cam_; }

  // Fixed-in-place tripod camera: snaps to a fresh vantage point near the current skater pose (or explicit world point).
  void drop_fixed_camera_near_player();
  void set_fixed_camera_pos(Vec3 pos) { fixed_pos_ = pos; has_fixed_pos_ = true; }
  Vec3 fixed_camera_pos() const { return fixed_pos_; }

  // Computes the active replay camera view for the current frame.
  CamView compute_camera() const;

  // Builds UI overlay panels. Returns empty vectors when `hide_ui` is true (e.g. during video recording!).
  std::vector<std::string> status_lines(bool hide_ui, bool recording, float active_scrub = 0.0f) const;
  std::vector<std::string> help_lines(bool hide_ui) const;

 private:
  static CamView look_at(Vec3 eye, Vec3 target, float vfov);
  void sync_free_cam_from(const CamView& v);
  Vec3 smooth_heading_at(size_t idx) const;

  std::deque<ReplayFrame> frames_;
  bool active_ = false;
  bool paused_ = false;
  float speed_ = 1.0f;
  double cursor_ = 0.0;
  ReplayCamMode cam_mode_ = ReplayCamMode::Far;
  FlyCamera free_cam_;
  Vec3 fixed_pos_{0, 120, -240};
  bool has_fixed_pos_ = false;
  mutable CamView last_cam_;
  mutable bool has_last_cam_ = false;
};

}  // namespace thps
