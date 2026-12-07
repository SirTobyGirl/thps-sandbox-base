#include "renderer.h"

#include <algorithm>

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstring>
#include <vector>

#include "shaders_embedded.h"
#include "warehouse_plus.h"

namespace thps {
namespace {

GLuint compile(GLenum type, const char* src, std::string* err) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    if (err) *err = std::string(type == GL_VERTEX_SHADER ? "vertex" : "fragment") + " shader: " + log;
    glDeleteShader(s);
    return 0;
  }
  return s;
}

// PS1 semi-transparency modes expressed with GLES 3.0 blending (no dual-source needed because
// STP-clear texels are drawn in a separate opaque pass).
void set_blend(uint8_t mode) {
  glEnable(GL_BLEND);
  switch (mode) {
    case 0:  // 0.5 * back + 0.5 * front
      glBlendEquation(GL_FUNC_ADD);
      glBlendColor(0, 0, 0, 0.5f);
      glBlendFunc(GL_CONSTANT_ALPHA, GL_CONSTANT_ALPHA);
      break;
    case 1:  // back + front
      glBlendEquation(GL_FUNC_ADD);
      glBlendFunc(GL_ONE, GL_ONE);
      break;
    case 2:  // back - front
      glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
      glBlendFunc(GL_ONE, GL_ONE);
      break;
    default:  // back + 0.25 * front
      glBlendEquation(GL_FUNC_ADD);
      glBlendColor(0, 0, 0, 0.25f);
      glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE);
      break;
  }
}

}  // namespace

GLuint build_program(const char* vert, const char* frag, std::string* err) {
  GLuint vs = compile(GL_VERTEX_SHADER, vert, err);
  if (!vs) return 0;
  GLuint fs = compile(GL_FRAGMENT_SHADER, frag, err);
  if (!fs) {
    glDeleteShader(vs);
    return 0;
  }
  GLuint p = glCreateProgram();
  glAttachShader(p, vs);
  glAttachShader(p, fs);
  glLinkProgram(p);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    if (err) *err = std::string("link: ") + log;
    glDeleteProgram(p);
    return 0;
  }
  return p;
}

Renderer::Renderer() = default;
Renderer::~Renderer() { release(); }

