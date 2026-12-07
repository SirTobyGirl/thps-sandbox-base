// Self-contained GLES 3.0 renderer for THPS-Powerwash:
// - Uploads the multi-stain splot geometry once and streams modified 1024-vertex dirt chunks via glBufferSubData.
// - Draws pressurized water jet streams from the handheld nozzle, velocity-stretched airborne droplets,
//   and surface-aligned ramp/quarter-pipe water runoff rivulets that drain away smoothly.
// - Captures far-away fixed helicopter snapshots into offscreen GLES 3.0 textures every 5% cleaned and
//   plays them back as a framed timelapse sequence when the level reaches 100% clean.
#pragma once

#include "gl_api.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "camera_view.h"
#include "experiments/powerwash/powerwash_shader.h"
#include "experiments/powerwash/powerwash_sim.h"
#include "renderer.h"
#include "vmath.h"

namespace thps::experiments::powerwash {

struct SprayVertex {
  float pos[3];
  float uv_seed_alpha[4];
};

struct HelicopterPhoto {
  GLuint tex = 0;
  int clean_pct = 0;
};

class PowerwashGl {
 public:
  static constexpr int kPhotoW = 512;
  static constexpr int kPhotoH = 288;

  ~PowerwashGl() { release(); }

  bool init(std::string* err = nullptr) {
    if (grime_prog_) return true;
    grime_prog_ = build_program(kGrimeVert, kGrimeFrag, err);
    if (!grime_prog_) return false;
    grime_u_mvp_ = glGetUniformLocation(grime_prog_, "u_mvp");
    grime_u_cam_ = glGetUniformLocation(grime_prog_, "u_cam_pos");

    spray_prog_ = build_program(kSprayVert, kSprayFrag, err);
    if (!spray_prog_) {
      release();
      return false;
    }
    spray_u_mvp_ = glGetUniformLocation(spray_prog_, "u_mvp");

    photo_prog_ = build_program(kPhotoVert, kPhotoFrag, err);
    if (!photo_prog_) {
      release();
      return false;
    }
    photo_u_tex_ = glGetUniformLocation(photo_prog_, "u_photo");

    glGenVertexArrays(1, &grime_vao_);
    glGenBuffers(1, &grime_static_vbo_);
    glGenBuffers(1, &grime_dirt_vbo_);
    glGenBuffers(1, &grime_ibo_);
    glBindVertexArray(grime_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, grime_static_vbo_);
    const GLsizei stride = static_cast<GLsizei>(sizeof(GrimeStaticVertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GrimeStaticVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GrimeStaticVertex, normal)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(GrimeStaticVertex, stain_w)));
    glBindBuffer(GL_ARRAY_BUFFER, grime_dirt_vbo_);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, static_cast<GLsizei>(sizeof(float)), nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, grime_ibo_);
    glBindVertexArray(0);

