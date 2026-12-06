// Headless tests for the Portal-mode Chell character builder: texture atlas palette,
// synthetic humanoid + skateboard rigging/sculpting/attachments, sideways stance detection,
// and GLES 3.0 upload + rendering (when a context is available).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/portal/portal_character.h"
#include "gl_context.h"
#include "renderer.h"

namespace {

int g_checks = 0, g_fails = 0;
#define CHECK(cond)                                                                      \
  do {                                                                                   \
    ++g_checks;                                                                          \
    if (!(cond)) {                                                                       \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
      ++g_fails;                                                                         \
    }                                                                                    \
  } while (0)

void add_box(std::vector<ThpsVertex>& verts,
             std::vector<uint32_t>& indices,
             uint32_t bone,
             float cx, float cy_yup, float cz,
             float hx, float hy, float hz) {
  // Bone-local vertices in PS1 space (+Y down), so ps1_y = -cy_yup.
  const float cy = -cy_yup;
  const float corners[8][3] = {
      {cx - hx, cy - hy, cz - hz}, {cx + hx, cy - hy, cz - hz}, {cx + hx, cy + hy, cz - hz}, {cx - hx, cy + hy, cz - hz},
      {cx - hx, cy - hy, cz + hz}, {cx + hx, cy - hy, cz + hz}, {cx + hx, cy + hy, cz + hz}, {cx - hx, cy + hy, cz + hz},
  };
  const uint32_t base = static_cast<uint32_t>(verts.size());
  for (int i = 0; i < 8; ++i) {
    ThpsVertex v{};
    v.pos[0] = corners[i][0];
    v.pos[1] = corners[i][1];
    v.pos[2] = corners[i][2];
    v.rgba[0] = v.rgba[1] = v.rgba[2] = 128;
    v.rgba[3] = 255;
    v.part = bone;
    verts.push_back(v);
  }
  const uint32_t faces[12][3] = {
      {0, 1, 2}, {0, 2, 3}, {4, 6, 5}, {4, 7, 6}, {0, 4, 5}, {0, 5, 1},
      {3, 2, 6}, {3, 6, 7}, {1, 5, 6}, {1, 6, 2}, {0, 3, 7}, {0, 7, 4},
  };
  for (const auto& f : faces) {
    indices.push_back(base + f[0]);
    indices.push_back(base + f[1]);
    indices.push_back(base + f[2]);
  }
}

void sample_tile_rgb(const thps::Renderer::CustomTexture& tex, int tx, int ty, float u, float v, float out[3]) {
  const int x = std::clamp(tx * 64 + static_cast<int>(u * 64.0f), 0, static_cast<int>(tex.width) - 1);
  const int y = std::clamp(ty * 64 + static_cast<int>(v * 64.0f), 0, static_cast<int>(tex.height) - 1);
  const size_t idx = (static_cast<size_t>(y) * tex.width + static_cast<size_t>(x)) * 4;
  out[0] = static_cast<float>(tex.rgba[idx + 0]) / 255.0f;
  out[1] = static_cast<float>(tex.rgba[idx + 1]) / 255.0f;
  out[2] = static_cast<float>(tex.rgba[idx + 2]) / 255.0f;
}

void test_texture_atlas() {
  const thps::Renderer::CustomTexture tex = thps::portal::build_chell_texture_atlas();
  CHECK(tex.width == 256 && tex.height == 256);
  CHECK(tex.rgba.size() == 256u * 256u * 4u);

  bool all_opaque = true;
  for (size_t i = 3; i < tex.rgba.size(); i += 4) {
    if (tex.rgba[i] != 255) { all_opaque = false; break; }
  }
  CHECK(all_opaque);

  // Front tank top is bright off-white, waist band is cool blue-grey, shorts are dark charcoal.
  float tank[3], band[3], shorts[3];
  sample_tile_rgb(tex, 0, 0, 0.50f, 0.50f, tank);
  sample_tile_rgb(tex, 0, 0, 0.50f, 0.74f, band);
  sample_tile_rgb(tex, 0, 0, 0.50f, 0.87f, shorts);
  CHECK(tank[0] > 0.75f && tank[1] > 0.75f && tank[2] > 0.70f);
  CHECK(band[2] > band[0]);  // slate-blue waistband
  CHECK(shorts[0] < 0.35f && shorts[1] < 0.35f && shorts[2] < 0.35f);

  // Right arm (tile 1,1) has a bright white wrist wrap at v ~ 0.78; left arm (0,1) is warm skin.
  float larm[3], rarm[3];
  sample_tile_rgb(tex, 0, 1, 0.50f, 0.78f, larm);
  sample_tile_rgb(tex, 1, 1, 0.50f, 0.78f, rarm);
  CHECK(rarm[2] > larm[2] + 0.25f);  // white wrap vs warm tanned skin

  // Front leg (0,2): burnt-orange thigh, darker knee patch, black strap, white boot collar.
  float thigh[3], knee[3], strap[3], cuff[3];
  sample_tile_rgb(tex, 0, 2, 0.50f, 0.20f, thigh);
  sample_tile_rgb(tex, 0, 2, 0.50f, 0.46f, knee);
  sample_tile_rgb(tex, 0, 2, 0.70f, 0.68f, strap);
  sample_tile_rgb(tex, 0, 2, 0.70f, 0.96f, cuff);
  CHECK(thigh[0] > 0.60f && thigh[0] > thigh[2] * 3.0f);  // vivid burnt orange
  CHECK(knee[0] < thigh[0] - 0.15f);                       // darker knee reinforcement
  CHECK(strap[0] < 0.20f && strap[1] < 0.20f);             // black shin strap
  CHECK(cuff[0] > 0.72f && cuff[1] > 0.72f && cuff[2] > 0.68f);  // white boot cuff

  // Boot tile (2,2): cream-white upper panel (u=0.35), dark center seam (u=0.50), black sole (v=0.90).
  float boot_up[3], boot_seam[3], sole[3];
  sample_tile_rgb(tex, 2, 2, 0.35f, 0.25f, boot_up);
  sample_tile_rgb(tex, 2, 2, 0.50f, 0.25f, boot_seam);
  sample_tile_rgb(tex, 2, 2, 0.50f, 0.90f, sole);
  CHECK(boot_up[0] > 0.75f && boot_up[1] > 0.75f);
  CHECK(boot_seam[0] < boot_up[0] - 0.15f);
  CHECK(sole[0] < 0.20f && sole[1] < 0.20f && sole[2] < 0.20f);
}

void build_synthetic_skater(float stance_yaw_rad,
                            std::vector<ThpsVertex>* verts,
                            std::vector<uint32_t>* indices,
                            std::vector<uint16_t>* parents,
                            std::vector<thps::phys::BonePose>* pose) {
  // 11-bone humanoid skater + skateboard:
  // 0: pelvis, 1: torso, 2: head, 3: L arm, 4: R arm, 5: L thigh, 6: R thigh,
  // 7: L shin, 8: R shin, 9: L foot, 10: R foot, 11: board
  *parents = {0, 0, 1, 1, 1, 0, 0, 5, 6, 7, 8, 0};
  const size_t nb = parents->size();
  pose->assign(nb, thps::phys::BonePose{});
  const float c = std::cos(stance_yaw_rad), s = std::sin(stance_yaw_rad);
  for (size_t b = 0; b < nb; ++b) {
    (*pose)[b].R.m[0][0] = static_cast<int16_t>(std::lround(c * 4096.0f));
    (*pose)[b].R.m[0][2] = static_cast<int16_t>(std::lround(s * 4096.0f));
    (*pose)[b].R.m[1][1] = 4096;
    (*pose)[b].R.m[2][0] = static_cast<int16_t>(std::lround(-s * 4096.0f));
    (*pose)[b].R.m[2][2] = static_cast<int16_t>(std::lround(c * 4096.0f));
  }

  verts->clear();
  indices->clear();
  // Human height ~ 70 units (y from 4 to 74), board at y = 0..3.
  add_box(*verts, *indices, 0, 0.0f, 38.0f, 0.0f, 8.0f, 5.0f, 5.5f);      // pelvis
  add_box(*verts, *indices, 1, 0.0f, 52.0f, 0.0f, 9.5f, 9.0f, 6.0f);      // torso
  add_box(*verts, *indices, 2, 0.0f, 68.0f, 0.5f, 5.0f, 6.0f, 5.5f);      // head
  add_box(*verts, *indices, 3, -13.0f, 50.0f, 3.0f, 3.0f, 10.0f, 3.0f);   // L arm reaching slightly forward
  add_box(*verts, *indices, 4, 13.0f, 50.0f, 3.0f, 3.0f, 10.0f, 3.0f);    // R arm reaching slightly forward
  add_box(*verts, *indices, 5, -5.0f, 27.0f, 0.5f, 4.0f, 7.5f, 4.0f);     // L thigh
  add_box(*verts, *indices, 6, 5.0f, 27.0f, 0.5f, 4.0f, 7.5f, 4.0f);      // R thigh
  add_box(*verts, *indices, 7, -5.0f, 14.0f, 0.0f, 3.5f, 6.5f, 3.5f);     // L shin
  add_box(*verts, *indices, 8, 5.0f, 14.0f, 0.0f, 3.5f, 6.5f, 3.5f);      // R shin
  add_box(*verts, *indices, 9, -5.0f, 6.5f, 2.5f, 3.0f, 2.5f, 5.0f);      // L foot (toes +Z)
  add_box(*verts, *indices, 10, 5.0f, 6.5f, 2.5f, 3.0f, 2.5f, 5.0f);      // R foot (toes +Z)
  add_box(*verts, *indices, 11, 0.0f, 1.5f, 0.0f, 18.0f, 1.2f, 5.5f);     // skateboard
}

void test_synthetic_skater(float stance_yaw, const char* label) {
  std::vector<ThpsVertex> verts;
  std::vector<uint32_t> indices;
  std::vector<uint16_t> parents;
  std::vector<thps::phys::BonePose> pose;
  build_synthetic_skater(stance_yaw, &verts, &indices, &parents, &pose);

  thps::Renderer::CustomMesh out;
  thps::portal::ChellBuildStats st;
  const bool ok = thps::portal::build_chell_mesh_from_pose(verts, indices, parents, pose, &out, &st);
  CHECK(ok);
  CHECK(st.base_triangles == indices.size() / 3);
  CHECK(st.has_ponytail);
  CHECK(st.has_waist_wrap);
  CHECK(st.heel_springs == 2);
  CHECK(st.added_triangles >= 60 && st.added_triangles <= 120);
  CHECK(st.total_triangles == st.base_triangles + st.added_triangles);
  CHECK(out.textures.size() == 1);
  CHECK(out.batches.size() == 1);
  CHECK(out.batches[0].index_count == out.indices.size());

  bool uvs_valid = true, parts_valid = true, colors_valid = true;
  for (const ThpsVertex& v : out.vertices) {
    if (v.uv[0] < 0.0f || v.uv[0] > 1.0f || v.uv[1] < 0.0f || v.uv[1] > 1.0f) uvs_valid = false;
    if (v.part >= parents.size()) parts_valid = false;
    if (v.rgba[0] < 80 || v.rgba[0] > 160 || v.rgba[3] != 255) colors_valid = false;
  }
  CHECK(uvs_valid);
  CHECK(parts_valid);
  CHECK(colors_valid);

  // Verify waist sculpting slimmed torso vertices compared to unmodified base width, while board stayed untouched.
  float max_torso_x_out = 0.0f, max_board_x_out = 0.0f;
  for (size_t i = 0; i < st.base_triangles * 3; ++i) {
    const ThpsVertex& v = out.vertices[i];
    if (v.part == 1) max_torso_x_out = std::max(max_torso_x_out, std::fabs(v.pos[0]));
    if (v.part == 11) max_board_x_out = std::max(max_board_x_out, std::fabs(v.pos[0]));
  }
  CHECK(max_torso_x_out < 9.5f);
  CHECK(std::fabs(max_board_x_out - 18.0f) < 0.05f);

  std::printf("chell (%s): %zu base + %zu sculpted = %zu tris (ponytail=%d waist=%d springs=%d)\n",
              label, st.base_triangles, st.added_triangles, st.total_triangles,
              st.has_ponytail ? 1 : 0, st.has_waist_wrap ? 1 : 0, st.heel_springs);
}

void test_gl_upload_and_draw() {
  thps::GlWindow gl;
  std::string err;
  if (!gl.create("portal_character_test", 128, 128, true, &err)) {
    std::printf("SKIP GL chell draw check: no GLES 3.0 context (%s)\n", err.c_str());
    return;
  }
  thps::Renderer r;
  CHECK(r.init(&err));

  std::vector<ThpsVertex> verts;
  std::vector<uint32_t> indices;
  std::vector<uint16_t> parents;
  std::vector<thps::phys::BonePose> pose;
  build_synthetic_skater(0.0f, &verts, &indices, &parents, &pose);

  thps::Renderer::CustomMesh mesh;
  CHECK(thps::portal::build_chell_mesh_from_pose(verts, indices, parents, pose, &mesh));
  CHECK(r.upload_character_mesh(mesh, &err));
  CHECK(r.upload_enemy_custom_mesh(mesh, &err));

  // Skin vertices into world space (standing at origin, facing camera at +Z).
  std::vector<ThpsVertex> world_v = mesh.vertices;
  for (ThpsVertex& v : world_v) v.pos[1] = -v.pos[1];
  r.set_character_vertices(world_v);
  r.set_enemy_instances({world_v});

  thps::OffscreenTarget tgt;
  CHECK(tgt.create(128, 128, &err));
  glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
  glViewport(0, 0, 128, 128);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  const thps::Mat4 proj = thps::perspective(1.0f, 1.0f, 1.0f, 1000.0f);
  const thps::Mat4 view = thps::view_from({0.0f, 40.0f, 130.0f}, {0.0f, -0.05f, -1.0f});
  thps::RenderSettings st;
  st.scene_only = true;
  st.include_characters = true;
  r.draw(proj * view, st);
  CHECK(glGetError() == GL_NO_ERROR);

  const auto px = tgt.read_rgba_top_first();
  int lit = 0;
  for (size_t i = 0; i < px.size(); i += 4) {
    if (px[i] > 10 || px[i + 1] > 10 || px[i + 2] > 10) ++lit;
  }
  CHECK(lit > 200);
  std::printf("chell GL render: %d lit pixels, GL error 0x%x\n", lit, glGetError());

  tgt.destroy();
  r.release();
  gl.destroy();
}

}  // namespace

int main() {
  test_texture_atlas();
  test_synthetic_skater(0.0f, "front");
  test_synthetic_skater(0.95f, "sideways_stance");
  test_gl_upload_and_draw();
  std::printf("portal_character_headless: %d checks, %d failures\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
