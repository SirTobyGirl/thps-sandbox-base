#include "experiments/ghosts/ghost_render.h"

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "experiments/ghosts/ghost_shaders.h"
#include "physics/skater.h"
#include "renderer.h"
#include "scene.h"

namespace thps::experiments::ghosts {

namespace {

struct ProxyVert {
  float pos[3];
  float norm[3];
};

struct ProxyBuilder {
  std::vector<ProxyVert> v;
  std::vector<uint32_t> idx;

  // Appends an axis-aligned box [x0..x1] x [y0..y1] x [z0..z1] with crisp outward normals.
  void add_box(float cx, float cy, float cz, float hx, float hy, float hz, float tilt_x_rad = 0.0f) {
    const float ct = std::cos(tilt_x_rad);
    const float st = std::sin(tilt_x_rad);
    auto xform_pt = [&](float x, float y, float z, float out[3]) {
      const float ry = y * ct - z * st;
      const float rz = y * st + z * ct;
      out[0] = cx + x;
      out[1] = cy + ry;
      out[2] = cz + rz;
    };
    auto xform_n = [&](float nx, float ny, float nz, float out[3]) {
      out[0] = nx;
      out[1] = ny * ct - nz * st;
      out[2] = ny * st + nz * ct;
    };

    const float faces[6][4][3] = {
        {{-hx, -hy, hz}, {hx, -hy, hz}, {hx, hy, hz}, {-hx, hy, hz}},      // +Z
        {{hx, -hy, -hz}, {-hx, -hy, -hz}, {-hx, hy, -hz}, {hx, hy, -hz}},  // -Z
        {{hx, -hy, hz}, {hx, -hy, -hz}, {hx, hy, -hz}, {hx, hy, hz}},      // +X
        {{-hx, -hy, -hz}, {-hx, -hy, hz}, {-hx, hy, hz}, {-hx, hy, -hz}},  // -X
        {{-hx, hy, hz}, {hx, hy, hz}, {hx, hy, -hz}, {-hx, hy, -hz}},      // +Y
        {{-hx, -hy, -hz}, {hx, -hy, -hz}, {hx, -hy, hz}, {-hx, -hy, hz}},  // -Y
    };
    const float normals[6][3] = {
        {0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0},
    };

    for (int f = 0; f < 6; ++f) {
      const uint32_t base = static_cast<uint32_t>(v.size());
      float n[3];
      xform_n(normals[f][0], normals[f][1], normals[f][2], n);
      for (int c = 0; c < 4; ++c) {
        ProxyVert pv{};
        xform_pt(faces[f][c][0], faces[f][c][1], faces[f][c][2], pv.pos);
        pv.norm[0] = n[0];
        pv.norm[1] = n[1];
        pv.norm[2] = n[2];
        v.push_back(pv);
      }
      idx.push_back(base + 0);
      idx.push_back(base + 1);
      idx.push_back(base + 2);
      idx.push_back(base + 0);
      idx.push_back(base + 2);
      idx.push_back(base + 3);
    }
  }
};

Mat4 make_pose_model(const GhostPose& pose) {
  float r[9];
  if (pose.has_body_mat) {
    for (int i = 0; i < 9; ++i) r[i] = pose.body_mat[i];
  } else {
    const float cy = std::cos(pose.yaw);
    const float sy = std::sin(pose.yaw);
    // Matches Character::skin rotation about +Y.
    r[0] = cy;  r[1] = 0.0f; r[2] = sy;
    r[3] = 0.0f; r[4] = 1.0f; r[5] = 0.0f;
    r[6] = -sy; r[7] = 0.0f; r[8] = cy;
  }

  // Column-major 4x4: column c is (r[0*3+c], r[1*3+c], r[2*3+c], 0), translation in column 3.
  Mat4 m{};
  m.m[0] = r[0]; m.m[1] = r[3]; m.m[2] = r[6];  m.m[3] = 0.0f;
  m.m[4] = r[1]; m.m[5] = r[4]; m.m[6] = r[7];  m.m[7] = 0.0f;
  m.m[8] = r[2]; m.m[9] = r[5]; m.m[10] = r[8]; m.m[11] = 0.0f;
  m.m[12] = pose.pos.x;
  m.m[13] = pose.pos.y;
  m.m[14] = pose.pos.z;
  m.m[15] = 1.0f;

  if (pose.flip_rad != 0.0f) {
    // Pitch about horizontal X axis through mid-body (approx 12 units above skater origin).
    const float cf = std::cos(pose.flip_rad);
    const float sf = std::sin(pose.flip_rad);
    const float pivot_y = 12.0f;
    Mat4 flip{};
    flip.m[5] = cf;
    flip.m[6] = sf;
    flip.m[9] = -sf;
    flip.m[10] = cf;
    flip.m[13] = pivot_y - pivot_y * cf;
    flip.m[14] = -pivot_y * sf;
    m = m * flip;
  }

  return m;
}

}  // namespace

GhostRenderer::~GhostRenderer() {
  release();
}

void GhostRenderer::build_proxy_mesh() {
  // Stylized translucent skater + skateboard sized to THPS world units (origin ~28 units above deck wheels).
  ProxyBuilder b;
  // Skateboard deck + upturned nose & tail
  b.add_box(0.0f, -24.0f, 0.0f, 5.0f, 1.0f, 13.0f);
  b.add_box(0.0f, -22.5f, 15.5f, 4.6f, 0.9f, 3.6f, -0.35f);
  b.add_box(0.0f, -22.5f, -15.5f, 4.6f, 0.9f, 3.6f, 0.35f);
  // Four wheels under the trucks
  b.add_box(-3.8f, -26.8f, 9.5f, 1.2f, 1.8f, 1.8f);
  b.add_box(3.8f, -26.8f, 9.5f, 1.2f, 1.8f, 1.8f);
  b.add_box(-3.8f, -26.8f, -9.5f, 1.2f, 1.8f, 1.8f);
  b.add_box(3.8f, -26.8f, -9.5f, 1.2f, 1.8f, 1.8f);
  // Skater stance (legs, torso, arms, head)
  b.add_box(-1.5f, -10.5f, 6.5f, 2.6f, 12.5f, 2.8f);
  b.add_box(1.5f, -10.5f, -6.5f, 2.6f, 12.5f, 2.8f);
  b.add_box(0.0f, 13.0f, 0.0f, 6.5f, 12.0f, 4.2f);
  b.add_box(-9.5f, 18.0f, 1.5f, 4.5f, 2.2f, 2.2f);
  b.add_box(9.5f, 18.0f, -1.5f, 4.5f, 2.2f, 2.2f);
  b.add_box(0.0f, 31.5f, 0.0f, 4.5f, 5.5f, 4.5f);

  glGenVertexArrays(1, &proxy_vao_);
  glBindVertexArray(proxy_vao_);
  glGenBuffers(1, &proxy_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, proxy_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(b.v.size() * sizeof(ProxyVert)), b.v.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ProxyVert), reinterpret_cast<void*>(offsetof(ProxyVert, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ProxyVert), reinterpret_cast<void*>(offsetof(ProxyVert, norm)));
  glGenBuffers(1, &proxy_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, proxy_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(b.idx.size() * sizeof(uint32_t)), b.idx.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  proxy_index_count_ = static_cast<GLsizei>(b.idx.size());
}

void GhostRenderer::try_load_character(const Package& pkg) {
  std::string model;
  const auto roster = pkg.skater_roster();
  if (!roster.empty()) model = roster[0].model;
  if (model.empty()) model = "hawk";
  const std::string file = model + ".psx";
  if (pkg.asset_type(file) != "PSX4") return;

  std::string cerr;
  auto loaded = Character::load(pkg, file, &cerr);
  if (!loaded || !loaded->set_animation(0)) return;
  const auto verts = loaded->mesh().vertices();
  const auto indices = loaded->mesh().indices();
  if (verts.empty() || indices.empty()) return;

  glGenVertexArrays(1, &char_vao_);
  glBindVertexArray(char_vao_);
  glGenBuffers(1, &char_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size_bytes()), verts.data(), GL_STREAM_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ThpsVertex), reinterpret_cast<void*>(offsetof(ThpsVertex, pos)));
  // Attribute 1 (a_normal) intentionally disabled: fragment shader uses dFdx/dFdy face normals for skinned meshes.
  glGenBuffers(1, &char_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, char_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size_bytes()), indices.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);

  // Second VAO sharing char_vbo_/char_ibo_ with pos + uv + rgba for regular solid textured Tony Hawk rendering.
  glGenVertexArrays(1, &solid_vao_);
  glBindVertexArray(solid_vao_);
  glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ThpsVertex), reinterpret_cast<void*>(offsetof(ThpsVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(ThpsVertex), reinterpret_cast<void*>(offsetof(ThpsVertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ThpsVertex), reinterpret_cast<void*>(offsetof(ThpsVertex, rgba)));
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, char_ibo_);
  glBindVertexArray(0);

  // Upload character textures & batches so RegularSkater mode renders the authentic textured PS1 skater.
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  const Scene& mesh = loaded->mesh();
  char_textures_.reserve(mesh.info().texture_count);
  for (uint32_t i = 0; i < mesh.info().texture_count; ++i) {
    ThpsTextureView tv{};
    GLuint t = 0;
    if (mesh.texture(i, &tv) && tv.width > 0 && tv.height > 0 && tv.rgba != nullptr) {
      glGenTextures(1, &t);
      glBindTexture(GL_TEXTURE_2D, t);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(tv.width), static_cast<GLsizei>(tv.height), 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, tv.rgba);
    }
    char_textures_.push_back(t);
  }
  char_batches_.assign(mesh.batches().begin(), mesh.batches().end());

  char_vertex_count_ = verts.size();
  char_index_count_ = static_cast<GLsizei>(indices.size());
  char_ = std::move(loaded);
}

