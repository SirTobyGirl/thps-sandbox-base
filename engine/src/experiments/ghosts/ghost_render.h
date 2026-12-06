// GLES 3.0 translucent fresnel-tinted ghost renderer (uses real skater Character when available, else stylized skater+board proxy).
#pragma once

#include "gl_api.h"

#include <memory>
#include <string>
#include <vector>

#include "character.h"
#include "experiments/ghosts/ghost_sim.h"
#include "vmath.h"

namespace thps {
class Package;
}

namespace thps::experiments::ghosts {

enum class GhostVisualMode {
  Translucent = 0,    // classic Fresnel-tinted translucent ghost
  RegularSkater = 1,  // solid textured regular Tony Hawk skater model
};

class GhostRenderer {
 public:
  GhostRenderer() = default;
  ~GhostRenderer();

  GhostRenderer(const GhostRenderer&) = delete;
  GhostRenderer& operator=(const GhostRenderer&) = delete;

  // Requires a current GLES 3.0 context. `pkg` may be null (uses the stylized proxy mesh only).
  bool init(const Package* pkg, std::string* err);

  // Draws all active ghosts according to visual_mode() and restores GL state.
  void draw(const std::vector<GhostPose>& poses, const Mat4& view_proj, Vec3 cam_pos);

  void set_visual_mode(GhostVisualMode mode) { visual_mode_ = mode; }
  GhostVisualMode visual_mode() const { return visual_mode_; }

  void release();

  bool ready() const { return ready_; }
  bool using_character_mesh() const { return char_ != nullptr && char_vao_ != 0; }

 private:
  void build_proxy_mesh();
  void try_load_character(const Package& pkg);

  GLuint program_ = 0;
  GLint u_view_proj_ = -1;
  GLint u_model_ = -1;
  GLint u_cam_pos_ = -1;
  GLint u_tint_ = -1;

  // Solid textured regular Tony Hawk shader + samplers.
  GLuint solid_program_ = 0;
  GLint u_solid_vp_ = -1;
  GLint u_solid_tex_ = -1;
  GLint u_solid_textured_ = -1;
  GLuint sampler_clamp_ = 0;
  GLuint sampler_repeat_ = 0;

  // Stylized skater + board proxy mesh (always available as fallback and for headless tests).
  GLuint proxy_vao_ = 0;
  GLuint proxy_vbo_ = 0;
  GLuint proxy_ibo_ = 0;
  GLsizei proxy_index_count_ = 0;

  // Optional rigged skater Character loaded from the runtime package.
  std::unique_ptr<Character> char_;
  GLuint char_vao_ = 0;
  GLuint solid_vao_ = 0;
  GLuint char_vbo_ = 0;
  GLuint char_ibo_ = 0;
  std::vector<GLuint> char_textures_;
  std::vector<ThpsBatch> char_batches_;
  GLsizei char_index_count_ = 0;
  size_t char_vertex_count_ = 0;

  GhostVisualMode visual_mode_ = GhostVisualMode::Translucent;
  bool ready_ = false;
};

}  // namespace thps::experiments::ghosts
