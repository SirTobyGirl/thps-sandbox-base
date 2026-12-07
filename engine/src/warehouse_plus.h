// Warehouse + realistic lighting, shadow mapping, volumetric sunbeams, and procedural fire barrels.
// Pure CPU scene analyzer (headless-testable without GL or retail data) + strict GLES 3.0 renderer.
#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "gl_api.h"
#include "scene.h"
#include "vmath.h"

namespace thps {

struct RenderSettings;

// Per-vertex auxiliary lighting attributes uploaded alongside the level's ThpsVertex buffer.
struct WhpVertexAux {
  float normal[3] = {0.0f, 1.0f, 0.0f};
  float emissive = 0.0f;  // 0 = lit albedo, 1 = self-luminous (sunlit window glass, lamp bulb, beacon)
  float ao = 1.0f;        // raytraced hemisphere ambient occlusion (0..1)
  float vis0[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // raytraced visibility to dynamic lights 0..3 (fire barrels)
  float vis1[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // raytraced visibility to lights 4..6 + window sky fill (w)
};

// A detected sunlit window portal (or shadow-mapped overhead lamp).
struct WhpShadowLight {
  Vec3 pos{0, 0, 0};
  Vec3 dir{0, -1, 0};    // direction light travels (from window/lamp into room)
  Vec3 normal{1, 0, 0};  // window inward normal
  Vec3 u_axis{0, 0, 1};
  Vec3 v_axis{0, 1, 0};
  float half_w = 180.0f;
  float half_h = 220.0f;
  float beam_len = 2600.0f;
  float sky_fill_rad = 6000.0f;
  float color[3] = {1.0f, 0.90f, 0.72f};
  float intensity = 3.2f;
  bool is_spot = false;  // false = rectangular gridded window, true = circular pendant spotlight
  Mat4 light_vp;
};

// A procedural burning steel oil-drum fire barrel placed cleanly on walkable warehouse floor.
struct WhpFireBarrel {
  Vec3 base_pos{0, 0, 0};   // floor contact center
  Vec3 flame_pos{0, 0, 0};  // flame/light origin above the coal bed
  float radius = 28.0f;
  float height = 84.0f;
  float seed = 0.0f;
};

// A real-time dynamic point or spot light (fire barrels, furnace grate, room lamps).
struct WhpPointLight {
  Vec3 pos{0, 0, 0};
  float radius = 1800.0f;
  float color[3] = {1.0f, 0.45f, 0.12f};
  float intensity = 2.5f;
  Vec3 dir{0, -1, 0};
  float cos_outer = -2.0f;  // <= -1.0 means omnidirectional point light
  bool is_fire = false;
  bool is_spark_lamp = false;
  float seed = 0.0f;
};

// A procedural hanging industrial ceiling lamp added in dark zones so playable areas remain readable.
struct WhpCeilingLamp {
  Vec3 bulb_pos{0, 0, 0};
  float ceiling_y = 2600.0f;
  float shade_radius = 72.0f;
};

// Complete lighting & atmosphere rig derived cleanly from a loaded Scene.
struct WhpLightRig {
  Vec3 room_min{0, 0, 0};
  Vec3 room_max{0, 0, 0};
  float floor_y = 0.0f;
  std::vector<WhpShadowLight> shadow_lights;  // up to 4 (tiles in 2x2 shadow atlas)
  std::vector<WhpFireBarrel> fire_barrels;    // up to 4 burning steel barrels
  std::vector<WhpCeilingLamp> ceiling_lamps;  // physically-modeled overhead industrial lamps in dark zones
  std::vector<WhpPointLight> point_lights;    // up to 8 dynamic lights
  std::vector<WhpVertexAux> vertex_aux;       // 1:1 with scene vertices
  std::vector<uint8_t> skip_batch;            // 1 for fake PS1 additive light-cone batches
  uint32_t fake_beam_batches_removed = 0;
  uint32_t emissive_triangles = 0;
};

// Summary stats of one batch texture used for clean-room window/beacon detection.
struct WhpTexStats {
  float bright_frac = 0.0f;  // fraction of opaque pixels that are bright white/warm daylight
  float warm_frac = 0.0f;    // fraction of opaque pixels that are hot orange/amber
  float avg_lum = 0.5f;
};

// Pure geometry-only scene analyzer (headless-testable without a Package or GL context).
WhpLightRig analyze_warehouse_geometry(
    std::span<const ThpsVertex> vertices,
    std::span<const uint32_t> indices,
    std::span<const ThpsBatch> batches,
    std::span<const ThpsOwner> owners,
    std::span<const ThpsVec3> rail_points,
    std::span<const ThpsPickup> pickups,
    std::span<const WhpTexStats> tex_stats,
    bool has_start,
    Vec3 start_pos);

// Full scene analyzer reading texture statistics directly from `scene`.
WhpLightRig analyze_warehouse_scene(const Scene& scene);

// Strict GLES 3.0 Warehouse + renderer (shadow atlas, physically lit shader, 3D fire barrels,
// volumetric window sunbeams, and animated procedural fire flames/embers).
class WarehousePlusGl {
 public:
  static constexpr int kShadowAtlasSize = 2048;
  static constexpr int kShadowTileSize = 1024;

  ~WarehousePlusGl();
  bool init(std::string* err);
  bool upload(const Scene& scene, GLuint level_vao, std::string* err);
  void release();

  bool ready() const { return ready_; }
  const WhpLightRig& rig() const { return rig_; }
  bool should_skip_batch(size_t batch_index) const {
    return batch_index < rig_.skip_batch.size() && rig_.skip_batch[batch_index] != 0;
  }

  // Renders all shadow tiles (up to 4) into the depth atlas, invoking `draw_level_shadow`
  // and `draw_chars_shadow` for each tile, then restores the caller's FBO & viewport.
  void render_shadow_atlas(const std::function<void()>& draw_level_shadow,
                           const std::function<void()>& draw_chars_shadow);

  // Uniform helpers for shadow pass batch binding.
  void set_shadow_textured(bool textured);

  // Binds the physically-based lighting shader & uploads all per-frame shadow/light/flicker uniforms.
  void begin_lit_pass(const Mat4& view_proj, const RenderSettings& st, bool is_character, bool is_barrel);
  void set_lit_textured(bool textured);
  void set_lit_pass_mode(int pass_mode);
  void set_lit_clip_plane(const float clip[4]);

  // Draws the procedural 3D steel fire barrels (call during both shadow pass and main opaque lit pass).
  void draw_barrels_geometry();

  // Draws volumetric window sunbeams with dust motes + animated fire flames, glow halos, and embers.
  void draw_atmosphere(const Mat4& view_proj, const RenderSettings& st);

 private:
  void build_barrel_mesh();
  void build_beam_mesh();
  void build_fire_mesh();

  WhpLightRig rig_;
  bool ready_ = false;

  // Shaders & uniform locations.
  GLuint shadow_prog_ = 0;
  GLint sh_u_light_vp_ = -1, sh_u_tex_ = -1, sh_u_textured_ = -1;

  GLuint lit_prog_ = 0;
  GLint lit_u_mvp_ = -1, lit_u_tex_ = -1, lit_u_shadow_atlas_ = -1, lit_u_textured_ = -1;
  GLint lit_u_pass_ = -1, lit_u_is_char_ = -1, lit_u_is_barrel_ = -1;
  GLint lit_u_fog_ = -1, lit_u_fog_color_ = -1, lit_u_clip_ = -1, lit_u_cam_pos_ = -1, lit_u_time_ = -1;
  GLint lit_u_shadow_count_ = -1, lit_u_shadow_vp_ = -1, lit_u_shadow_tile_ = -1;
  GLint lit_u_shadow_dir_type_ = -1, lit_u_shadow_col_int_ = -1, lit_u_window_pos_rad_ = -1;
  GLint lit_u_light_count_ = -1, lit_u_light_pos_rad_ = -1, lit_u_light_col_int_ = -1, lit_u_light_dir_cone_ = -1;

  GLuint beam_prog_ = 0;
  GLint beam_u_mvp_ = -1, beam_u_cam_pos_ = -1, beam_u_time_ = -1, beam_u_clip_ = -1;

  GLuint fire_prog_ = 0;
  GLint fire_u_mvp_ = -1, fire_u_cam_right_ = -1, fire_u_cam_up_ = -1, fire_u_time_ = -1, fire_u_clip_ = -1;

  // Shadow atlas FBO (2048x2048 GL_DEPTH_COMPONENT24, 2x2 tiles of 1024x1024).
  GLuint shadow_fbo_ = 0;
  GLuint shadow_tex_ = 0;

  // Auxiliary per-vertex lighting VBO attached to the level VAO (locations 3..6).
  GLuint aux_vbo_ = 0;

  // Procedural 3D steel fire barrels (with glowing coal bed & vent cutouts).
  GLuint barrel_vao_ = 0, barrel_vbo_ = 0, barrel_ibo_ = 0;
  GLsizei barrel_index_count_ = 0;

  // Volumetric window sunbeam geometry.
  GLuint beam_vao_ = 0, beam_vbo_ = 0, beam_ibo_ = 0;
  GLsizei beam_index_count_ = 0;

  // Animated procedural fire flames, warm glow halos, and rising embers.
  GLuint fire_vao_ = 0, fire_vbo_ = 0, fire_ibo_ = 0;
  GLsizei fire_index_count_ = 0;
};

}  // namespace thps
