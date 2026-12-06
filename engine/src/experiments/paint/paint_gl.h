// Self-contained GLES 3.0 renderer for THPS-Paint's persistent surface fluid coat and falling fluid globs.
// Wired via Renderer::set_post_scene so zero core engine files need to change.
// Uses an exponentially-grown persistent VBO/IBO (up to FluidSim::max_splats) with O(1) incremental glBufferSubData
// updates so painting an entire level (up to 65,536 splats) stays fast with zero per-frame rebuilds.
#pragma once
#include "gl_api.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "camera_view.h"
#include "experiments/paint/paint_cans.h"
#include "experiments/paint/paint_fluid.h"
#include "experiments/paint/paint_shader.h"
#include "renderer.h"
#include "vmath.h"

namespace thps::experiments::paint {

struct PaintVertex {
  float pos[3];
  float normal[3];
  float color[3];
  float uv_seed_mode[4];  // xy = [-1,1] local quad UV, z = organic seed, w = 0 surface / 1 falling glob
};

class PaintGl {
 public:
  ~PaintGl() { release(); }

  bool init(std::string* err = nullptr) {
    if (program_) return true;
    program_ = build_program(kPaintVert, kPaintFrag, err);
    if (!program_) return false;
    u_mvp_ = glGetUniformLocation(program_, "u_mvp");
    u_cam_pos_ = glGetUniformLocation(program_, "u_cam_pos");

    init_mesh(splat_vao_, splat_vbo_, splat_ibo_);
    init_mesh(drop_vao_, drop_vbo_, drop_ibo_);
    init_mesh(can_vao_, can_vbo_, can_ibo_);
    return glGetError() == GL_NO_ERROR;
  }

  void release() {
    if (splat_ibo_) glDeleteBuffers(1, &splat_ibo_);
    if (splat_vbo_) glDeleteBuffers(1, &splat_vbo_);
    if (splat_vao_) glDeleteVertexArrays(1, &splat_vao_);
    if (drop_ibo_) glDeleteBuffers(1, &drop_ibo_);
    if (drop_vbo_) glDeleteBuffers(1, &drop_vbo_);
    if (drop_vao_) glDeleteVertexArrays(1, &drop_vao_);
    if (can_ibo_) glDeleteBuffers(1, &can_ibo_);
    if (can_vbo_) glDeleteBuffers(1, &can_vbo_);
    if (can_vao_) glDeleteVertexArrays(1, &can_vao_);
    if (program_) glDeleteProgram(program_);
    splat_vao_ = splat_vbo_ = splat_ibo_ = 0;
    drop_vao_ = drop_vbo_ = drop_ibo_ = 0;
    can_vao_ = can_vbo_ = can_ibo_ = 0;
    program_ = 0;
    u_mvp_ = u_cam_pos_ = -1;
    splat_index_count_ = 0;
    gpu_splat_cap_ = 0;
    synced_seq_ = 0;
    synced_clear_epoch_ = 0;
    has_synced_ = false;
    full_upload_verts_.clear();
    full_upload_indices_.clear();
    drop_verts_.clear();
    drop_indices_.clear();
    can_verts_.clear();
    can_indices_.clear();
  }