bool Renderer::init(std::string* err) {
  program_ = build_program(shaders::kLevelVert, shaders::kLevelFrag, err);
  if (!program_) return false;
  u_mvp_ = glGetUniformLocation(program_, "u_mvp");
  u_tex_ = glGetUniformLocation(program_, "u_tex");
  u_textured_ = glGetUniformLocation(program_, "u_textured");
  u_pass_ = glGetUniformLocation(program_, "u_pass");
  u_fog_ = glGetUniformLocation(program_, "u_fog");
  u_fog_color_ = glGetUniformLocation(program_, "u_fog_color");
  u_clip_ = glGetUniformLocation(program_, "u_clip_plane");
  dbg_program_ = build_program(shaders::kDebugVert, shaders::kDebugFrag, err);
  if (!dbg_program_) return false;
  dbg_u_mvp_ = glGetUniformLocation(dbg_program_, "u_mvp");
  text_program_ = build_program(shaders::kTextVert, shaders::kTextFrag, err);
  if (!text_program_) return false;
  GLuint s[2];
  glGenSamplers(2, s);
  sampler_clamp_ = s[0];
  sampler_repeat_ = s[1];
  for (GLuint smp : s) {
    glSamplerParameteri(smp, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(smp, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glSamplerParameteri(sampler_clamp_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(sampler_clamp_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(sampler_repeat_, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glSamplerParameteri(sampler_repeat_, GL_TEXTURE_WRAP_T, GL_REPEAT);
  return true;
}

bool Renderer::upload(const Scene& scene, std::string* err) {
  if (!program_) {
    if (err) *err = "renderer not initialised";
    return false;
  }
  glGenVertexArrays(1, &vao_);
  glBindVertexArray(vao_);
  glGenBuffers(1, &vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(scene.vertices().size_bytes()), scene.vertices().data(),
               GL_STATIC_DRAW);
  const GLsizei stride = sizeof(ThpsVertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, rgba)));
  glGenBuffers(1, &ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(scene.indices().size_bytes()), scene.indices().data(),
               GL_STATIC_DRAW);
  glBindVertexArray(0);

  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (uint32_t i = 0; i < scene.info().texture_count; ++i) {
    ThpsTextureView tv{};
    if (!scene.texture(i, &tv)) {
      if (err) *err = "texture " + std::to_string(i) + " unavailable";
      return false;
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(tv.width), static_cast<GLsizei>(tv.height), 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, tv.rgba);
    textures_.push_back(t);
  }
  batches_.assign(scene.batches().begin(), scene.batches().end());
  level_vertex_count_ = scene.vertices().size();
  build_overlay(scene);
  ready_ = true;
  return glGetError() == GL_NO_ERROR;
}

bool Renderer::enable_warehouse_plus(const Scene& scene, std::string* err) {
  if (!ready_ || !vao_) {
    if (err) *err = "scene not uploaded before enable_warehouse_plus";
    return false;
  }
  auto wp = std::make_unique<WarehousePlusGl>();
  if (!wp->init(err) || !wp->upload(scene, vao_, err)) return false;
  whp_ = std::move(wp);
  return true;
}

bool Renderer::upload_custom_level(const CustomMesh& mesh, std::string* err) {
  if (!program_) {
    if (err) *err = "renderer not initialised";
    return false;
  }
  if (!textures_.empty()) glDeleteTextures(static_cast<GLsizei>(textures_.size()), textures_.data());
  textures_.clear();
  if (vbo_) glDeleteBuffers(1, &vbo_);
  if (ibo_) glDeleteBuffers(1, &ibo_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  vao_ = vbo_ = ibo_ = 0;
  batches_.clear();
  level_vertex_count_ = 0;
  ready_ = false;

  glGenVertexArrays(1, &vao_);
  glBindVertexArray(vao_);
  glGenBuffers(1, &vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(ThpsVertex)), mesh.vertices.data(), GL_STATIC_DRAW);
  const GLsizei stride = sizeof(ThpsVertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, rgba)));
  glGenBuffers(1, &ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(uint32_t)), mesh.indices.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);

  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (const CustomTexture& tex : mesh.textures) {
    if (tex.width == 0 || tex.height == 0 || tex.rgba.size() < static_cast<size_t>(tex.width) * tex.height * 4) {
      if (err) *err = "invalid custom level texture";
      return false;
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(tex.width), static_cast<GLsizei>(tex.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, tex.rgba.data());
    textures_.push_back(t);
  }
  batches_ = mesh.batches;
  level_vertex_count_ = mesh.vertices.size();
  ready_ = !mesh.vertices.empty() && !mesh.indices.empty();
  return glGetError() == GL_NO_ERROR;
}


namespace {

struct DbgVertex {
  float pos[3];
  float color[3];
};

struct DbgMesh {
  std::vector<DbgVertex> v;
  std::vector<uint32_t> i;

  // Square prism of half-width `w` from a to b (flat colour, no culling needed).
  void prism(Vec3 a, Vec3 b, float w, const float c[3]) {
    Vec3 d = normalize(b - a);
    Vec3 u = cross(d, Vec3{0, 1, 0});
    if (dot(u, u) < 1e-6f) u = cross(d, Vec3{1, 0, 0});
    u = normalize(u) * w;
    Vec3 s = normalize(cross(d, u)) * w;
    const Vec3 offs[4] = {u + s, u - s, (u + s) * -1.0f, (u - s) * -1.0f};
    const uint32_t base = static_cast<uint32_t>(v.size());
    for (const Vec3& o : offs) {
      for (Vec3 p : {a, b}) {
        const Vec3 q = p + o;
        v.push_back({{q.x, q.y, q.z}, {c[0], c[1], c[2]}});
      }
    }
    for (uint32_t k = 0; k < 4; ++k) {
      const uint32_t a0 = base + k * 2, a1 = a0 + 1, b0 = base + ((k + 1) % 4) * 2, b1 = b0 + 1;
      for (uint32_t t : {a0, a1, b1, a0, b1, b0}) i.push_back(t);
    }
  }
  void pole(const float p[3], float h, float w, const float c[3]) {
    prism({p[0], p[1], p[2]}, {p[0], p[1] + h, p[2]}, w, c);
  }
};

}  // namespace

void Renderer::build_overlay(const Scene& scene) {
  DbgMesh m;
  static const float kRail[3][3] = {{1.0f, 0.85f, 0.2f}, {0.3f, 0.9f, 1.0f}, {1.0f, 0.5f, 0.2f}};  // concrete, metal, wood
  const auto pts = scene.rail_points();
  for (const ThpsRail& r : scene.rails()) {
    const float* col = kRail[r.surface < 3 ? r.surface : 0];
    for (uint32_t k = 0; k + 1 < r.point_count; ++k) {
      const ThpsVec3& a = pts[r.first_point + k];
      const ThpsVec3& b = pts[r.first_point + k + 1];
      m.prism({a.x, a.y, a.z}, {b.x, b.y, b.z}, 4.0f, col);
    }
    if (r.point_count == 1) m.pole(&pts[r.first_point].x, 40.0f, 4.0f, col);
  }
  const ThpsLevelInfo& li = scene.level();
  if (li.has_start) {
    static const float kGreen[3] = {0.2f, 1.0f, 0.3f}, kLime[3] = {0.8f, 1.0f, 0.2f};
    m.pole(li.start_pos, 400.0f, 8.0f, kGreen);
    const Vec3 s{li.start_pos[0], li.start_pos[1] + 200.0f, li.start_pos[2]};
    m.prism(s, s + Vec3{li.start_front_xz[0], 0, li.start_front_xz[1]} * 400.0f, 8.0f, kLime);
  }
  static const float kPick[3] = {1.0f, 1.0f, 0.2f}, kEmit[3] = {1.0f, 0.2f, 1.0f}, kGlow[3] = {1.0f, 1.0f, 1.0f};
  for (const ThpsPickup& p : scene.pickups()) m.pole(p.pos, 90.0f, 6.0f, kPick);
  for (const ThpsEmitter& e : scene.emitters()) m.pole(e.pos, 160.0f, 6.0f, kEmit);
  for (const ThpsGlow& g : scene.glows()) m.pole(g.pos, 120.0f, 6.0f, kGlow);
  if (m.v.empty()) return;

  glGenVertexArrays(1, &dbg_vao_);
  glBindVertexArray(dbg_vao_);
  glGenBuffers(1, &dbg_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, dbg_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m.v.size() * sizeof(DbgVertex)), m.v.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DbgVertex), reinterpret_cast<void*>(offsetof(DbgVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(DbgVertex), reinterpret_cast<void*>(offsetof(DbgVertex, color)));
  glGenBuffers(1, &dbg_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, dbg_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m.i.size() * sizeof(uint32_t)), m.i.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  dbg_index_count_ = static_cast<GLsizei>(m.i.size());
}

void Renderer::draw_overlay(const Mat4& view_proj) {
  if (!dbg_vao_ || dbg_index_count_ == 0) return;
  glUseProgram(dbg_program_);
  glUniformMatrix4fv(dbg_u_mvp_, 1, GL_FALSE, view_proj.m);
  glDisable(GL_CULL_FACE);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glBindVertexArray(dbg_vao_);
  glDrawElements(GL_TRIANGLES, dbg_index_count_, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
}

void Renderer::set_skater(Vec3 pos, Vec3 heading, bool grinding) {
  skater_on_ = true;
  skater_pos_ = pos;
  skater_heading_ = heading;
  skater_grind_ = grinding;
}

void Renderer::draw_skater(const Mat4& view_proj) {
  DbgMesh m;
  static const float kBody[3] = {1.0f, 1.0f, 1.0f}, kGrind[3] = {1.0f, 0.4f, 0.1f}, kArrow[3] = {1.0f, 0.1f, 0.1f};
  const float p[3] = {skater_pos_.x, skater_pos_.y - 28.0f, skater_pos_.z};  // origin hovers 30 units above the floor
  if (!char_on_) {  // placeholder marker only when no skinned body is shown
    m.pole(p, 120.0f, 16.0f, skater_grind_ ? kGrind : kBody);
    const Vec3 a{p[0], p[1] + 70.0f, p[2]};
    m.prism(a, a + skater_heading_ * 150.0f, 8.0f, kArrow);
  }
  static const float kPick[3] = {1.0f, 1.0f, 0.2f};
  for (const Vec3& q : pickups_) {
    const float pp[3] = {q.x, q.y, q.z};
    m.pole(pp, 90.0f, 6.0f, kPick);
  }
  for (const FxLine& f : fx_) m.prism(f.a, f.b, f.width, f.rgb);
  if (!sk_vao_) {
    glGenVertexArrays(1, &sk_vao_);
    glGenBuffers(1, &sk_vbo_);
    glGenBuffers(1, &sk_ibo_);
    glBindVertexArray(sk_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, sk_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DbgVertex), reinterpret_cast<void*>(offsetof(DbgVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(DbgVertex), reinterpret_cast<void*>(offsetof(DbgVertex, color)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sk_ibo_);
  }
  glBindVertexArray(sk_vao_);
  glBindBuffer(GL_ARRAY_BUFFER, sk_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m.v.size() * sizeof(DbgVertex)), m.v.data(), GL_STREAM_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sk_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m.i.size() * sizeof(uint32_t)), m.i.data(), GL_STREAM_DRAW);
  glUseProgram(dbg_program_);
  glUniformMatrix4fv(dbg_u_mvp_, 1, GL_FALSE, view_proj.m);
  glDisable(GL_CULL_FACE);
  glEnable(GL_DEPTH_TEST);
  glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m.i.size()), GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
}

void Renderer::bind_batch(const ThpsBatch& b, const std::vector<GLuint>& tex) {
  const bool textured = b.texture >= 0 && static_cast<size_t>(b.texture) < tex.size();
  glUniform1i(u_textured_, textured ? 1 : 0);
  if (textured) {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex[static_cast<size_t>(b.texture)]);
    glBindSampler(0, b.tiling ? sampler_repeat_ : sampler_clamp_);
  }
}

void Renderer::draw_batches(const std::vector<ThpsBatch>& batches, const std::vector<GLuint>& tex, bool opaque_pass, int pass_mode) {
  glUniform1i(u_pass_, pass_mode);
  for (const ThpsBatch& b : batches) {
    if ((b.blend == THPS_BLEND_OPAQUE) != opaque_pass) continue;
    bind_batch(b, tex);
    if (pass_mode == 2) set_blend(b.blend);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(b.index_count), GL_UNSIGNED_INT,
                   reinterpret_cast<void*>(static_cast<uintptr_t>(b.first_index) * sizeof(uint32_t)));
  }
}

