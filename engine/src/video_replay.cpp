#include "video_replay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace thps {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

constexpr float kSpeedSteps[] = {-4.0f, -2.0f, -1.0f, 0.5f, 1.0f, 2.0f, 4.0f};
constexpr size_t kNumSpeedSteps = sizeof(kSpeedSteps) / sizeof(kSpeedSteps[0]);

std::string format_replay_time(double sec) {
  const double clamped = std::max(0.0, sec);
  const int mins = static_cast<int>(clamped) / 60;
  const double rem = clamped - static_cast<double>(mins * 60);
  char buf[32];
  std::snprintf(buf, sizeof buf, "%d:%04.1f", mins, rem);
  return buf;
}

std::string format_speed(float s) {
  char buf[24];
  if (std::fabs(s - std::round(s)) < 0.05f) {
    std::snprintf(buf, sizeof buf, "%dx", static_cast<int>(std::lround(s)));
  } else {
    std::snprintf(buf, sizeof buf, "%.1fx", static_cast<double>(s));
  }
  return buf;
}

}  // namespace

void VideoReplay::record_frame(ReplayFrame frame) {
  if (frames_.size() >= kMaxFrames) {
    frames_.pop_front();
  }
  frames_.push_back(std::move(frame));
}

void VideoReplay::clear() {
  frames_.clear();
  active_ = false;
  paused_ = false;
  speed_ = 1.0f;
  cursor_ = 0.0;
  has_fixed_pos_ = false;
  has_last_cam_ = false;
}

double VideoReplay::duration_seconds() const {
  if (frames_.size() <= 1) return 0.0;
  return static_cast<double>(frames_.size() - 1) / static_cast<double>(kFps);
}

bool VideoReplay::enter(ReplayCamMode initial_cam) {
  if (frames_.empty()) return false;
  active_ = true;
  paused_ = false;
  speed_ = 1.0f;
  cursor_ = 0.0;
  cam_mode_ = initial_cam;
  has_fixed_pos_ = false;
  has_last_cam_ = false;
  const CamView cv = compute_camera();
  sync_free_cam_from(cv);
  drop_fixed_camera_near_player();
  last_cam_ = cv;
  has_last_cam_ = true;
  return true;
}

void VideoReplay::exit() {
  active_ = false;
  paused_ = false;
  speed_ = 1.0f;
}

void VideoReplay::toggle_pause() {
  if (!active_ || frames_.empty()) return;
  if (paused_) {
    // Pressing Play while parked at the very end restarts cleanly from the start of the clip.
    if (speed_ > 0.0f && cursor_ >= static_cast<double>(frames_.size() - 1) - 0.01) {
      cursor_ = 0.0;
    } else if (speed_ < 0.0f && cursor_ <= 0.01) {
      cursor_ = static_cast<double>(frames_.size() - 1);
    }
    paused_ = false;
  } else {
    paused_ = true;
  }
}

void VideoReplay::step_speed(int dir) {
  if (!active_) return;
  size_t best = 4;  // 1.0x
  float best_diff = 1e9f;
  for (size_t i = 0; i < kNumSpeedSteps; ++i) {
    const float d = std::fabs(kSpeedSteps[i] - speed_);
    if (d < best_diff) {
      best_diff = d;
      best = i;
    }
  }
  if (dir > 0 && best + 1 < kNumSpeedSteps) ++best;
  else if (dir < 0 && best > 0) --best;
  speed_ = kSpeedSteps[best];
  paused_ = false;
}

void VideoReplay::jump_start() {
  cursor_ = 0.0;
}

void VideoReplay::jump_end() {
  if (!frames_.empty()) cursor_ = static_cast<double>(frames_.size() - 1);
}

void VideoReplay::seek_frame(double frame_idx) {
  if (frames_.empty()) {
    cursor_ = 0.0;
    return;
  }
  cursor_ = std::clamp(frame_idx, 0.0, static_cast<double>(frames_.size() - 1));
}

void VideoReplay::update(float dt, float scrub_speed) {
  if (!active_ || frames_.size() <= 1) return;
  const double max_idx = static_cast<double>(frames_.size() - 1);
  const float effective_speed = (scrub_speed != 0.0f) ? scrub_speed : (paused_ ? 0.0f : speed_);
  if (effective_speed == 0.0f) return;

  cursor_ += static_cast<double>(effective_speed) * static_cast<double>(kFps) * static_cast<double>(dt);
  if (cursor_ <= 0.0) {
    cursor_ = 0.0;
    if (scrub_speed == 0.0f && speed_ < 0.0f) paused_ = true;
  } else if (cursor_ >= max_idx) {
    cursor_ = max_idx;
    if (scrub_speed == 0.0f && speed_ > 0.0f) paused_ = true;
  }
}