bool GhostRenderer::init(const Package* pkg, std::string* err) {
  release();
  program_ = build_program(kGhostVert, kGhostFrag, err);
  if (!program_) return false;
  solid_program_ = build_program(kGhostSolidVert, kGhostSolidFrag, err);
  if (!solid_program_) {
    release();
    return false;
  }

  u_view_proj_ = glGetUniformLocation(program_, "u_view_proj");
  u_model_ = glGetUniformLocation(program_, "u_model");
  u_cam_pos_ = glGetUniformLocation(program_, "u_cam_pos");
  u_tint_ = glGetUniformLocation(program_, "u_tint");

  u_solid_vp_ = glGetUniformLocation(solid_program_, "u_view_proj");
  u_solid_tex_ = glGetUniformLocation(solid_program_, "u_tex");
  u_solid_textured_ = glGetUniformLocation(solid_program_, "u_textured");

  GLuint smps[2] = {0, 0};
  glGenSamplers(2, smps);
  sampler_clamp_ = smps[0];
  sampler_repeat_ = smps[1];
  for (GLuint s : smps) {
    glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glSamplerParameteri(sampler_clamp_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(sampler_clamp_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(sampler_repeat_, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glSamplerParameteri(sampler_repeat_, GL_TEXTURE_WRAP_T, GL_REPEAT);

  build_proxy_mesh();
  if (pkg) try_load_character(*pkg);

  ready_ = true;
  return glGetError() == GL_NO_ERROR;
}

void GhostRenderer::draw(const std::vector<GhostPose>& poses, const Mat4& view_proj, Vec3 cam_pos) {
  if (!ready_ || poses.empty()) return;

  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDisable(GL_CULL_FACE);

  if (visual_mode_ == GhostVisualMode::RegularSkater && char_ && solid_vao_ && !char_batches_.empty()) {
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glUseProgram(solid_program_);
    glUniformMatrix4fv(u_solid_vp_, 1, GL_FALSE, view_proj.m);
    glUniform1i(u_solid_tex_, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(solid_vao_);

    for (const GhostPose& pose : poses) {
      if (!char_->set_animation(pose.anim_id)) {
        char_->set_animation(0);
      }
      const bool hide_board = (pose.state == phys::kWalking);
      const auto& skinned = pose.has_body_mat
                                ? char_->skin_oriented(pose.anim_frame_idx, pose.pos, pose.body_mat, 1.0f, pose.flip_rad, hide_board)
                                : char_->skin(pose.anim_frame_idx, pose.pos, pose.yaw, 1.0f, pose.flip_rad, hide_board);
      if (skinned.size() != char_vertex_count_) continue;
      glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
      glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(skinned.size() * sizeof(ThpsVertex)), skinned.data());

      for (const ThpsBatch& b : char_batches_) {
        const bool textured = (b.texture >= 0 && static_cast<size_t>(b.texture) < char_textures_.size() &&
                               char_textures_[static_cast<size_t>(b.texture)] != 0);
        glUniform1i(u_solid_textured_, textured ? 1 : 0);
        if (textured) {
          glBindTexture(GL_TEXTURE_2D, char_textures_[static_cast<size_t>(b.texture)]);
          glBindSampler(0, b.tiling ? sampler_repeat_ : sampler_clamp_);
        }
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(b.index_count), GL_UNSIGNED_INT,
                       reinterpret_cast<void*>(static_cast<uintptr_t>(b.first_index) * sizeof(uint32_t)));
      }
    }

    glBindSampler(0, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    return;
  }

  const bool solid_proxy = (visual_mode_ == GhostVisualMode::RegularSkater);
  glDepthMask(solid_proxy ? GL_TRUE : GL_FALSE);
  if (solid_proxy) {
    glDisable(GL_BLEND);
  } else {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }

  glUseProgram(program_);
  glUniformMatrix4fv(u_view_proj_, 1, GL_FALSE, view_proj.m);
  glUniform3f(u_cam_pos_, cam_pos.x, cam_pos.y, cam_pos.z);

  const Mat4 identity{};
  for (const GhostPose& pose : poses) {
    if (solid_proxy) {
      glUniform4f(u_tint_, 0.85f, 0.86f, 0.90f, 1.0f);
    } else {
      glUniform4f(u_tint_, pose.tint[0], pose.tint[1], pose.tint[2], pose.alpha);
    }

    if (char_ && char_vao_) {
      if (!char_->set_animation(pose.anim_id)) {
        char_->set_animation(0);
      }
      const bool hide_board = (pose.state == phys::kWalking);
      const auto& skinned = pose.has_body_mat
                                ? char_->skin_oriented(pose.anim_frame_idx, pose.pos, pose.body_mat, 1.0f, pose.flip_rad, hide_board)
                                : char_->skin(pose.anim_frame_idx, pose.pos, pose.yaw, 1.0f, pose.flip_rad, hide_board);
      if (skinned.size() == char_vertex_count_) {
        glUniformMatrix4fv(u_model_, 1, GL_FALSE, identity.m);
        glBindVertexArray(char_vao_);
        glVertexAttrib3f(1, 0.0f, 0.0f, 0.0f);
        glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(skinned.size() * sizeof(ThpsVertex)), skinned.data());
        glDrawElements(GL_TRIANGLES, char_index_count_, GL_UNSIGNED_INT, nullptr);
        continue;
      }
    }

    if (proxy_vao_ && proxy_index_count_ > 0) {
      const Mat4 model = make_pose_model(pose);
      glUniformMatrix4fv(u_model_, 1, GL_FALSE, model.m);
      glBindVertexArray(proxy_vao_);
      glDrawElements(GL_TRIANGLES, proxy_index_count_, GL_UNSIGNED_INT, nullptr);
    }
  }

  glBindVertexArray(0);
  glUseProgram(0);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
}

void GhostRenderer::release() {
  if (!char_textures_.empty()) {
    glDeleteTextures(static_cast<GLsizei>(char_textures_.size()), char_textures_.data());
    char_textures_.clear();
  }
  char_batches_.clear();
  if (solid_vao_) glDeleteVertexArrays(1, &solid_vao_);
  if (char_ibo_) glDeleteBuffers(1, &char_ibo_);
  if (char_vbo_) glDeleteBuffers(1, &char_vbo_);
  if (char_vao_) glDeleteVertexArrays(1, &char_vao_);
  solid_vao_ = char_ibo_ = char_vbo_ = char_vao_ = 0;
  char_index_count_ = 0;
  char_vertex_count_ = 0;
  char_.reset();

  if (proxy_ibo_) glDeleteBuffers(1, &proxy_ibo_);
  if (proxy_vbo_) glDeleteBuffers(1, &proxy_vbo_);
  if (proxy_vao_) glDeleteVertexArrays(1, &proxy_vao_);
  proxy_ibo_ = proxy_vbo_ = proxy_vao_ = 0;
  proxy_index_count_ = 0;

  if (sampler_clamp_) glDeleteSamplers(1, &sampler_clamp_);
  if (sampler_repeat_) glDeleteSamplers(1, &sampler_repeat_);
  sampler_clamp_ = sampler_repeat_ = 0;

  if (solid_program_) glDeleteProgram(solid_program_);
  solid_program_ = 0;
  u_solid_vp_ = u_solid_tex_ = u_solid_textured_ = -1;

  if (program_) glDeleteProgram(program_);
  program_ = 0;
  u_view_proj_ = u_model_ = u_cam_pos_ = u_tint_ = -1;
  ready_ = false;
}

}  // namespace thps::experiments::ghosts