void Renderer::draw_batches_whp(const std::vector<ThpsBatch>& batches, const std::vector<GLuint>& tex, bool opaque_pass,
                                int pass_mode, bool check_skip) {
  whp_->set_lit_pass_mode(pass_mode);
  for (size_t bi = 0; bi < batches.size(); ++bi) {
    if (check_skip && whp_->should_skip_batch(bi)) continue;
    const ThpsBatch& b = batches[bi];
    if ((b.blend == THPS_BLEND_OPAQUE) != opaque_pass) continue;
    const bool textured = b.texture >= 0 && static_cast<size_t>(b.texture) < tex.size();
    whp_->set_lit_textured(textured);
    if (textured) {
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, tex[static_cast<size_t>(b.texture)]);
      glBindSampler(0, b.tiling ? sampler_repeat_ : sampler_clamp_);
    }
    if (pass_mode == 2) set_blend(b.blend);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(b.index_count), GL_UNSIGNED_INT,
                   reinterpret_cast<void*>(static_cast<uintptr_t>(b.first_index) * sizeof(uint32_t)));
  }
}

void Renderer::draw_batches_shadow(const std::vector<ThpsBatch>& batches, const std::vector<GLuint>& tex, bool check_skip) {
  for (size_t bi = 0; bi < batches.size(); ++bi) {
    if (check_skip && whp_->should_skip_batch(bi)) continue;
    const ThpsBatch& b = batches[bi];
    if (b.blend != THPS_BLEND_OPAQUE) continue;
    const bool textured = b.texture >= 0 && static_cast<size_t>(b.texture) < tex.size();
    whp_->set_shadow_textured(textured);
    if (textured) {
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, tex[static_cast<size_t>(b.texture)]);
      glBindSampler(0, b.tiling ? sampler_repeat_ : sampler_clamp_);
    }
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(b.index_count), GL_UNSIGNED_INT,
                   reinterpret_cast<void*>(static_cast<uintptr_t>(b.first_index) * sizeof(uint32_t)));
  }
}

