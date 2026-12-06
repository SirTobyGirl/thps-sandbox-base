// Self-contained GLES 3.0 renderer for THPS-Powerwash:
// - Uploads the static level grime mesh once, and streams only modified 1024-vertex dirt chunks via glBufferSubData.
// - Draws velocity-stretched pressurized water spray droplets from the skateboard.
// - Wired via Renderer::set_post_scene so zero core engine files need to change.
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
  float uv_seed[3];
};

class PowerwashGl {
 public:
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
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, s_stride, reinterpret_cast<void*>(offsetof(SprayVertex, uv_seed)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, spray_ibo_);
    glBindVertexArray(0);

    return glGetError() == GL_NO_ERROR;
  }

  void release() {
    if (grime_ibo_) glDeleteBuffers(1, &grime_ibo_);
    if (grime_dirt_vbo_) glDeleteBuffers(1, &grime_dirt_vbo_);
    if (grime_static_vbo_) glDeleteBuffers(1, &grime_static_vbo_);
    if (grime_vao_) glDeleteVertexArrays(1, &grime_vao_);
    if (spray_ibo_) glDeleteBuffers(1, &spray_ibo_);
    if (spray_vbo_) glDeleteBuffers(1, &spray_vbo_);
    if (spray_vao_) glDeleteVertexArrays(1, &spray_vao_);
    if (spray_prog_) glDeleteProgram(spray_prog_);
    if (grime_prog_) glDeleteProgram(grime_prog_);
    grime_vao_ = grime_static_vbo_ = grime_dirt_vbo_ = grime_ibo_ = 0;
    spray_vao_ = spray_vbo_ = spray_ibo_ = 0;
    grime_prog_ = spray_prog_ = 0;
    grime_u_mvp_ = grime_u_cam_ = spray_u_mvp_ = -1;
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

  void draw(const Mat4& view_proj, const CamView& cam, PowerwashSim& sim) {
    if (!grime_prog_) return;
    sync(sim);

    const auto& drops = sim.drops();
    if (grime_index_count_ == 0 && drops.empty()) return;

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // 1. Level-wide brown-and-grey liquid dirt coating (same CW front-face winding as Renderer::draw).
    if (grime_index_count_ > 0) {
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
    }

    // 2. Pressurized water spray droplets shooting from the board.
    if (!drops.empty()) {
      spray_verts_.clear();
      spray_indices_.clear();
      spray_verts_.reserve(drops.size() * 4);
      spray_indices_.reserve(drops.size() * 6);

      const Vec3 cam_r = pw_safe_norm(cam.right, {1.0f, 0.0f, 0.0f});
      const Vec3 cam_u = pw_safe_norm(cam.up, {0.0f, 1.0f, 0.0f});
      const Vec3 cam_f = pw_safe_norm(cam.fwd, {0.0f, 0.0f, 1.0f});

      for (const WaterDrop& d : drops) {
        const Vec3 motion = d.pos - d.prev_pos;
        const float vx = dot(motion, cam_r);
        const float vy = dot(motion, cam_u);
        const float plen = std::sqrt(vx * vx + vy * vy);

        Vec3 axis_u = cam_r;
        Vec3 axis_v = cam_u;
        float half_u = d.radius;
        float half_v = d.radius;
        Vec3 center = d.pos;
        if (plen > 2.0f) {
          axis_u = pw_safe_norm(cam_r * vx + cam_u * vy, cam_r);
          axis_v = pw_safe_norm(cross(cam_f, axis_u), cam_u);
          half_u = std::clamp(d.radius + plen * 0.45f, d.radius, d.radius * 3.2f);
          half_v = d.radius * 0.85f;
          center = d.pos - motion * 0.25f;
        }

        const uint32_t base = static_cast<uint32_t>(spray_verts_.size());
        const float uvs[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
        for (int k = 0; k < 4; ++k) {
          const Vec3 p = center + axis_u * (uvs[k][0] * half_u) + axis_v * (uvs[k][1] * half_v);
          spray_verts_.push_back({{p.x, p.y, p.z}, {uvs[k][0], uvs[k][1], d.seed}});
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
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
  }

 private:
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
};

}  // namespace thps::experiments::powerwash
