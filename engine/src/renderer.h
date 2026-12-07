// OpenGL ES 3.0 renderer for static level geometry (PS1 transparency rules, no fog).
#pragma once
#include "gl_api.h"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "vmath.h"
#include "scene.h"

namespace thps {

class WarehousePlusGl;

// Compiles a program from GLSL ES 3.00 sources. Returns 0 and fills `err` on failure.
GLuint build_program(const char* vert, const char* frag, std::string* err);

// Per-frame options. Fog follows the original depth cue (linear 0..1 between fog_near and fog_far,
// view-space units, towards fog_rgb); it is off by default (fog-free view distance, ADR-011/2A).
struct RenderSettings {
  bool fog = false;
  float fog_near = 0, fog_far = 1;
  float fog_rgb[3] = {0, 0, 0};
  // Debug overlay: grind rails, spawn marker, pickups and effect emitters from the `.TRG`.
  bool overlay = false;
  // Portal views (ADR-085): only the level (plus optional characters when `include_characters` is true), clipped to
  // the half-space dot(clip_plane, (world, 1)) >= 0 by a fragment-shader discard. The default plane (0, 0, 0, 1) keeps everything.
  bool scene_only = false;
  bool include_characters = false;
  bool flip_winding = false;  // mirror passes (det < 0): draw front faces with GL_CCW
  float clip_plane[4] = {0, 0, 0, 1};
  // Camera frame & elapsed clock used by physically lit levels (Warehouse +).
  Vec3 cam_pos{0, 0, 0};
  Vec3 cam_right{1, 0, 0};
  Vec3 cam_up{0, 1, 0};
  float time_sec = 0.0f;
};

class Renderer {
 public:
  Renderer();
  ~Renderer();
  // Requires a current GLES 3.0 context.
  bool init(std::string* err);
  bool upload(const Scene& scene, std::string* err);
  // Enables the Warehouse + realistic lighting, shadow mapping, volumetric sunbeams, and fire barrels pipeline.
  bool enable_warehouse_plus(const Scene& scene, std::string* err);
  const WarehousePlusGl* warehouse_plus() const { return whp_.get(); }
  // Marker for the playable skater (body pole + heading arrow); drawn with the next draw() calls.
  void set_skater(Vec3 pos, Vec3 heading, bool grinding);
  void clear_skater() { skater_on_ = false; }
  // Live pickups (Y-up world positions), drawn as yellow poles with the skater marker.
  void set_pickups(std::vector<Vec3> p) { pickups_ = std::move(p); }
  // Draws into the currently bound framebuffer (viewport must be set by the caller).
  void draw(const Mat4& view_proj, const RenderSettings& settings = {});
  // Called inside draw() after the level, character, effects and skater marker and before the HUD and text: the portal quads.
  void set_post_scene(std::function<void(const Mat4&)> fn) { post_scene_ = std::move(fn); }
  // Replaces the level's vertex data (same count as uploaded): hidden, shown or moved objects (SceneObjects).
  void update_level_vertices(std::span<const ThpsVertex> v);
  // A skinned character (ADR-033): upload its rest mesh/textures once, then stream posed world-space
  // vertices every frame; it is drawn with the level shader after the level.
  bool upload_character(const Scene& mesh, std::string* err);
  struct CustomTexture {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;  // RGBA8, row-major, top row first
  };
  struct CustomMesh {
    std::vector<ThpsVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<ThpsBatch> batches;
    std::vector<CustomTexture> textures;
  };
  // Replaces the active character's GPU mesh/textures with a custom procedural or modified mesh.
  bool upload_character_mesh(const CustomMesh& mesh, std::string* err);
  // Replaces the level's GPU geometry/textures with a custom procedural level (e.g. Figure-8 planet).
  bool upload_custom_level(const CustomMesh& mesh, std::string* err);
  void set_character_vertices(std::span<const ThpsVertex> v);
  void clear_character() { char_on_ = false; }
  // A second skinned mesh drawn once per instance (enemies, ADR-048): upload its rest mesh once, then set the posed
  // world-space vertices of every instance each frame.
  bool upload_enemy_mesh(const Scene& mesh, std::string* err);
  bool upload_enemy_custom_mesh(const CustomMesh& mesh, std::string* err);
  void set_enemy_instances(std::vector<std::vector<ThpsVertex>> inst) { enemy_inst_ = std::move(inst); }
  // Gameplay particles (sparks, dust, blood, ripples), drawn with the skater marker.
  void set_fx(std::vector<FxLine> fx) { fx_ = std::move(fx); }
  // The bitmap HUD (512x240 RGBA, straight alpha), drawn over the frame in the centred 4:3 area. Null removes it.
  void set_hud_image(const uint8_t* rgba);
  // A small text block (SDL's built-in debug font on a translucent panel) drawn in the top-left corner.
  // Empty lines remove it. `scale` is the pixel multiplier of the 8x8 font.
  // `panel` 0 is anchored top-left, panel 1 bottom-left, panel 2 centred (the frontend menu), panel 3 top-right (the song that is playing).
  void set_overlay_text(const std::vector<std::string>& lines, int scale = 2, int panel = 0);
  // Draws only the text panels / HUD image (no level): the frontend menu screens.
  void draw_overlays_only() { draw_overlay_text(); }
  // Draws a single text panel (0..3) into the current viewport (used for full-screen pause menu over split screen).
  void draw_panel_only(int panel) {
    if (panel >= 0 && panel < 4) draw_text_panel(text_[panel], panel);
  }
  void release();