void Renderer::draw_character_whp() {
  glBindVertexArray(char_vao_);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);
  draw_batches_whp(char_batches_, char_textures_, true, 0, false);
  draw_batches_whp(char_batches_, char_textures_, false, 1, false);
  glDepthMask(GL_FALSE);
  draw_batches_whp(char_batches_, char_textures_, false, 2, false);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glBindVertexArray(0);
  glBindSampler(0, 0);
}

void Renderer::draw_character_shadow() {
  glBindVertexArray(char_vao_);
  glDisable(GL_CULL_FACE);
  draw_batches_shadow(char_batches_, char_textures_, false);
  glEnable(GL_CULL_FACE);
  glBindVertexArray(0);
  glBindSampler(0, 0);
}

void Renderer::draw_warehouse_plus(const Mat4& view_proj, const RenderSettings& st) {
  // 1. Update 2048x2048 shadow atlas (opaque level, 3D steel barrels, and live skater characters).
  whp_->render_shadow_atlas(
      [&]() {
        if (!ready_) return;
        glBindVertexArray(vao_);
        draw_batches_shadow(batches_, textures_, true);
        glBindVertexArray(0);
        glBindSampler(0, 0);
      },
      [&]() {
        if (char_on_) draw_character_shadow();
        if (enemy_.on) {
          for (const auto& inst : enemy_inst_) {
            if (inst.size() != enemy_.count) continue;
            swap_char(enemy_);
            glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
            glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(inst.size() * sizeof(ThpsVertex)), inst.data());
            draw_character_shadow();
            swap_char(enemy_);
          }
        }
      });

  // 2. Physically lit level geometry (unnatural baked vertex light stripped; real shadow-mapped windows + flickering fires).
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(st.flip_winding ? GL_CCW : GL_CW);
  whp_->begin_lit_pass(view_proj, st, false, false);
  if (ready_) {
    glBindVertexArray(vao_);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    draw_batches_whp(batches_, textures_, true, 0, true);
    draw_batches_whp(batches_, textures_, false, 1, true);
    whp_->draw_barrels_geometry();
    glBindVertexArray(vao_);
    glDepthMask(GL_FALSE);
    draw_batches_whp(batches_, textures_, false, 2, true);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glBindSampler(0, 0);
  }

  auto draw_lit_characters = [&](const float clip[4]) {
    whp_->begin_lit_pass(view_proj, st, true, false);
    whp_->set_lit_clip_plane(clip);
    if (char_on_) draw_character_whp();
    if (enemy_.on) {
      for (const auto& inst : enemy_inst_) {
        if (inst.size() != enemy_.count) continue;
        swap_char(enemy_);
        glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(inst.size() * sizeof(ThpsVertex)), inst.data());
        draw_character_whp();
        swap_char(enemy_);
      }
    }
  };

  if (st.scene_only) {
    if (st.include_characters) draw_lit_characters(st.clip_plane);
    whp_->draw_atmosphere(view_proj, st);
    return;
  }

  const float no_clip[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  draw_lit_characters(no_clip);
  whp_->draw_atmosphere(view_proj, st);

  if (st.overlay) draw_overlay(view_proj);
  if (skater_on_) draw_skater(view_proj);
  if (post_scene_) post_scene_(view_proj);
  draw_overlay_text();
}