    glGenVertexArrays(1, &spray_vao_);
    glGenBuffers(1, &spray_vbo_);
    glGenBuffers(1, &spray_ibo_);
    glBindVertexArray(spray_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, spray_vbo_);
    const GLsizei s_stride = static_cast<GLsizei>(sizeof(SprayVertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, s_stride, reinterpret_cast<void*>(offsetof(SprayVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, s_stride, reinterpret_cast<void*>(offsetof(SprayVertex, uv_seed_alpha)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, spray_ibo_);
    glBindVertexArray(0);

    // Framed centered quad for helicopter timelapse playback (~82% viewport height/width).
    const float quad[6][4] = {
        {-0.82f, -0.78f, 0.0f, 0.0f},
        { 0.82f, -0.78f, 1.0f, 0.0f},
        { 0.82f,  0.78f, 1.0f, 1.0f},
        {-0.82f, -0.78f, 0.0f, 0.0f},
        { 0.82f,  0.78f, 1.0f, 1.0f},
        {-0.82f,  0.78f, 0.0f, 1.0f},
    };
    glGenVertexArrays(1, &photo_vao_);
    glGenBuffers(1, &photo_vbo_);
    glBindVertexArray(photo_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, photo_vbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(quad)), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
    glBindVertexArray(0);

    return glGetError() == GL_NO_ERROR;
  }

  void clear_photos() {
    for (const HelicopterPhoto& p : photos_) {
      if (p.tex) glDeleteTextures(1, &p.tex);
    }
    photos_.clear();
  }

  void release() {
    clear_photos();
    if (capture_rbo_) glDeleteRenderbuffers(1, &capture_rbo_);
    if (capture_fbo_) glDeleteFramebuffers(1, &capture_fbo_);
    if (photo_vbo_) glDeleteBuffers(1, &photo_vbo_);
    if (photo_vao_) glDeleteVertexArrays(1, &photo_vao_);
    if (grime_ibo_) glDeleteBuffers(1, &grime_ibo_);
    if (grime_dirt_vbo_) glDeleteBuffers(1, &grime_dirt_vbo_);
    if (grime_static_vbo_) glDeleteBuffers(1, &grime_static_vbo_);
    if (grime_vao_) glDeleteVertexArrays(1, &grime_vao_);
    if (spray_ibo_) glDeleteBuffers(1, &spray_ibo_);
    if (spray_vbo_) glDeleteBuffers(1, &spray_vbo_);
    if (spray_vao_) glDeleteVertexArrays(1, &spray_vao_);
    if (photo_prog_) glDeleteProgram(photo_prog_);
    if (spray_prog_) glDeleteProgram(spray_prog_);
    if (grime_prog_) glDeleteProgram(grime_prog_);
    capture_fbo_ = capture_rbo_ = 0;
    photo_vao_ = photo_vbo_ = 0;
    grime_vao_ = grime_static_vbo_ = grime_dirt_vbo_ = grime_ibo_ = 0;
    spray_vao_ = spray_vbo_ = spray_ibo_ = 0;
    grime_prog_ = spray_prog_ = photo_prog_ = 0;
    grime_u_mvp_ = grime_u_cam_ = spray_u_mvp_ = photo_u_tex_ = -1;
    grime_index_count_ = 0;
    synced_epoch_ = 0;
    has_synced_ = false;
    spray_verts_.clear();
    spray_indices_.clear();
  }

  void sync(PowerwashSim& sim) {
    if (!grime_prog_) return;
    if (!has_synced_ || synced_epoch_ != sim.mesh_epoch()) {
      const auto& sv = sim.static_verts();
      const auto& idx = sim.indices();
      const auto& dirt = sim.dirt();
      grime_index_count_ = static_cast<GLsizei>(idx.size());
      if (!sv.empty() && !idx.empty()) {
        glBindVertexArray(grime_vao_);
        glBindBuffer(GL_ARRAY_BUFFER, grime_static_vbo_);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sv.size() * sizeof(GrimeStaticVertex)), sv.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, grime_dirt_vbo_);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(dirt.size() * sizeof(float)), dirt.data(), GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, grime_ibo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
        glBindVertexArray(0);
      }
      sim.clear_dirty_chunks();
      synced_epoch_ = sim.mesh_epoch();
      has_synced_ = true;
      return;
    }

    if (sim.any_dirt_dirty() && grime_index_count_ > 0) {
      const auto& dirt = sim.dirt();
      const size_t n_verts = dirt.size();
      const size_t n_chunks = sim.chunk_count();
      glBindBuffer(GL_ARRAY_BUFFER, grime_dirt_vbo_);
      for (size_t c = 0; c < n_chunks; ++c) {
        if (!sim.is_chunk_dirty(c)) continue;
        const size_t start = c * kDirtChunkVerts;
        const size_t count = std::min(kDirtChunkVerts, n_verts - start);
        glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(start * sizeof(float)),
                        static_cast<GLsizeiptr>(count * sizeof(float)), dirt.data() + start);
      }
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      sim.clear_dirty_chunks();
    }
  }

  // Captures a far-away fixed helicopter aerial snapshot of the level + current multi-stain splots into a GL texture.
  bool capture_helicopter_photo(Renderer* level_renderer, PowerwashSim& sim, int clean_pct) {
    if (!grime_prog_) return false;
    sync(sim);

    if (!capture_fbo_) {
      glGenFramebuffers(1, &capture_fbo_);
      glGenRenderbuffers(1, &capture_rbo_);
      glBindRenderbuffer(GL_RENDERBUFFER, capture_rbo_);
      glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kPhotoW, kPhotoH);
      glBindFramebuffer(GL_FRAMEBUFFER, capture_fbo_);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, capture_rbo_);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    GLint prev_fbo = 0;
    GLint prev_vp[4] = {0, 0, 1, 1};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    glGetIntegerv(GL_VIEWPORT, prev_vp);

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kPhotoW, kPhotoH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glBindFramebuffer(GL_FRAMEBUFFER, capture_fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
      glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
      glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
      glDeleteTextures(1, &tex);
      return false;
    }

    glViewport(0, 0, kPhotoW, kPhotoH);
    glDepthMask(GL_TRUE);
    glClearColor(0.38f, 0.62f, 0.86f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    CamView heli_cam{};
    Mat4 heli_vp{};
    sim.compute_helicopter_camera(&heli_cam, &heli_vp, static_cast<float>(kPhotoW) / static_cast<float>(kPhotoH));

    if (level_renderer) {
      RenderSettings rs;
      rs.scene_only = true;
      rs.include_characters = false;
      level_renderer->draw(heli_vp, rs);
    }
    draw_grime_only(heli_vp, heli_cam);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
    glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);

