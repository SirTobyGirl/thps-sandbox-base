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

class GhostRenderer {
 public:
  GhostRenderer() = default;
  ~GhostRenderer();

  GhostRenderer(const GhostRenderer&) = delete;
  GhostRenderer& operator=(const GhostRenderer&) = delete;

  // Requires a current GLES 3.0 context. `pkg` may be null (uses the stylized proxy mesh only).
  bool init(const Package* pkg, std::string* err);

  // Draws all active ghosts with alpha blending (depth test on, depth write off) and restores GL state.
  void draw(const std::vector<GhostPose>& poses, const Mat4& view_proj, Vec3 cam_pos);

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

  // Stylized skater + board proxy mesh (always available as fallback and for headless tests).
  GLuint proxy_vao_ = 0;
  GLuint proxy_vbo_ = 0;
  GLuint proxy_ibo_ = 0;
  GLsizei proxy_index_count_ = 0;

  // Optional rigged skater Character loaded from the runtime package.
  std::unique_ptr<Character> char_;
  GLuint char_vao_ = 0;
  GLuint char_vbo_ = 0;
  GLuint char_ibo_ = 0;
  GLsizei char_index_count_ = 0;
  size_t char_vertex_count_ = 0;

  bool ready_ = false;
};

}  // namespace thps::experiments::ghosts