void Renderer::draw(const Mat4& view_proj, const RenderSettings& st) {
  if (!program_) return;
  if (whp_ && whp_->ready()) {
    draw_warehouse_plus(view_proj, st);
    return;
  }
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(st.flip_winding ? GL_CCW : GL_CW);  // PS1 front faces are CW (CCW under Y-mirror)
  glUseProgram(program_);
  glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, view_proj.m);
  glUniform1i(u_tex_, 0);
  glUniform3f(u_fog_, st.fog ? 1.0f : 0.0f, st.fog_near, st.fog_far);
  glUniform3f(u_fog_color_, st.fog_rgb[0], st.fog_rgb[1], st.fog_rgb[2]);
  glUniform4f(u_clip_, st.clip_plane[0], st.clip_plane[1], st.clip_plane[2], st.clip_plane[3]);
  if (ready_) {
    glBindVertexArray(vao_);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    draw_batches(batches_, textures_, true, 0);   // opaque faces
    draw_batches(batches_, textures_, false, 1);  // semi-transparent faces: STP-clear texels draw opaque
    glDepthMask(GL_FALSE);
    draw_batches(batches_, textures_, false, 2);  // semi-transparent faces: STP texels blend
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glBindSampler(0, 0);
  }
  if (st.scene_only) {
    if (st.include_characters) {
      if (char_on_) draw_character();
      if (enemy_.on) {
        for (const auto& inst : enemy_inst_) {
          if (inst.size() != enemy_.count) continue;
          swap_char(enemy_);
          glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
          glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(inst.size() * sizeof(ThpsVertex)), inst.data());
          draw_character();
          swap_char(enemy_);
        }
      }
    }
    return;  // a portal view: level (+ characters when requested), no overlays or nested post_scene
  }
  // Main pass characters are never clipped by level-plane cuts (e.g. Tonyverse ceiling clip); portal views clip above.
  glUniform4f(u_clip_, 0.0f, 0.0f, 0.0f, 1.0f);
  if (char_on_) draw_character();
  if (enemy_.on) {
    for (const auto& inst : enemy_inst_) {
      if (inst.size() != enemy_.count) continue;
      swap_char(enemy_);
      glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
      glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(inst.size() * sizeof(ThpsVertex)), inst.data());
      draw_character();
      swap_char(enemy_);
    }
  }
  if (st.overlay) draw_overlay(view_proj);
  if (skater_on_) draw_skater(view_proj);
  if (post_scene_) post_scene_(view_proj);
  draw_overlay_text();
}

void Renderer::release_char_slot() {
  if (!char_textures_.empty()) glDeleteTextures(static_cast<GLsizei>(char_textures_.size()), char_textures_.data());
  if (char_vbo_) glDeleteBuffers(1, &char_vbo_);
  if (char_ibo_) glDeleteBuffers(1, &char_ibo_);
  if (char_vao_) glDeleteVertexArrays(1, &char_vao_);
  char_textures_.clear();
  char_batches_.clear();
  char_vao_ = char_vbo_ = char_ibo_ = 0;
  char_vertex_count_ = 0;
  char_on_ = false;
}