  // Synchronises GPU splat buffer in O(1) incremental glBufferSubData per modified slot (full upload only on resize/clear).
  void sync_splats(const FluidSim& sim) {
    if (!program_) return;
    const auto& splats = sim.splats();
    const size_t count = splats.size();

    if (count == 0) {
      splat_index_count_ = 0;
      synced_seq_ = sim.write_seq();
      synced_clear_epoch_ = sim.clear_epoch();
      has_synced_ = true;
      return;
    }

    const bool epoch_changed = !has_synced_ || synced_clear_epoch_ != sim.clear_epoch();
    const bool need_grow = count > gpu_splat_cap_;
    const uint64_t seq_now = sim.write_seq();
    const uint64_t delta = (!epoch_changed && seq_now >= synced_seq_) ? (seq_now - synced_seq_) : (kChangeLogSize + 1);
    const bool need_full = epoch_changed || need_grow || delta > kChangeLogSize;

    if (need_full) {
      if (need_grow) {
        size_t new_cap = std::max<size_t>(gpu_splat_cap_ ? gpu_splat_cap_ : 4096, count);
        while (new_cap < count) new_cap *= 2;
        new_cap = std::min(new_cap, std::max(count, sim.max_splats()));
        gpu_splat_cap_ = new_cap;

        full_upload_indices_.resize(gpu_splat_cap_ * 6);
        for (size_t s = 0; s < gpu_splat_cap_; ++s) {
          const uint32_t base = static_cast<uint32_t>(s * 4);
          full_upload_indices_[s * 6 + 0] = base + 0;
          full_upload_indices_[s * 6 + 1] = base + 1;
          full_upload_indices_[s * 6 + 2] = base + 2;
          full_upload_indices_[s * 6 + 3] = base + 0;
          full_upload_indices_[s * 6 + 4] = base + 2;
          full_upload_indices_[s * 6 + 5] = base + 3;
        }
        glBindVertexArray(splat_vao_);
        glBindBuffer(GL_ARRAY_BUFFER, splat_vbo_);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(gpu_splat_cap_ * 4 * sizeof(PaintVertex)), nullptr, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, splat_ibo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(full_upload_indices_.size() * sizeof(uint32_t)),
                     full_upload_indices_.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
      }

      full_upload_verts_.resize(count * 4);
      for (size_t s = 0; s < count; ++s) {
        build_splat_quad(splats[s], &full_upload_verts_[s * 4]);
      }
      glBindBuffer(GL_ARRAY_BUFFER, splat_vbo_);
      glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(full_upload_verts_.size() * sizeof(PaintVertex)),
                      full_upload_verts_.data());
      glBindBuffer(GL_ARRAY_BUFFER, 0);
    } else if (delta > 0) {
      glBindBuffer(GL_ARRAY_BUFFER, splat_vbo_);
      PaintVertex quad[4];
      for (uint64_t seq = synced_seq_; seq < seq_now; ++seq) {
        const uint32_t slot = sim.change_slot_at(seq);
        if (slot >= count) continue;
        build_splat_quad(splats[slot], quad);
        glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(static_cast<size_t>(slot) * 4 * sizeof(PaintVertex)),
                        static_cast<GLsizeiptr>(sizeof(quad)), quad);
      }
      glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

    splat_index_count_ = static_cast<GLsizei>(count * 6);
    synced_seq_ = seq_now;
    synced_clear_epoch_ = sim.clear_epoch();
    has_synced_ = true;
  }

  // Draws persistent surface paint coat, 3D spinning paint cans, and velocity-stretched falling fluid globs.
  void draw(const Mat4& view_proj, const CamView& cam, const FluidSim& sim, const PaintCanManager* cans = nullptr) {
    if (!program_) return;
    sync_splats(sim);

    const auto& drops = sim.drops();
    const bool have_cans = cans != nullptr && !cans->cans().empty();
    if (splat_index_count_ == 0 && drops.empty() && !have_cans) return;

    glUseProgram(program_);
    glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, view_proj.m);
    glUniform3f(u_cam_pos_, cam.pos.x, cam.pos.y, cam.pos.z);