size_t VideoReplay::current_index() const {
  if (frames_.empty()) return 0;
  const size_t idx = static_cast<size_t>(std::lround(cursor_));
  return std::min(idx, frames_.size() - 1);
}

const ReplayFrame& VideoReplay::current_frame() const {
  static const ReplayFrame kEmpty{};
  if (frames_.empty()) return kEmpty;
  return frames_[current_index()];
}

const char* VideoReplay::cam_mode_name(ReplayCamMode mode) {
  switch (mode) {
    case ReplayCamMode::Far: return "FAR";
    case ReplayCamMode::Near: return "NEAR";
    case ReplayCamMode::Cinematic: return "CINEMATIC";
    case ReplayCamMode::FreeCam: return "FREE CAM";
    case ReplayCamMode::FixedFocus: return "FIXED (FOCUS PLAYER)";
  }
  return "FAR";
}

void VideoReplay::sync_free_cam_from(const CamView& v) {
  free_cam_.pos = v.pos;
  const Vec3 f = normalize(v.fwd);
  free_cam_.yaw = std::atan2(f.x, f.z);
  free_cam_.pitch = std::asin(std::clamp(f.y, -0.999f, 0.999f));
}

void VideoReplay::drop_fixed_camera_near_player() {
  if (frames_.empty()) return;
  const size_t idx = current_index();
  const ReplaySkaterPose& p = frames_[idx].p1;
  const Vec3 fwd = smooth_heading_at(idx);
  const Vec3 right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, fwd));
  // Classic skate-video tripod angle: ahead and off to the side, low-medium height.
  fixed_pos_ = p.pos + fwd * 220.0f + right * 145.0f + Vec3{0.0f, 95.0f, 0.0f};
  has_fixed_pos_ = true;
}

void VideoReplay::set_cam_mode(ReplayCamMode mode) {
  if (cam_mode_ == mode) return;
  const ReplayCamMode prev = cam_mode_;
  const CamView cur = has_last_cam_ ? last_cam_ : compute_camera();
  if (mode == ReplayCamMode::FreeCam) {
    sync_free_cam_from(cur);
  } else if (mode == ReplayCamMode::FixedFocus) {
    if (prev == ReplayCamMode::FreeCam) {
      // Switching from Free Cam -> Fixed Focus locks the tripod at the player's exact Free Cam spot!
      fixed_pos_ = free_cam_.pos;
      has_fixed_pos_ = true;
    } else if (!has_fixed_pos_) {
      drop_fixed_camera_near_player();
    } else {
      drop_fixed_camera_near_player();
    }
  }
  cam_mode_ = mode;
}

void VideoReplay::cycle_cam_mode(int dir) {
  constexpr int kModes = 5;
  const int cur = static_cast<int>(cam_mode_);
  const int next = (cur + (dir >= 0 ? 1 : kModes - 1)) % kModes;
  set_cam_mode(static_cast<ReplayCamMode>(next));
}

CamView VideoReplay::look_at(Vec3 eye, Vec3 target, float vfov) {
  CamView cv;
  cv.pos = eye;
  cv.vfov = vfov;
  const Vec3 d = target - eye;
  const float len = std::sqrt(dot(d, d));
  cv.fwd = (len > 1e-4f) ? (d * (1.0f / len)) : Vec3{0.0f, 0.0f, 1.0f};
  Vec3 r = cross(Vec3{0.0f, 1.0f, 0.0f}, cv.fwd);
  const float rlen = std::sqrt(dot(r, r));
  if (rlen < 1e-4f) {
    r = {1.0f, 0.0f, 0.0f};
  } else {
    r = r * (1.0f / rlen);
  }
  cv.right = r;
  cv.up = cross(cv.fwd, cv.right);
  return cv;
}

Vec3 VideoReplay::smooth_heading_at(size_t idx) const {
  if (frames_.empty()) return {0.0f, 0.0f, 1.0f};
  // Average skater heading over a small +/- 6 frame window so follow cameras stay silky smooth even during quick spins/reverts.
  const size_t lo = (idx > 6) ? (idx - 6) : 0;
  const size_t hi = std::min(frames_.size() - 1, idx + 6);
  Vec3 sum{0.0f, 0.0f, 0.0f};
  for (size_t i = lo; i <= hi; ++i) {
    sum = sum + frames_[i].p1.heading;
  }
  const float l = std::sqrt(sum.x * sum.x + sum.z * sum.z);
  if (l > 1e-3f) return {sum.x / l, 0.0f, sum.z / l};
  return normalize(Vec3{frames_[idx].p1.heading.x, 0.0f, frames_[idx].p1.heading.z});
}