bool Renderer::upload_character(const Scene& mesh, std::string* err) {
  if (!program_) {
    if (err) *err = "renderer not initialised";
    return false;
  }
  release_char_slot();
  glGenVertexArrays(1, &char_vao_);
  glBindVertexArray(char_vao_);
  glGenBuffers(1, &char_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices().size_bytes()), mesh.vertices().data(), GL_STREAM_DRAW);
  const GLsizei stride = sizeof(ThpsVertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, rgba)));
  glGenBuffers(1, &char_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, char_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices().size_bytes()), mesh.indices().data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (uint32_t i = 0; i < mesh.info().texture_count; ++i) {
    ThpsTextureView tv{};
    if (!mesh.texture(i, &tv)) {
      if (err) *err = "character texture " + std::to_string(i) + " unavailable";
      return false;
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(tv.width), static_cast<GLsizei>(tv.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, tv.rgba);
    char_textures_.push_back(t);
  }
  char_batches_.assign(mesh.batches().begin(), mesh.batches().end());
  char_vertex_count_ = mesh.vertices().size();
  char_on_ = true;
  return glGetError() == GL_NO_ERROR;
}

bool Renderer::upload_character_mesh(const CustomMesh& mesh, std::string* err) {
  if (!program_) {
    if (err) *err = "renderer not initialised";
    return false;
  }
  release_char_slot();
  glGenVertexArrays(1, &char_vao_);
  glBindVertexArray(char_vao_);
  glGenBuffers(1, &char_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(ThpsVertex)), mesh.vertices.data(), GL_STREAM_DRAW);
  const GLsizei stride = sizeof(ThpsVertex);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<void*>(offsetof(ThpsVertex, rgba)));
  glGenBuffers(1, &char_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, char_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(uint32_t)), mesh.indices.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (const CustomTexture& tex : mesh.textures) {
    if (tex.width == 0 || tex.height == 0 || tex.rgba.size() < static_cast<size_t>(tex.width) * tex.height * 4) {
      if (err) *err = "invalid custom character texture";
      return false;
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(tex.width), static_cast<GLsizei>(tex.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, tex.rgba.data());
    char_textures_.push_back(t);
  }
  char_batches_ = mesh.batches;
  char_vertex_count_ = mesh.vertices.size();
  char_on_ = !mesh.vertices.empty() && !mesh.indices.empty();
  return glGetError() == GL_NO_ERROR;
}

void Renderer::update_level_vertices(std::span<const ThpsVertex> v) {
  if (!vbo_ || v.empty() || v.size() != level_vertex_count_) return;
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(v.size_bytes()), v.data());
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void Renderer::set_character_vertices(std::span<const ThpsVertex> v) {
  if (!char_vbo_ || v.size() != char_vertex_count_) return;
  glBindBuffer(GL_ARRAY_BUFFER, char_vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(v.size_bytes()), v.data());
  char_on_ = true;
}

void Renderer::swap_char(CharState& s) {
  std::swap(char_vao_, s.vao); std::swap(char_vbo_, s.vbo); std::swap(char_ibo_, s.ibo);
  std::swap(char_textures_, s.textures); std::swap(char_batches_, s.batches);
  std::swap(char_vertex_count_, s.count); std::swap(char_on_, s.on);
}

bool Renderer::upload_enemy_mesh(const Scene& mesh, std::string* err) {
  CharState keep;
  swap_char(keep);  // stash the current character, replace enemy slot cleanly, then restore
  swap_char(enemy_);
  const bool ok = upload_character(mesh, err);
  swap_char(enemy_);
  swap_char(keep);
  return ok;
}

bool Renderer::upload_enemy_custom_mesh(const CustomMesh& mesh, std::string* err) {
  CharState keep;
  swap_char(keep);
  swap_char(enemy_);
  const bool ok = upload_character_mesh(mesh, err);
  swap_char(enemy_);
  swap_char(keep);
  return ok;
}

void Renderer::draw_character() {
  glBindVertexArray(char_vao_);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);  // character winding is not verified; draw both sides
  draw_batches(char_batches_, char_textures_, true, 0);
  draw_batches(char_batches_, char_textures_, false, 1);
  glDepthMask(GL_FALSE);
  draw_batches(char_batches_, char_textures_, false, 2);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glBindVertexArray(0);
  glBindSampler(0, 0);
}