 private:
  void draw_overlay_text();
  void draw_hud_image();
  GLuint hud_tex_ = 0;
  bool hud_on_ = false;
  GLuint text_program_ = 0, text_vao_ = 0, text_vbo_ = 0;
  struct TextPanel { GLuint tex = 0; int w = 0, h = 0, scale = 2; } text_[4];
  void draw_text_panel(const TextPanel& p, int panel);
  void draw_batches(const std::vector<ThpsBatch>& batches, const std::vector<GLuint>& tex, bool opaque_pass, int pass_mode);
  void draw_batches_whp(const std::vector<ThpsBatch>& batches, const std::vector<GLuint>& tex, bool opaque_pass, int pass_mode, bool check_skip);
  void draw_batches_shadow(const std::vector<ThpsBatch>& batches, const std::vector<GLuint>& tex, bool check_skip);
  void bind_batch(const ThpsBatch& b, const std::vector<GLuint>& tex);
  void draw_character();
  void draw_character_whp();
  void draw_character_shadow();
  void draw_warehouse_plus(const Mat4& view_proj, const RenderSettings& st);
  void release_char_slot();
  struct CharState {
    GLuint vao = 0, vbo = 0, ibo = 0;
    std::vector<GLuint> textures;
    std::vector<ThpsBatch> batches;
    size_t count = 0;
    bool on = false;
  };
  void swap_char(CharState& s);
  CharState enemy_;
  std::vector<std::vector<ThpsVertex>> enemy_inst_;
  GLuint char_vao_ = 0, char_vbo_ = 0, char_ibo_ = 0;
  std::vector<GLuint> char_textures_;
  std::vector<ThpsBatch> char_batches_;
  size_t char_vertex_count_ = 0;
  bool char_on_ = false;

  void build_overlay(const Scene& scene);
  void draw_overlay(const Mat4& view_proj);

  GLuint program_ = 0;
  GLint u_mvp_ = -1, u_tex_ = -1, u_textured_ = -1, u_pass_ = -1, u_fog_ = -1, u_fog_color_ = -1, u_clip_ = -1;
  std::function<void(const Mat4&)> post_scene_;
  GLuint dbg_program_ = 0, dbg_vao_ = 0, dbg_vbo_ = 0, dbg_ibo_ = 0;
  GLint dbg_u_mvp_ = -1;
  GLsizei dbg_index_count_ = 0;
  void draw_skater(const Mat4& view_proj);
  GLuint sk_vao_ = 0, sk_vbo_ = 0, sk_ibo_ = 0;
  bool skater_on_ = false, skater_grind_ = false;
  Vec3 skater_pos_{0, 0, 0}, skater_heading_{0, 0, 1};
  std::vector<Vec3> pickups_;
  std::vector<FxLine> fx_;
  GLuint vao_ = 0, vbo_ = 0, ibo_ = 0;
  size_t level_vertex_count_ = 0;
  GLuint sampler_clamp_ = 0, sampler_repeat_ = 0;
  std::vector<GLuint> textures_;
  std::vector<ThpsBatch> batches_;
  std::unique_ptr<WarehousePlusGl> whp_;
  bool ready_ = false;
};

// Offscreen render target for screenshots / tests.
struct OffscreenTarget {
  GLuint fbo = 0, color = 0, depth = 0;
  int width = 0, height = 0;
  bool create(int w, int h, std::string* err);
  void destroy();
  std::vector<uint8_t> read_rgba_top_first() const;
};

}  // namespace thps
