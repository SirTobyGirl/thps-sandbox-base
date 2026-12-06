#include "character.h"

#include <cmath>

namespace thps {

std::unique_ptr<Character> Character::load(const Package& pkg, const std::string& psx, std::string* err) {
  auto c = std::unique_ptr<Character>(new Character());
  c->mesh_ = Scene::load_character(pkg, psx, err);
  if (!c->mesh_) return nullptr;
  const auto p = c->mesh_->bone_parents();
  c->parents_.assign(p.begin(), p.end());
  c->order_ = phys::bone_order(c->parents_);
  if (c->order_.size() != c->parents_.size() || c->parents_.empty()) {
    if (err) *err = psx + ": invalid skeleton";
    return nullptr;
  }
  c->detect_board_bones();
  return c;
}

void Character::detect_board_bones() {
  board_bones_.assign(parents_.size(), 0);
  if (mesh_->anim_count() == 0) return;
  uint32_t n = 0;
  const auto d = mesh_->animation(0, &n);
  if (d.empty() || n == 0) return;
  const size_t nb = parents_.size();
  std::vector<phys::BonePose> pose;
  if (mesh_->stride() == 12) {
    pose.assign(nb, phys::BonePose{});
    for (size_t b = 0; b < nb; ++b)
      for (int k = 0; k < 9; ++k) {
        pose[b].R.m[k / 3][k % 3] = d[b * 12 + k];
        if (k < 3) pose[b].t[k] = d[b * 12 + 9 + k];
      }
  } else {
    phys::compose_pose(parents_, order_, d.data(), &pose);
  }
  struct Bounds {
    float minx = 1e9f, miny = 1e9f, minz = 1e9f;
    float maxx = -1e9f, maxy = -1e9f, maxz = -1e9f;
    float sumy = 0.0f;
    size_t count = 0;
  };
  std::vector<Bounds> bs(nb);
  float all_miny = 1e9f, all_maxy = -1e9f;
  const auto src = mesh_->vertices();
  for (const ThpsVertex& v : src) {
    const size_t b = v.part < nb ? v.part : 0;
    const phys::BonePose& bp = pose[b];
    const float px = (bp.R.m[0][0] * v.pos[0] + bp.R.m[0][1] * v.pos[1] + bp.R.m[0][2] * v.pos[2]) / 4096.0f + bp.t[0] / 16.0f;
    const float py = -((bp.R.m[1][0] * v.pos[0] + bp.R.m[1][1] * v.pos[1] + bp.R.m[1][2] * v.pos[2]) / 4096.0f + bp.t[1] / 16.0f);
    const float pz = (bp.R.m[2][0] * v.pos[0] + bp.R.m[2][1] * v.pos[1] + bp.R.m[2][2] * v.pos[2]) / 4096.0f + bp.t[2] / 16.0f;
    Bounds& bb = bs[b];
    bb.minx = std::min(bb.minx, px); bb.miny = std::min(bb.miny, py); bb.minz = std::min(bb.minz, pz);
    bb.maxx = std::max(bb.maxx, px); bb.maxy = std::max(bb.maxy, py); bb.maxz = std::max(bb.maxz, pz);
    bb.sumy += py;
    ++bb.count;
    all_miny = std::min(all_miny, py);
    all_maxy = std::max(all_maxy, py);
  }
  const float all_h = std::max(1.0f, all_maxy - all_miny);
  for (size_t b = 0; b < nb; ++b) {
    if (bs[b].count == 0) continue;
    const float cy = bs[b].sumy / static_cast<float>(bs[b].count);
    const float ex = bs[b].maxx - bs[b].minx;
    const float ey = bs[b].maxy - bs[b].miny;
    const float ez = bs[b].maxz - bs[b].minz;
    const float hspan = std::max(ex, ez);
    if (cy < all_miny + 0.16f * all_h && (hspan > 2.2f * std::max(0.5f, ey) || hspan > 0.34f * all_h)) {
      board_bones_[b] = 1;
    }
  }
}

bool Character::set_animation(uint32_t id) {
  if (id == anim_) return true;
  uint32_t n = 0;
  const auto d = mesh_->animation(id, &n);
  if (d.empty()) return false;
  frames_data_.assign(d.begin(), d.end());
  frames_ = n;
  anim_ = id;
  return true;
}

const std::vector<ThpsVertex>& Character::skin(uint32_t frame, Vec3 pos, float yaw, float scale, float flip, bool hide_board) {
  if (frames_ == 0) { const auto src = source_vertices(); out_.assign(src.begin(), src.end()); return out_; }
  frame %= frames_;
  return skin_bones(frames_data_.data() + static_cast<size_t>(frame) * parents_.size() * mesh_->stride(), pos, yaw, scale, flip, hide_board);
}

const std::vector<ThpsVertex>& Character::skin_bones(const int16_t* bone_data, Vec3 pos, float yaw, float scale, float flip, bool hide_board) {
  const auto src = source_vertices();
  out_.assign(src.begin(), src.end());
  const size_t bones = parents_.size();
  std::vector<phys::BonePose> pose;
  if (mesh_->stride() == 12) {  // pre-composed character-space transforms (packet 0x2A)
    pose.assign(bones, phys::BonePose{});
    for (size_t b = 0; b < bones; ++b)
      for (int k = 0; k < 9; ++k) {
        pose[b].R.m[k / 3][k % 3] = bone_data[b * 12 + k];
        if (k < 3) pose[b].t[k] = bone_data[b * 12 + 9 + k];
      }
  } else {
    phys::compose_pose(parents_, order_, bone_data, &pose);
  }
  const float cy = std::cos(yaw), sy = std::sin(yaw);
  const float cf = std::cos(flip), sf = std::sin(flip);
  for (size_t i = 0; i < out_.size(); ++i) {
    const ThpsVertex& v = src[i];
    if (hide_board && v.part < board_bones_.size() && board_bones_[v.part] != 0) {
      out_[i].pos[0] = pos.x;
      out_[i].pos[1] = pos.y;
      out_[i].pos[2] = pos.z;
      continue;
    }
    const phys::BonePose& b = pose[v.part < bones ? v.part : 0];
    float w[3];
    for (int r = 0; r < 3; ++r)
      w[r] = (b.R.m[r][0] * v.pos[0] + b.R.m[r][1] * v.pos[1] + b.R.m[r][2] * v.pos[2]) / 4096.0f + b.t[r] / 16.0f;
    // PS1 character space (+Y down) -> Y-up, then heading rotation about the vertical axis.
    // Body flip: pitch about the horizontal axis through the middle of the body (roughly 40 units up).
    if (flip != 0.0f) {
      const float dy = w[1] + 40.0f, dz = w[2];
      w[1] = -40.0f + dy * cf - dz * sf;
      w[2] = dy * sf + dz * cf;
    }
    const float x = w[0] * scale, y = -w[1] * scale, z = w[2] * scale;
    out_[i].pos[0] = pos.x + cy * x + sy * z;
    out_[i].pos[1] = pos.y + y;
    out_[i].pos[2] = pos.z - sy * x + cy * z;
  }
  return out_;
}

const std::vector<ThpsVertex>& Character::skin_oriented(uint32_t frame, Vec3 pos, const float m[9], float scale, float flip, bool hide_board) {
  const auto src = source_vertices();
  out_.assign(src.begin(), src.end());
  if (frames_ == 0) return out_;
  frame %= frames_;
  const int16_t* bone_data = frames_data_.data() + static_cast<size_t>(frame) * parents_.size() * mesh_->stride();
  const size_t bones = parents_.size();
  std::vector<phys::BonePose> pose;
  if (mesh_->stride() == 12) {
    pose.assign(bones, phys::BonePose{});
    for (size_t b = 0; b < bones; ++b)
      for (int k = 0; k < 9; ++k) {
        pose[b].R.m[k / 3][k % 3] = bone_data[b * 12 + k];
        if (k < 3) pose[b].t[k] = bone_data[b * 12 + 9 + k];
      }
  } else {
    phys::compose_pose(parents_, order_, bone_data, &pose);
  }
  const float cf = std::cos(flip), sf = std::sin(flip);
  for (size_t i = 0; i < out_.size(); ++i) {
    const ThpsVertex& v = src[i];
    if (hide_board && v.part < board_bones_.size() && board_bones_[v.part] != 0) {
      out_[i].pos[0] = pos.x;
      out_[i].pos[1] = pos.y;
      out_[i].pos[2] = pos.z;
      continue;
    }
    const phys::BonePose& b = pose[v.part < bones ? v.part : 0];
    float w[3];
    for (int r = 0; r < 3; ++r)
      w[r] = (b.R.m[r][0] * v.pos[0] + b.R.m[r][1] * v.pos[1] + b.R.m[r][2] * v.pos[2]) / 4096.0f + b.t[r] / 16.0f;
    if (flip != 0.0f) {  // the same body flip as `skin_bones`
      const float dy = w[1] + 40.0f, dz = w[2];
      w[1] = -40.0f + dy * cf - dz * sf;
      w[2] = dy * sf + dz * cf;
    }
    const float x = w[0] * scale, y = -w[1] * scale, z = w[2] * scale;
    out_[i].pos[0] = pos.x + m[0] * x + m[1] * y + m[2] * z;
    out_[i].pos[1] = pos.y + m[3] * x + m[4] * y + m[5] * z;
    out_[i].pos[2] = pos.z + m[6] * x + m[7] * y + m[8] * z;
  }
  return out_;
}

}  // namespace thps