void Renderer::set_overlay_text(const std::vector<std::string>& lines, int scale, int panel) {
  TextPanel& tp = text_[panel < 0 ? 0 : (panel > 3 ? 3 : panel)];
  if (tp.tex) {
    glDeleteTextures(1, &tp.tex);
    tp.tex = 0;
  }
  if (lines.empty() || !text_program_) return;
  size_t cols = 1;
  for (const auto& l : lines) cols = std::max(cols, l.size());
  const int cell = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
  const int w = static_cast<int>(cols) * cell + 8, h = static_cast<int>(lines.size()) * (cell + 2) + 6;
  SDL_Surface* sf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
  if (!sf) return;
  if (SDL_Renderer* r = SDL_CreateSoftwareRenderer(sf)) {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 150);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    for (size_t i = 0; i < lines.size(); ++i) SDL_RenderDebugText(r, 4.0f, 4.0f + static_cast<float>(i) * (cell + 2), lines[i].c_str());
    SDL_FlushRenderer(r);
    SDL_DestroyRenderer(r);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, sf->pitch / 4);
  glGenTextures(1, &tp.tex);
  glBindTexture(GL_TEXTURE_2D, tp.tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, sf->pixels);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  tp.w = w;
  tp.h = h;
  tp.scale = std::max(1, scale);
  SDL_DestroySurface(sf);
}

void Renderer::draw_overlay_text() {
  draw_hud_image();
  for (int i = 0; i < 4; ++i) draw_text_panel(text_[i], i);
}