    photos_.push_back({tex, clean_pct});
    return true;
  }

  void draw_timelapse_photo(size_t index) const {
    if (!photo_prog_ || index >= photos_.size() || !photos_[index].tex) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(photo_prog_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, photos_[index].tex);
    glUniform1i(photo_u_tex_, 0);
    glBindVertexArray(photo_vao_);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
  }

  size_t photo_count() const { return photos_.size(); }
  int photo_clean_pct(size_t index) const { return index < photos_.size() ? photos_[index].clean_pct : 0; }

  void draw(const Mat4& view_proj, const CamView& cam, PowerwashSim& sim) {
    if (!grime_prog_) return;
    sync(sim);

    const auto& drops = sim.drops();
    const auto& streams = sim.streams();
    const bool has_stream = streams[0].active || streams[1].active;
    if (grime_index_count_ == 0 && drops.empty() && !has_stream) return;

    // 1. Multi-stain splots (Radioactive, Mud, Grime, Graffiti) on ground & skateable objects.
    if (grime_index_count_ > 0) {
      draw_grime_only(view_proj, cam);
    }

    // 2. Pressurized water streams, airborne spray droplets, and ramp/quarter-pipe runoff rivulets.
    if (!drops.empty() || has_stream) {
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LEQUAL);
      glDepthMask(GL_FALSE);
      glEnable(GL_BLEND);
      glBlendEquation(GL_FUNC_ADD);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

      spray_verts_.clear();
      spray_indices_.clear();
      spray_verts_.reserve(drops.size() * 4 + 24);
      spray_indices_.reserve(drops.size() * 6 + 36);

      const Vec3 cam_r = pw_safe_norm(cam.right, {1.0f, 0.0f, 0.0f});
      const Vec3 cam_u = pw_safe_norm(cam.up, {0.0f, 1.0f, 0.0f});
      const Vec3 cam_f = pw_safe_norm(cam.fwd, {0.0f, 0.0f, 1.0f});

      auto emit_stream_ribbon = [&](Vec3 p0, Vec3 p1, Vec3 side_axis, float hw0, float hw1, float seed) {
        const uint32_t base = static_cast<uint32_t>(spray_verts_.size());
        const Vec3 a = p0 - side_axis * hw0;
        const Vec3 b = p0 + side_axis * hw0;
        const Vec3 c = p1 + side_axis * hw1;
        const Vec3 d = p1 - side_axis * hw1;
        spray_verts_.push_back({{a.x, a.y, a.z}, {-0.75f, -0.78f, seed, 0.95f}});
        spray_verts_.push_back({{b.x, b.y, b.z}, { 0.75f, -0.78f, seed, 0.95f}});
        spray_verts_.push_back({{c.x, c.y, c.z}, { 0.88f,  0.84f, seed, 0.85f}});
        spray_verts_.push_back({{d.x, d.y, d.z}, {-0.88f,  0.84f, seed, 0.85f}});
        const uint32_t idx[6] = {base + 0, base + 1, base + 2, base + 0, base + 2, base + 3};
        spray_indices_.insert(spray_indices_.end(), idx, idx + 6);
      };

      for (const WaterStream& ws : streams) {
        if (!ws.active) continue;
        const Vec3 seg = ws.end - ws.start;
        if (dot(seg, seg) < 1.0f) continue;
        const Vec3 sdir = pw_safe_norm(seg, {0.0f, -1.0f, 0.0f});
        const Vec3 fan_r = pw_safe_norm(ws.fan_right, cam_r);
        emit_stream_ribbon(ws.start, ws.end, fan_r, ws.start_half_w, ws.end_half_w, ws.seed);
        const Vec3 cam_perp = pw_safe_norm(cross(cam_f, sdir), cam_u);
        const float core_w0 = std::max(1.2f, ws.start_half_w * 0.65f);
        const float core_w1 = std::max(2.6f, std::min(ws.end_half_w * 0.55f, 8.5f));
        emit_stream_ribbon(ws.start, ws.end, cam_perp, core_w0, core_w1, ws.seed + 1.57f);
      }

      const float uvs[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
      for (const WaterDrop& d : drops) {
        Vec3 axis_u = cam_r;
        Vec3 axis_v = cam_u;
        float half_u = d.radius;
        float half_v = d.radius;
        Vec3 center = d.pos;

        if (d.phase == WaterPhase::SurfaceFlow) {
          // Surface-hugging wet rivulet running down ramps / quarter pipes, pooling & draining on flats!
          const Vec3 n = pw_safe_norm(d.surface_n, {0.0f, 1.0f, 0.0f});
          const Vec3 flow = d.vel - n * dot(d.vel, n);
          const float fspd = std::sqrt(dot(flow, flow));
          const Vec3 ref = std::fabs(n.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
          axis_u = fspd > 0.4f ? (flow * (1.0f / fspd)) : pw_safe_norm(cross(ref, n), {1.0f, 0.0f, 0.0f});
          axis_v = pw_safe_norm(cross(n, axis_u), {0.0f, 0.0f, 1.0f});
          const float drain_scale = 0.45f + 0.55f * std::clamp(d.alpha, 0.0f, 1.0f);
          half_u = std::clamp(d.radius * (1.1f + fspd * 0.24f), d.radius, d.radius * 3.8f) * drain_scale;
          half_v = d.radius * (fspd > 2.0f ? 0.72f : 1.15f) * drain_scale;
          center = d.pos + n * 0.45f - axis_u * std::min(fspd * 0.35f, half_u * 0.4f);
        } else {
          const Vec3 motion = d.pos - d.prev_pos;
          const float vx = dot(motion, cam_r);
          const float vy = dot(motion, cam_u);
          const float plen = std::sqrt(vx * vx + vy * vy);
          if (plen > 2.0f) {
            axis_u = pw_safe_norm(cam_r * vx + cam_u * vy, cam_r);
            axis_v = pw_safe_norm(cross(cam_f, axis_u), cam_u);
            half_u = std::clamp(d.radius + plen * 0.45f, d.radius, d.radius * 3.2f);
            half_v = d.radius * 0.85f;
            center = d.pos - motion * 0.25f;
          }
        }

        const uint32_t base = static_cast<uint32_t>(spray_verts_.size());
        const float drop_alpha = std::clamp(d.alpha, 0.0f, 1.0f);
        for (int k = 0; k < 4; ++k) {
          const Vec3 p = center + axis_u * (uvs[k][0] * half_u) + axis_v * (uvs[k][1] * half_v);
          spray_verts_.push_back({{p.x, p.y, p.z}, {uvs[k][0], uvs[k][1], d.seed, drop_alpha}});
        }
        const uint32_t idx[6] = {base + 0, base + 1, base + 2, base + 0, base + 2, base + 3};
        spray_indices_.insert(spray_indices_.end(), idx, idx + 6);
      }

      glDisable(GL_CULL_FACE);
      glUseProgram(spray_prog_);
      glUniformMatrix4fv(spray_u_mvp_, 1, GL_FALSE, view_proj.m);
      glBindVertexArray(spray_vao_);
      glBindBuffer(GL_ARRAY_BUFFER, spray_vbo_);
      glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(spray_verts_.size() * sizeof(SprayVertex)), spray_verts_.data(), GL_STREAM_DRAW);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, spray_ibo_);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(spray_indices_.size() * sizeof(uint32_t)), spray_indices_.data(), GL_STREAM_DRAW);
      glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(spray_indices_.size()), GL_UNSIGNED_INT, nullptr);

      glBindVertexArray(0);
      glDisable(GL_BLEND);
      glDepthMask(GL_TRUE);
    }
  }

 private:
  void draw_grime_only(const Mat4& view_proj, const CamView& cam) const {
    if (!grime_prog_ || grime_index_count_ <= 0) return;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(grime_prog_);
    glUniformMatrix4fv(grime_u_mvp_, 1, GL_FALSE, view_proj.m);
    glUniform3f(grime_u_cam_, cam.pos.x, cam.pos.y, cam.pos.z);

    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CW);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-2.0f, -4.0f);

    glBindVertexArray(grime_vao_);
    glDrawElements(GL_TRIANGLES, grime_index_count_, GL_UNSIGNED_INT, nullptr);

    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
  }

  GLuint grime_prog_ = 0;
  GLint grime_u_mvp_ = -1;
  GLint grime_u_cam_ = -1;
  GLuint grime_vao_ = 0, grime_static_vbo_ = 0, grime_dirt_vbo_ = 0, grime_ibo_ = 0;
  GLsizei grime_index_count_ = 0;
  uint64_t synced_epoch_ = 0;
  bool has_synced_ = false;

  GLuint spray_prog_ = 0;
  GLint spray_u_mvp_ = -1;
  GLuint spray_vao_ = 0, spray_vbo_ = 0, spray_ibo_ = 0;
  std::vector<SprayVertex> spray_verts_;
  std::vector<uint32_t> spray_indices_;

  GLuint photo_prog_ = 0;
  GLint photo_u_tex_ = -1;
  GLuint photo_vao_ = 0, photo_vbo_ = 0;
  GLuint capture_fbo_ = 0, capture_rbo_ = 0;
  std::vector<HelicopterPhoto> photos_;
};

}  // namespace thps::experiments::powerwash