    // 0. Solid 3D spinning Paint Can collectables (depth-writing opaque pass).
    if (have_cans) {
      can_verts_.clear();
      can_indices_.clear();
      const float anim_t = static_cast<float>(cans->sim_ticks()) / 30.0f;
      for (const PaintCan& c : cans->cans()) {
        append_paint_can_mesh(c, anim_t, can_verts_, can_indices_);
      }
      if (!can_indices_.empty()) {
        glDisable(GL_CULL_FACE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);

        glBindVertexArray(can_vao_);
        glBindBuffer(GL_ARRAY_BUFFER, can_vbo_);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(can_verts_.size() * sizeof(PaintVertex)), can_verts_.data(), GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, can_ibo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(can_indices_.size() * sizeof(uint32_t)), can_indices_.data(), GL_STREAM_DRAW);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(can_indices_.size()), GL_UNSIGNED_INT, nullptr);
      }
    }

    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // 1. Persistent surface paint coat layered over the level textures (polygon offset prevents any z-fighting).
    if (splat_index_count_ > 0) {
      glEnable(GL_POLYGON_OFFSET_FILL);
      glPolygonOffset(-2.0f, -2.0f);
      glBindVertexArray(splat_vao_);
      glDrawElements(GL_TRIANGLES, splat_index_count_, GL_UNSIGNED_INT, nullptr);
      glDisable(GL_POLYGON_OFFSET_FILL);
    }

    // 2. Thick falling fluid globs pouring out the tail of the skateboard (even in mid-air).
    if (!drops.empty()) {
      drop_verts_.clear();
      drop_indices_.clear();
      drop_verts_.reserve(drops.size() * 4);
      drop_indices_.reserve(drops.size() * 6);

      const Vec3 cam_r = fluid_safe_norm(cam.right, {1.0f, 0.0f, 0.0f});
      const Vec3 cam_u = fluid_safe_norm(cam.up, {0.0f, 1.0f, 0.0f});
      const Vec3 cam_f = fluid_safe_norm(cam.fwd, {0.0f, 0.0f, 1.0f});

      for (const FluidDrop& d : drops) {
        const Vec3 motion = d.pos - d.prev_pos;
        const float vx = dot(motion, cam_r);
        const float vy = dot(motion, cam_u);
        const float plen = std::sqrt(vx * vx + vy * vy);

        Vec3 axis_u = cam_r;
        Vec3 axis_v = cam_u;
        float half_u = d.radius * 1.15f;
        float half_v = d.radius * 1.15f;
        Vec3 center = d.pos;
        if (plen > 2.0f) {
          axis_u = fluid_safe_norm(cam_r * vx + cam_u * vy, cam_r);
          axis_v = fluid_safe_norm(cross(cam_f, axis_u), cam_u);
          half_u = std::clamp(d.radius * 1.15f + plen * 0.42f, d.radius * 1.15f, d.radius * 2.85f);
          half_v = d.radius * 1.05f;
          center = d.pos - motion * 0.25f;
        }

        const size_t ci = static_cast<size_t>(d.color) % kPaletteCount;
        const float rgb[3] = {
            static_cast<float>(kPalette[ci][0]) / 255.0f,
            static_cast<float>(kPalette[ci][1]) / 255.0f,
            static_cast<float>(kPalette[ci][2]) / 255.0f,
        };

        const uint32_t base = static_cast<uint32_t>(drop_verts_.size());
        const float uvs[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
        for (int k = 0; k < 4; ++k) {
          const Vec3 p = center + axis_u * (uvs[k][0] * half_u) + axis_v * (uvs[k][1] * half_v);
          drop_verts_.push_back({{p.x, p.y, p.z}, {-cam_f.x, -cam_f.y, -cam_f.z}, {rgb[0], rgb[1], rgb[2]}, {uvs[k][0], uvs[k][1], d.seed, 1.0f}});
        }
        const uint32_t idx[6] = {base + 0, base + 1, base + 2, base + 0, base + 2, base + 3};
        drop_indices_.insert(drop_indices_.end(), idx, idx + 6);
      }

      glBindVertexArray(drop_vao_);
      glBindBuffer(GL_ARRAY_BUFFER, drop_vbo_);
      glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(drop_verts_.size() * sizeof(PaintVertex)), drop_verts_.data(), GL_STREAM_DRAW);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, drop_ibo_);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(drop_indices_.size() * sizeof(uint32_t)), drop_indices_.data(), GL_STREAM_DRAW);
      glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(drop_indices_.size()), GL_UNSIGNED_INT, nullptr);
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
  }

 private:
  static void append_paint_can_mesh(const PaintCan& can, float anim_t,
                                    std::vector<PaintVertex>& verts, std::vector<uint32_t>& idx) {
    constexpr int kSegs = 12;
    constexpr float kTwoPi = 6.2831853f;
    constexpr float kCanScale = 3.0f;  // 3x giant arcade paint can

    const float bob = std::sin(anim_t * 2.8f + can.phase) * 7.0f;
    const float yaw = anim_t * 2.0f + can.phase;
    const float box_yaw = -anim_t * 1.4f + can.phase;  // box counter-rotates smoothly in position around the can
    const float tilt = 0.22f;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float ct = std::cos(tilt), st = std::sin(tilt);
    const float bcy = std::cos(box_yaw), bsy = std::sin(box_yaw);

    const Vec3 center{can.pos.x, can.pos.y + bob, can.pos.z};
    auto xform_pt = [&](Vec3 lp) -> Vec3 {
      lp = lp * kCanScale;
      const float tx = lp.x * ct - lp.y * st;
      const float ty = lp.x * st + lp.y * ct;
      const float tz = lp.z;
      return {center.x + tx * cy + tz * sy, center.y + ty, center.z - tx * sy + tz * cy};
    };
    auto xform_n = [&](Vec3 ln) -> Vec3 {
      const float tx = ln.x * ct - ln.y * st;
      const float ty = ln.x * st + ln.y * ct;
      const float tz = ln.z;
      return fluid_safe_norm({tx * cy + tz * sy, ty, -tx * sy + tz * cy}, {0.0f, 1.0f, 0.0f});
    };
    auto xform_box_pt = [&](Vec3 lp) -> Vec3 {
      return {center.x + lp.x * bcy + lp.z * bsy, center.y + lp.y, center.z - lp.x * bsy + lp.z * bcy};
    };
    auto xform_box_n = [&](Vec3 ln) -> Vec3 {
      return fluid_safe_norm({ln.x * bcy + ln.z * bsy, ln.y, -ln.x * bsy + ln.z * bcy}, {0.0f, 1.0f, 0.0f});
    };

    const size_t ci = static_cast<size_t>(can.color) % kPaletteCount;
    const float paint_rgb[3] = {
        static_cast<float>(kPalette[ci][0]) / 255.0f,
        static_cast<float>(kPalette[ci][1]) / 255.0f,
        static_cast<float>(kPalette[ci][2]) / 255.0f,
    };
    const float metal_rgb[3] = {0.82f, 0.85f, 0.89f};
    const float band_rgb[3] = {0.96f, 0.96f, 0.96f};
    const float box_rgb[3] = {
        std::min(1.0f, paint_rgb[0] * 0.75f + 0.25f),
        std::min(1.0f, paint_rgb[1] * 0.75f + 0.25f),
        std::min(1.0f, paint_rgb[2] * 0.75f + 0.25f),
    };

    auto push_frustum = [&](float y0, float r0, float y1, float r1, const float rgb[3]) {
      const uint32_t base = static_cast<uint32_t>(verts.size());
      const float slope_y = (r0 - r1) / std::max(0.01f, y1 - y0);
      for (int s = 0; s <= kSegs; ++s) {
        const float ang = static_cast<float>(s) * (kTwoPi / static_cast<float>(kSegs));
        const float ca = std::cos(ang), sa = std::sin(ang);
        const Vec3 n = xform_n({ca, slope_y, sa});
        const Vec3 p0 = xform_pt({ca * r0, y0, sa * r0});
        const Vec3 p1 = xform_pt({ca * r1, y1, sa * r1});
        verts.push_back({{p0.x, p0.y, p0.z}, {n.x, n.y, n.z}, {rgb[0], rgb[1], rgb[2]}, {0.0f, 0.0f, 0.0f, 2.0f}});
        verts.push_back({{p1.x, p1.y, p1.z}, {n.x, n.y, n.z}, {rgb[0], rgb[1], rgb[2]}, {0.0f, 1.0f, 0.0f, 2.0f}});
      }
      for (int s = 0; s < kSegs; ++s) {
        const uint32_t a = base + static_cast<uint32_t>(s * 2);
        const uint32_t b = a + 1;
        const uint32_t c = a + 2;
        const uint32_t d = a + 3;
        idx.push_back(a); idx.push_back(b); idx.push_back(d);
        idx.push_back(a); idx.push_back(d); idx.push_back(c);
      }
    };
    auto push_cap = [&](float y, float r, float ny, const float rgb[3]) {
      const uint32_t c_idx = static_cast<uint32_t>(verts.size());
      const Vec3 n = xform_n({0.0f, ny, 0.0f});
      const Vec3 cp = xform_pt({0.0f, y, 0.0f});
      verts.push_back({{cp.x, cp.y, cp.z}, {n.x, n.y, n.z}, {rgb[0], rgb[1], rgb[2]}, {0.0f, 0.0f, 0.0f, 2.0f}});
      for (int s = 0; s <= kSegs; ++s) {
        const float ang = static_cast<float>(s) * (kTwoPi / static_cast<float>(kSegs));
        const Vec3 p = xform_pt({std::cos(ang) * r, y, std::sin(ang) * r});
        verts.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}, {rgb[0], rgb[1], rgb[2]}, {0.0f, 0.0f, 0.0f, 2.0f}});
      }
      for (int s = 0; s < kSegs; ++s) {
        idx.push_back(c_idx);
        idx.push_back(c_idx + 1 + static_cast<uint32_t>(s));
        idx.push_back(c_idx + 2 + static_cast<uint32_t>(s));
      }
    };
    // Adds one solid 3D box-frame beam between local box corners `a` and `b` with half-thickness `t`.
    auto push_box_bar = [&](Vec3 a, Vec3 b, float t, const float rgb[3]) {
      const Vec3 min_p{std::min(a.x, b.x) - t, std::min(a.y, b.y) - t, std::min(a.z, b.z) - t};
      const Vec3 max_p{std::max(a.x, b.x) + t, std::max(a.y, b.y) + t, std::max(a.z, b.z) + t};
      const Vec3 faces[6][4] = {
          {{min_p.x, min_p.y, max_p.z}, {max_p.x, min_p.y, max_p.z}, {max_p.x, max_p.y, max_p.z}, {min_p.x, max_p.y, max_p.z}},
          {{max_p.x, min_p.y, min_p.z}, {min_p.x, min_p.y, min_p.z}, {min_p.x, max_p.y, min_p.z}, {max_p.x, max_p.y, min_p.z}},
          {{max_p.x, min_p.y, max_p.z}, {max_p.x, min_p.y, min_p.z}, {max_p.x, max_p.y, min_p.z}, {max_p.x, max_p.y, max_p.z}},
          {{min_p.x, min_p.y, min_p.z}, {min_p.x, min_p.y, max_p.z}, {min_p.x, max_p.y, max_p.z}, {min_p.x, max_p.y, min_p.z}},
          {{min_p.x, max_p.y, max_p.z}, {max_p.x, max_p.y, max_p.z}, {max_p.x, max_p.y, min_p.z}, {min_p.x, max_p.y, min_p.z}},
          {{min_p.x, min_p.y, min_p.z}, {max_p.x, min_p.y, min_p.z}, {max_p.x, min_p.y, max_p.z}, {min_p.x, min_p.y, max_p.z}},
      };
      const Vec3 normals[6] = {
          {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f},
          {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
      };
      for (int f = 0; f < 6; ++f) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        const Vec3 wn = xform_box_n(normals[f]);
        for (int k = 0; k < 4; ++k) {
          const Vec3 wp = xform_box_pt(faces[f][k]);
          verts.push_back({{wp.x, wp.y, wp.z}, {wn.x, wn.y, wn.z}, {rgb[0], rgb[1], rgb[2]}, {0.0f, 0.0f, 0.0f, 2.0f}});
        }
        idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
        idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
      }
    };

    // 3x Spray-paint can silhouette rotating inside the box.
    push_cap(-17.0f, 10.6f, -1.0f, metal_rgb);
    push_frustum(-17.0f, 10.6f, -14.0f, 10.6f, metal_rgb);
    push_frustum(-14.0f, 10.0f, -3.0f, 10.0f, paint_rgb);
    push_frustum(-3.0f, 10.25f, 3.0f, 10.25f, band_rgb);
    push_frustum(3.0f, 10.0f, 10.0f, 10.0f, paint_rgb);
    push_frustum(10.0f, 10.6f, 12.0f, 10.6f, metal_rgb);
    push_frustum(12.0f, 10.0f, 16.5f, 4.6f, metal_rgb);
    push_frustum(16.5f, 4.4f, 21.5f, 4.4f, paint_rgb);
    push_cap(21.5f, 4.4f, 1.0f, paint_rgb);

    // Rotating 3D open-frame box cage surrounding the paint can (12 crisp glowing edges).
    constexpr float kBx = 46.0f;
    constexpr float kByLo = -58.0f;
    constexpr float kByHi = 72.0f;
    constexpr float kBar = 3.2f;
    const Vec3 c0{-kBx, kByLo, -kBx}, c1{ kBx, kByLo, -kBx}, c2{ kBx, kByLo,  kBx}, c3{-kBx, kByLo,  kBx};
    const Vec3 c4{-kBx, kByHi, -kBx}, c5{ kBx, kByHi, -kBx}, c6{ kBx, kByHi,  kBx}, c7{-kBx, kByHi,  kBx};
    // Bottom square, top square, and 4 vertical corner posts.
    push_box_bar(c0, c1, kBar, box_rgb); push_box_bar(c1, c2, kBar, box_rgb);
    push_box_bar(c2, c3, kBar, box_rgb); push_box_bar(c3, c0, kBar, box_rgb);
    push_box_bar(c4, c5, kBar, box_rgb); push_box_bar(c5, c6, kBar, box_rgb);
    push_box_bar(c6, c7, kBar, box_rgb); push_box_bar(c7, c4, kBar, box_rgb);
    push_box_bar(c0, c4, kBar, box_rgb); push_box_bar(c1, c5, kBar, box_rgb);
    push_box_bar(c2, c6, kBar, box_rgb); push_box_bar(c3, c7, kBar, box_rgb);
  }

  static void build_splat_quad(const SurfaceSplat& s, PaintVertex out[4]) {
    const Vec3 n = fluid_safe_norm(s.normal, {0.0f, 1.0f, 0.0f});
    Vec3 t = s.tangent - n * dot(s.tangent, n);
    if (dot(t, t) < 1e-6f) t = cross(n, {0.0f, 1.0f, 0.0f});
    if (dot(t, t) < 1e-6f) t = cross(n, {1.0f, 0.0f, 0.0f});
    t = fluid_safe_norm(t, {1.0f, 0.0f, 0.0f});
    const Vec3 b = fluid_safe_norm(cross(n, t), {0.0f, 0.0f, 1.0f});

    const Vec3 du = t * s.radius_u;
    const Vec3 dv = b * s.radius_v;
    const size_t ci = static_cast<size_t>(s.color) % kPaletteCount;
    const float rgb[3] = {
        static_cast<float>(kPalette[ci][0]) / 255.0f,
        static_cast<float>(kPalette[ci][1]) / 255.0f,
        static_cast<float>(kPalette[ci][2]) / 255.0f,
    };

    const float uvs[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
    for (int k = 0; k < 4; ++k) {
      const Vec3 p = s.pos + du * uvs[k][0] + dv * uvs[k][1];
      out[k] = {{p.x, p.y, p.z}, {n.x, n.y, n.z}, {rgb[0], rgb[1], rgb[2]}, {uvs[k][0], uvs[k][1], s.seed, 0.0f}};
    }
  }

  static void init_mesh(GLuint& vao, GLuint& vbo, GLuint& ibo) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ibo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    const GLsizei stride = static_cast<GLsizei>(sizeof(PaintVertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(PaintVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(PaintVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(PaintVertex, color)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(PaintVertex, uv_seed_mode)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    glBindVertexArray(0);
  }

  GLuint program_ = 0;
  GLint u_mvp_ = -1;
  GLint u_cam_pos_ = -1;

  GLuint splat_vao_ = 0, splat_vbo_ = 0, splat_ibo_ = 0;
  GLsizei splat_index_count_ = 0;
  size_t gpu_splat_cap_ = 0;
  uint64_t synced_seq_ = 0;
  uint64_t synced_clear_epoch_ = 0;
  bool has_synced_ = false;

  GLuint drop_vao_ = 0, drop_vbo_ = 0, drop_ibo_ = 0;
  GLuint can_vao_ = 0, can_vbo_ = 0, can_ibo_ = 0;

  std::vector<PaintVertex> full_upload_verts_;
  std::vector<uint32_t> full_upload_indices_;
  std::vector<PaintVertex> drop_verts_;
  std::vector<uint32_t> drop_indices_;
  std::vector<PaintVertex> can_verts_;
  std::vector<uint32_t> can_indices_;
};

}  // namespace thps::experiments::paint