void Renderer::set_hud_image(const uint8_t* rgba) {
  hud_on_ = rgba != nullptr;
  if (!rgba) return;
  if (!hud_tex_) {
    glGenTextures(1, &hud_tex_);
    glBindTexture(GL_TEXTURE_2D, hud_tex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 240, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return;
  }
  glBindTexture(GL_TEXTURE_2D, hud_tex_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 240, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

// The retail HUD is laid out for the 512x240 framebuffer shown at 4:3: it fills the window height and is
// centred horizontally, so widescreen only adds scenery at the sides.
void Renderer::draw_hud_image() {
  if (!hud_on_ || !hud_tex_) return;
  GLint vp[4];
  glGetIntegerv(GL_VIEWPORT, vp);
  if (vp[2] <= 0 || vp[3] <= 0) return;
  const float w = std::min(static_cast<float>(vp[2]), static_cast<float>(vp[3]) * 4.0f / 3.0f), h = w * 0.75f;
  const float nx = w / static_cast<float>(vp[2]), ny = h / static_cast<float>(vp[3]);
  const float quad[16] = {-nx, ny, 0, 0, nx, ny, 1, 0, -nx, -ny, 0, 1, nx, -ny, 1, 1};
  if (!text_vao_) {
    glGenVertexArrays(1, &text_vao_);
    glGenBuffers(1, &text_vbo_);
    glBindVertexArray(text_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, text_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
  }
  glBindVertexArray(text_vao_);
  glBindBuffer(GL_ARRAY_BUFFER, text_vbo_);
  glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STREAM_DRAW);
  glUseProgram(text_program_);
  glUniform1i(glGetUniformLocation(text_program_, "u_tex"), 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, hud_tex_);
  glBindSampler(0, 0);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
  glBindVertexArray(0);
}

void Renderer::draw_text_panel(const TextPanel& tp, int panel) {
  if (!tp.tex) return;
  GLint vp[4];
  glGetIntegerv(GL_VIEWPORT, vp);
  if (vp[2] <= 0 || vp[3] <= 0) return;
  int scale = tp.scale;
  if (panel == 2) {  // the menu shrinks to fit narrow or short windows instead of running off the edge
    scale = std::min({scale, static_cast<int>(0.94f * static_cast<float>(vp[2])) / std::max(1, tp.w), static_cast<int>(0.94f * static_cast<float>(vp[3])) / std::max(1, tp.h)});
    scale = std::max(1, scale);
  }
  const float pw = 2.0f * static_cast<float>(tp.w * scale) / static_cast<float>(vp[2]);
  const float ph = 2.0f * static_cast<float>(tp.h * scale) / static_cast<float>(vp[3]);
  const float x0 = -1.0f + 2.0f * 8.0f / static_cast<float>(vp[2]);
  float y0 = (panel == 0 || panel == 3) ? 1.0f - 2.0f * 8.0f / static_cast<float>(vp[3]) : -1.0f + ph + 2.0f * 8.0f / static_cast<float>(vp[3]);
  float xs = x0;
  if (panel == 2) { xs = -pw * 0.5f; y0 = ph * 0.5f; }  // centred
  if (panel == 3) xs = 1.0f - pw - 2.0f * 8.0f / static_cast<float>(vp[2]);  // top-right
  const float x1 = xs + pw, y1 = y0 - ph;
  const float quad[16] = {xs, y0, 0, 0, x1, y0, 1, 0, xs, y1, 0, 1, x1, y1, 1, 1};
  if (!text_vao_) {
    glGenVertexArrays(1, &text_vao_);
    glGenBuffers(1, &text_vbo_);
    glBindVertexArray(text_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, text_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
  }
  glBindVertexArray(text_vao_);
  glBindBuffer(GL_ARRAY_BUFFER, text_vbo_);
  glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STREAM_DRAW);
  glUseProgram(text_program_);
  glUniform1i(glGetUniformLocation(text_program_, "u_tex"), 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tp.tex);
  glBindSampler(0, 0);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
  glBindVertexArray(0);
}

void Renderer::release() {
  if (whp_) {
    whp_->release();
    whp_.reset();
  }
  if (!program_ && !vao_) return;
  for (TextPanel& tp : text_) { if (tp.tex) glDeleteTextures(1, &tp.tex); tp = TextPanel{}; }
  if (hud_tex_) glDeleteTextures(1, &hud_tex_);
  hud_tex_ = 0; hud_on_ = false;
  if (text_vbo_) glDeleteBuffers(1, &text_vbo_);
  if (text_vao_) glDeleteVertexArrays(1, &text_vao_);
  if (text_program_) glDeleteProgram(text_program_);
  text_vbo_ = text_vao_ = text_program_ = 0;
  for (CharState* cs : {&enemy_}) {  // the enemy slot, then the live character slot
    if (!cs->textures.empty()) glDeleteTextures(static_cast<GLsizei>(cs->textures.size()), cs->textures.data());
    if (cs->vbo) glDeleteBuffers(1, &cs->vbo);
    if (cs->ibo) glDeleteBuffers(1, &cs->ibo);
    if (cs->vao) glDeleteVertexArrays(1, &cs->vao);
    *cs = CharState{};
  }
  if (!char_textures_.empty()) glDeleteTextures(static_cast<GLsizei>(char_textures_.size()), char_textures_.data());
  if (char_vbo_) glDeleteBuffers(1, &char_vbo_);
  if (char_ibo_) glDeleteBuffers(1, &char_ibo_);
  if (char_vao_) glDeleteVertexArrays(1, &char_vao_);
  char_textures_.clear(); char_vao_ = char_vbo_ = char_ibo_ = 0; char_on_ = false;
  if (!textures_.empty()) glDeleteTextures(static_cast<GLsizei>(textures_.size()), textures_.data());
  textures_.clear();
  if (vbo_) glDeleteBuffers(1, &vbo_);
  if (ibo_) glDeleteBuffers(1, &ibo_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  if (sampler_clamp_) glDeleteSamplers(1, &sampler_clamp_);
  if (sampler_repeat_) glDeleteSamplers(1, &sampler_repeat_);
  if (sk_vbo_) glDeleteBuffers(1, &sk_vbo_);
  if (sk_ibo_) glDeleteBuffers(1, &sk_ibo_);
  if (sk_vao_) glDeleteVertexArrays(1, &sk_vao_);
  sk_vao_ = sk_vbo_ = sk_ibo_ = 0;
  if (dbg_vbo_) glDeleteBuffers(1, &dbg_vbo_);
  if (dbg_ibo_) glDeleteBuffers(1, &dbg_ibo_);
  if (dbg_vao_) glDeleteVertexArrays(1, &dbg_vao_);
  if (dbg_program_) glDeleteProgram(dbg_program_);
  if (program_) glDeleteProgram(program_);
  program_ = vao_ = vbo_ = ibo_ = sampler_clamp_ = sampler_repeat_ = 0;
  dbg_program_ = dbg_vao_ = dbg_vbo_ = dbg_ibo_ = 0;
  dbg_index_count_ = 0;
  ready_ = false;
}

bool OffscreenTarget::create(int w, int h, std::string* err) {
  width = w;
  height = h;
  glGenTextures(1, &color);
  glBindTexture(GL_TEXTURE_2D, color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glGenRenderbuffers(1, &depth);
  glBindRenderbuffer(GL_RENDERBUFFER, depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    if (err) *err = "offscreen framebuffer incomplete";
    return false;
  }
  return true;
}

void OffscreenTarget::destroy() {
  if (fbo) glDeleteFramebuffers(1, &fbo);
  if (color) glDeleteTextures(1, &color);
  if (depth) glDeleteRenderbuffers(1, &depth);
  fbo = color = depth = 0;
}

std::vector<uint8_t> OffscreenTarget::read_rgba_top_first() const {
  std::vector<uint8_t> px(static_cast<size_t>(width) * height * 4), out(px.size());
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  const size_t row = static_cast<size_t>(width) * 4;
  for (int y = 0; y < height; ++y) std::memcpy(out.data() + y * row, px.data() + (height - 1 - y) * row, row);
  return out;
}

}  // namespace thps