CamView VideoReplay::compute_camera() const {
  if (frames_.empty()) return {};
  const size_t idx = current_index();
  const ReplayFrame& f = frames_[idx];
  const Vec3 target = f.p1.pos + Vec3{0.0f, 44.0f, 0.0f};
  CamView cv;

  switch (cam_mode_) {
    case ReplayCamMode::Far: {
      const Vec3 h = smooth_heading_at(idx);
      const Vec3 eye = f.p1.pos - h * 440.0f + Vec3{0.0f, 210.0f, 0.0f};
      cv = look_at(eye, target, 60.0f * kDegToRad);
      break;
    }
    case ReplayCamMode::Near: {
      const Vec3 h = smooth_heading_at(idx);
      const Vec3 eye = f.p1.pos - h * 170.0f + Vec3{0.0f, 76.0f, 0.0f};
      cv = look_at(eye, f.p1.pos + Vec3{0.0f, 48.0f, 0.0f}, 72.0f * kDegToRad);
      break;
    }
    case ReplayCamMode::Cinematic: {
      const float t = static_cast<float>(cursor_) / kFps;
      const Vec3 h = smooth_heading_at(idx);
      const float base_yaw = std::atan2(-h.x, -h.z);
      const float orbit = base_yaw + t * 0.45f;
      const float dist = 230.0f + 45.0f * std::cos(t * 0.50f);
      const float height = 95.0f + 35.0f * std::sin(t * 0.70f);
      const Vec3 eye{f.p1.pos.x + std::sin(orbit) * dist, f.p1.pos.y + height, f.p1.pos.z + std::cos(orbit) * dist};
      cv = look_at(eye, f.p1.pos + Vec3{0.0f, 46.0f, 0.0f}, 48.0f * kDegToRad);
      break;
    }
    case ReplayCamMode::FreeCam: {
      cv.pos = free_cam_.pos;
      cv.fwd = normalize(free_cam_.forward());
      cv.right = free_cam_.right();
      cv.up = cross(cv.fwd, cv.right);
      cv.vfov = 60.0f * kDegToRad;
      break;
    }
    case ReplayCamMode::FixedFocus: {
      const Vec3 d = target - fixed_pos_;
      const float dist = std::sqrt(dot(d, d));
      // Gentle telephoto zoom when the skater moves further away from the tripod.
      const float fov_deg = std::clamp(60.0f - (dist - 200.0f) * 0.025f, 36.0f, 62.0f);
      cv = look_at(fixed_pos_, target, fov_deg * kDegToRad);
      break;
    }
  }

  last_cam_ = cv;
  has_last_cam_ = true;
  return cv;
}

std::vector<std::string> VideoReplay::status_lines(bool hide_ui, bool recording, float active_scrub) const {
  if (!active_ || hide_ui || recording) return {};
  std::vector<std::string> lines;
  std::string transport;
  if (active_scrub < 0.0f) {
    transport = "REWIND " + format_speed(active_scrub);
  } else if (active_scrub > 0.0f) {
    transport = "FAST FWD +" + format_speed(active_scrub);
  } else if (paused_) {
    transport = "PAUSED";
  } else if (speed_ < 0.0f) {
    transport = "REWIND " + format_speed(speed_);
  } else {
    transport = "PLAY " + format_speed(speed_);
  }
  lines.push_back("VIDEO REPLAY  |  " + transport);

  const double cur = current_seconds();
  const double dur = duration_seconds();
  constexpr int kBarW = 24;
  const int pos = (dur > 1e-4) ? std::clamp(static_cast<int>(std::lround((cur / dur) * kBarW)), 0, kBarW) : 0;
  std::string bar = "[";
  for (int i = 0; i <= kBarW; ++i) bar += (i == pos) ? '|' : (i < pos ? '=' : '-');
  bar += "] " + format_replay_time(cur) + " / " + format_replay_time(dur);
  lines.push_back(std::move(bar));

  std::string cam_line = std::string("CAM: ") + cam_mode_name(cam_mode_);
  const size_t ng = current_frame().ghosts.size();
  if (ng > 0) cam_line += "  |  GHOSTS: " + std::to_string(ng);
  lines.push_back(std::move(cam_line));
  return lines;
}

std::vector<std::string> VideoReplay::help_lines(bool hide_ui) const {
  if (!active_ || hide_ui) return {};
  std::vector<std::string> out;
  out.push_back("SPACE/A PAUSE   LEFT/RIGHT OR L2/R2 REW/FF   [/] OR L1/R1 SPEED");
  out.push_back("C/TAB/Y CAMERA   F9/BACK RECORD (HIDES UI)   ESC/B EXIT");
  if (cam_mode_ == ReplayCamMode::FreeCam) {
    out.push_back("FREE CAM: WASD+QE / L-STICK MOVE   MOUSE / R-STICK LOOK   SHIFT FAST");
  } else if (cam_mode_ == ReplayCamMode::FixedFocus) {
    out.push_back("FIXED CAM: F / X REPOSITION TRIPOD   (OR PLACE IN FREE CAM THEN SWITCH)");
  }
  return out;
}

}  // namespace thps
