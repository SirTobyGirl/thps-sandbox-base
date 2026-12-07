// Headless tests for the Powerwash-mode Hazmat Cleaner character builder:
// - 256x256 procedural PS1 texture atlas palette (yellow suit, blue chest water-bolt badge,
//   sky-blue visor + red-ringed respirator, black wrist cuff + white glove, black rubber boots
//   with cyan top/sole trim, blue backpack, hip PW tablet, gun body & 3 color-coded nozzles).
// - Synthetic humanoid + skateboard rigging across front stance, sideways stance, and multi-bone arm.
// - Distinct 3D nozzle geometry, reach, width, and UVs for Narrow (0-deg Red), Standard (15-deg Yel),
//   and Wide (40-deg Wht/Cyan).
// - Exact world-space nozzle tip evaluation matching skinned character transforms (body_mat, yaw, flip).
// - GLES 3.0 upload, live nozzle swap, and offscreen rendering.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "experiments/powerwash/powerwash_character.h"
#include "gl_context.h"
#include "png.h"
#include "renderer.h"

namespace pw = thps::experiments::powerwash;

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
  const thps::Renderer::CustomTexture tex = pw::build_powerwash_texture_atlas();
  CHECK(tex.width == 256 && tex.height == 256);
  CHECK(tex.rgba.size() == 256u * 256u * 4u);

  bool all_opaque = true;
  for (size_t i = 3; i < tex.rgba.size(); i += 4) {
    if (tex.rgba[i] != 255) { all_opaque = false; break; }
  }
  CHECK(all_opaque);

  // Front torso (0,0): golden yellow suit, electric-blue chest drop emblem, blue strap, dark belt at bottom.
  float suit[3], strap[3], belt[3];
  sample_tile_rgb(tex, 0, 0, 0.50f, 0.70f, suit);
  sample_tile_rgb(tex, 0, 0, 0.22f, 0.20f, strap);
  sample_tile_rgb(tex, 0, 0, 0.25f, 0.92f, belt);
  CHECK(suit[0] > 0.65f && suit[1] > 0.50f && suit[2] < 0.35f);  // golden yellow hazmat suit
  CHECK(strap[2] > strap[0] + 0.35f);                             // electric blue shoulder strap
  CHECK(belt[0] < 0.25f && belt[1] < 0.25f && belt[2] < 0.25f);  // black utility belt

  // Front visor (2,0): sky-blue shield at center, bright red respirator ring, jet-black mouthpiece.
  float visor[3], red_ring[3], mouth[3];
  sample_tile_rgb(tex, 2, 0, 0.50f, 0.42f, visor);
  sample_tile_rgb(tex, 2, 0, 0.65f, 0.76f, red_ring);
  sample_tile_rgb(tex, 2, 0, 0.50f, 0.76f, mouth);
  CHECK(visor[2] > 0.75f && visor[1] > 0.60f);                     // sky-blue full-face visor
  CHECK(red_ring[0] > 0.65f && red_ring[0] > red_ring[1] * 2.5f);  // bright red respirator collar
  CHECK(mouth[0] < 0.25f && mouth[1] < 0.25f && mouth[2] < 0.25f); // dark respirator mouthpiece

  // Arm & glove tile (0,1): yellow sleeve -> dark cuff -> white rubber glove.
  float sleeve[3], cuff[3], glove[3];
  sample_tile_rgb(tex, 0, 1, 0.50f, 0.25f, sleeve);
  sample_tile_rgb(tex, 0, 1, 0.50f, 0.67f, cuff);
  sample_tile_rgb(tex, 0, 1, 0.50f, 0.88f, glove);
  CHECK(sleeve[0] > 0.65f && sleeve[1] > 0.50f && sleeve[2] < 0.35f);
  CHECK(cuff[0] < 0.28f && cuff[1] < 0.28f && cuff[2] < 0.28f);
  CHECK(glove[0] > 0.70f && glove[1] > 0.72f && glove[2] > 0.74f);

  // Leg & boot tile (0,2): yellow trousers -> cyan collar -> dark rubber boot.
  float pants[3], collar[3], boot[3];
  sample_tile_rgb(tex, 0, 2, 0.50f, 0.25f, pants);
  sample_tile_rgb(tex, 0, 2, 0.50f, 0.57f, collar);
  sample_tile_rgb(tex, 0, 2, 0.50f, 0.80f, boot);
  CHECK(pants[0] > 0.65f && pants[1] > 0.50f && pants[2] < 0.35f);
  CHECK(collar[2] > 0.65f && collar[2] > collar[0] * 2.0f);
  CHECK(boot[0] < 0.32f && boot[1] < 0.35f && boot[2] < 0.36f);

  // Boot foot (2,2): dark rubber upper + cyan sole stripe.
  float sole_trim[3];
  sample_tile_rgb(tex, 2, 2, 0.50f, 0.80f, sole_trim);
  CHECK(sole_trim[2] > 0.65f && sole_trim[2] > sole_trim[0] * 2.0f);

  // 3 color-coded nozzle zones in tile (1,3): Red Narrow, Yellow Standard, White/Cyan Wide.
  float n_red[3], n_yel[3], n_wht[3], n_cyn[3];
  sample_tile_rgb(tex, 1, 3, 0.16f, 0.50f, n_red);
  sample_tile_rgb(tex, 1, 3, 0.50f, 0.50f, n_yel);
  sample_tile_rgb(tex, 1, 3, 0.84f, 0.30f, n_wht);
  sample_tile_rgb(tex, 1, 3, 0.84f, 0.52f, n_cyn);
  CHECK(n_red[0] > 0.75f && n_red[1] < 0.45f && n_red[2] < 0.40f);
  CHECK(n_yel[0] > 0.80f && n_yel[1] > 0.65f && n_yel[2] < 0.45f);
  CHECK(n_wht[0] > 0.75f && n_wht[1] > 0.78f && n_wht[2] > 0.82f);
  CHECK(n_cyn[2] > 0.75f && n_cyn[2] > n_cyn[0] * 2.0f);
}

void build_synthetic_skater(float stance_yaw_rad,
                            bool multi_bone_arms,
                            bool board_along_z,
                            std::vector<ThpsVertex>* verts,
                            std::vector<uint32_t>* indices,
                            std::vector<uint16_t>* parents,
                            std::vector<thps::phys::BonePose>* pose) {
  // Base 12 bones + optional forearm & hand bones on each arm (indices 12..15).
  if (multi_bone_arms) {
    // 0:pelvis 1:torso 2:head 3:L_uarm 4:R_uarm 5:L_thigh 6:R_thigh 7:L_shin 8:R_shin 9:L_foot 10:R_foot 11:board
    // 12:L_forearm 13:R_forearm 14:L_hand 15:R_hand
    *parents = {0, 0, 1, 1, 1, 0, 0, 5, 6, 7, 8, 0, 3, 4, 12, 13};
  } else {
    *parents = {0, 0, 1, 1, 1, 0, 0, 5, 6, 7, 8, 0};
  }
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
  add_box(*verts, *indices, 0, 0.0f, 38.0f, 0.0f, 8.0f, 5.0f, 5.5f);      // pelvis
  add_box(*verts, *indices, 1, 0.0f, 52.0f, 0.0f, 9.5f, 9.0f, 6.0f);      // torso
  add_box(*verts, *indices, 2, 0.0f, 68.0f, 0.5f, 5.0f, 6.0f, 5.5f);      // head
  if (multi_bone_arms) {
    add_box(*verts, *indices, 3, -13.0f, 56.0f, 1.0f, 3.0f, 5.5f, 3.0f);  // L upper arm
    add_box(*verts, *indices, 4, 13.0f, 56.0f, 1.0f, 3.0f, 5.5f, 3.0f);   // R upper arm
    add_box(*verts, *indices, 12, -14.5f, 47.0f, 3.5f, 2.6f, 5.0f, 2.6f); // L forearm
    add_box(*verts, *indices, 13, 14.5f, 47.0f, 3.5f, 2.6f, 5.0f, 2.6f);  // R forearm
    add_box(*verts, *indices, 14, -15.5f, 41.0f, 6.0f, 2.2f, 2.5f, 2.4f); // L hand
    add_box(*verts, *indices, 15, 15.5f, 41.0f, 6.0f, 2.2f, 2.5f, 2.4f);  // R hand
  } else {
    add_box(*verts, *indices, 3, -13.0f, 50.0f, 3.0f, 3.0f, 10.0f, 3.0f); // L arm
    add_box(*verts, *indices, 4, 13.0f, 50.0f, 3.0f, 3.0f, 10.0f, 3.0f);  // R arm
  }
  add_box(*verts, *indices, 5, -5.0f, 27.0f, 0.5f, 4.0f, 7.5f, 4.0f);     // L thigh
  add_box(*verts, *indices, 6, 5.0f, 27.0f, 0.5f, 4.0f, 7.5f, 4.0f);      // R thigh
  add_box(*verts, *indices, 7, -5.0f, 14.0f, 0.0f, 3.5f, 6.5f, 3.5f);     // L shin
  add_box(*verts, *indices, 8, 5.0f, 14.0f, 0.0f, 3.5f, 6.5f, 3.5f);      // R shin
  add_box(*verts, *indices, 9, -5.0f, 6.5f, 2.5f, 3.0f, 2.5f, 5.0f);      // L foot
  add_box(*verts, *indices, 10, 5.0f, 6.5f, 2.5f, 3.0f, 2.5f, 5.0f);      // R foot
  if (board_along_z) {
    add_box(*verts, *indices, 11, 0.0f, 1.5f, 0.0f, 5.5f, 1.2f, 18.0f);   // board aligned along Z
  } else {
    add_box(*verts, *indices, 11, 0.0f, 1.5f, 0.0f, 18.0f, 1.2f, 5.5f);   // board aligned along X
  }
}

void test_synthetic_skater(float stance_yaw, bool multi_bone_arms, bool board_along_z, const char* label) {
  std::vector<ThpsVertex> verts;
  std::vector<uint32_t> indices;
  std::vector<uint16_t> parents;
  std::vector<thps::phys::BonePose> pose;
  build_synthetic_skater(stance_yaw, multi_bone_arms, board_along_z, &verts, &indices, &parents, &pose);

  thps::Renderer::CustomMesh m_narrow, m_std, m_wide;
  pw::NozzleMount mt_narrow, mt_std, mt_wide;
  pw::CleanerBuildStats st_narrow, st_std, st_wide;

  CHECK(pw::build_powerwash_mesh_from_pose(verts, indices, parents, pose, pw::NozzleKind::Narrow, &m_narrow, &mt_narrow, &st_narrow));
  CHECK(pw::build_powerwash_mesh_from_pose(verts, indices, parents, pose, pw::NozzleKind::Standard, &m_std, &mt_std, &st_std));
  CHECK(pw::build_powerwash_mesh_from_pose(verts, indices, parents, pose, pw::NozzleKind::Wide, &m_wide, &mt_wide, &st_wide));

  for (const auto* st : {&st_narrow, &st_std, &st_wide}) {
    CHECK(st->base_triangles == indices.size() / 3);
    CHECK(st->has_respirator);
    CHECK(st->has_backpack);
    CHECK(st->has_hip_tablet);
    CHECK(st->has_washer_wand);
    CHECK(st->nozzle_triangles >= 10);
    CHECK(st->total_triangles == st->base_triangles + st->added_triangles);
    if (multi_bone_arms) {
      // Must pick the leaf right-hand bone (15), not upper arm (4) or forearm (13).
      CHECK(st->hand_bone == 15u);
    } else {
      CHECK(st->hand_bone == 4u);
    }
  }

  // Distinct 3D nozzle models:
  // - Wide (40-deg) spreader bar is much wider than Standard (15-deg) and Narrow (0-deg).
  // - Narrow (0-deg) pinpoint turbo lance reaches further forward than Standard & Wide.
  // - Wide nozzle tip_width > Standard tip_width > Narrow tip_width.
  CHECK(st_wide.nozzle_span_width > st_std.nozzle_span_width * 2.0f);
  CHECK(st_std.nozzle_span_width > st_narrow.nozzle_span_width * 1.4f);
  CHECK(st_narrow.nozzle_tip_reach > st_std.nozzle_tip_reach + 2.0f);
  CHECK(mt_wide.tip_width > mt_std.tip_width * 2.5f);
  CHECK(mt_std.tip_width > mt_narrow.tip_width * 2.0f);
  CHECK(m_wide.vertices.size() > m_std.vertices.size());  // extra wide wing end-caps

  // Verify UVs, bone indices, and vertex shading bytes are valid across all 3 variants.
  for (const auto* mesh : {&m_narrow, &m_std, &m_wide}) {
    CHECK(mesh->textures.size() == 1);
    CHECK(mesh->batches.size() == 1);
    CHECK(mesh->batches[0].index_count == mesh->indices.size());
    bool uvs_ok = true, parts_ok = true, colors_ok = true;
    for (const ThpsVertex& v : mesh->vertices) {
      if (v.uv[0] < 0.0f || v.uv[0] > 1.0f || v.uv[1] < 0.0f || v.uv[1] > 1.0f) uvs_ok = false;
      if (v.part >= parents.size()) parts_ok = false;
      if (v.rgba[0] < 80 || v.rgba[0] > 160 || v.rgba[3] != 255) colors_ok = false;
    }
    CHECK(uvs_ok);
    CHECK(parts_ok);
    CHECK(colors_ok);
  }

  // Verify world-space nozzle evaluation matches skinned vertex math under body_mat, yaw, and flip!
  {
    const thps::Vec3 world_pos{120.0f, 35.0f, -80.0f};
    const float yaw = 0.72f;
    const float flip = 0.45f;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float bm[9] = {cy, 0.0f, sy, 0.0f, 1.0f, 0.0f, -sy, 0.0f, cy};

    const pw::WorldNozzlePose wp_mat = pw::evaluate_world_nozzle_from_pose(pose, mt_std, world_pos, bm, 0.0f, 1.0f, flip);
    const pw::WorldNozzlePose wp_yaw = pw::evaluate_world_nozzle_from_pose(pose, mt_std, world_pos, nullptr, yaw, 1.0f, flip);
    CHECK(wp_mat.valid && wp_yaw.valid);
    const thps::Vec3 diff = wp_mat.tip_pos - wp_yaw.tip_pos;
    CHECK(std::sqrt(thps::dot(diff, diff)) < 1e-3f);
    CHECK(std::fabs(std::sqrt(thps::dot(wp_mat.aim_dir, wp_mat.aim_dir)) - 1.0f) < 1e-3f);
    CHECK(std::fabs(std::sqrt(thps::dot(wp_mat.fan_right, wp_mat.fan_right)) - 1.0f) < 1e-3f);

    // Check that the evaluated tip lies right at the actual skinned tip vertices of the nozzle mesh!
    // Last 6 vertices of m_std are the cap1 quad at nozzle_tip.
    const size_t nv = m_std.vertices.size();
    thps::Vec3 cap_avg{0.0f, 0.0f, 0.0f};
    const size_t cap_start = nv >= 6 ? nv - 6 : 0;
    const size_t cap_cnt = nv - cap_start;
    for (size_t i = cap_start; i < nv; ++i) {
      const ThpsVertex& v = m_std.vertices[i];
      const thps::phys::BonePose& bp = pose[v.part];
      float w[3];
      for (int r = 0; r < 3; ++r)
        w[r] = (bp.R.m[r][0] * v.pos[0] + bp.R.m[r][1] * v.pos[1] + bp.R.m[r][2] * v.pos[2]) / 4096.0f + bp.t[r] / 16.0f;
      const float cf = std::cos(flip), sf = std::sin(flip);
      const float dy = w[1] + 40.0f, dz = w[2];
      w[1] = -40.0f + dy * cf - dz * sf;
      w[2] = dy * sf + dz * cf;
      const float x = w[0], y = -w[1], z = w[2];
      cap_avg = cap_avg + thps::Vec3{world_pos.x + bm[0] * x + bm[1] * y + bm[2] * z,
                                     world_pos.y + bm[3] * x + bm[4] * y + bm[5] * z,
                                     world_pos.z + bm[6] * x + bm[7] * y + bm[8] * z};
    }
    cap_avg = cap_avg * (1.0f / static_cast<float>(std::max<size_t>(1, cap_cnt)));
    const thps::Vec3 tip_err = wp_mat.tip_pos - cap_avg;
    CHECK(std::sqrt(thps::dot(tip_err, tip_err)) < 0.8f);
  }

  std::printf("powerwash_char (%s): hand=%u narrow(w=%.1f r=%.1f) std(w=%.1f r=%.1f) wide(w=%.1f r=%.1f)\n",
              label, st_std.hand_bone,
              st_narrow.nozzle_span_width, st_narrow.nozzle_tip_reach,
              st_std.nozzle_span_width, st_std.nozzle_tip_reach,
              st_wide.nozzle_span_width, st_wide.nozzle_tip_reach);
}

void test_gl_upload_swap_and_draw() {
  thps::GlWindow gl;
  std::string err;
  const int W = 256, H = 256;
  if (!gl.create("powerwash_character_test", W, H, true, &err)) {
    std::printf("SKIP GL powerwash character draw check: no GLES 3.0 context (%s)\n", err.c_str());
    return;
  }
  thps::Renderer r;
  CHECK(r.init(&err));

  std::vector<ThpsVertex> verts;
  std::vector<uint32_t> indices;
  std::vector<uint16_t> parents;
  std::vector<thps::phys::BonePose> pose;
  build_synthetic_skater(0.0f, true, false, &verts, &indices, &parents, &pose);

  thps::OffscreenTarget tgt;
  CHECK(tgt.create(W, H, &err));

  const char* dump_dir = std::getenv("THPS_POWERWASH_DUMP_DIR");
  const char* kNames[3] = {"narrow_red", "standard_yellow", "wide_white"};

  std::vector<std::vector<uint8_t>> rendered(3);
  for (int k = 0; k < 3; ++k) {
    thps::Renderer::CustomMesh mesh;
    CHECK(pw::build_powerwash_mesh_from_pose(verts, indices, parents, pose, static_cast<pw::NozzleKind>(k), &mesh));
    CHECK(r.upload_character_mesh(mesh, &err));
    CHECK(r.upload_enemy_custom_mesh(mesh, &err));

    std::vector<ThpsVertex> world_v = mesh.vertices;
    for (ThpsVertex& v : world_v) v.pos[1] = -v.pos[1];
    r.set_character_vertices(world_v);
    r.set_enemy_instances({});

    auto render_view = [&](thps::Vec3 cam_pos, thps::Vec3 cam_target, const char* suffix) -> std::vector<uint8_t> {
      glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
      glViewport(0, 0, W, H);
      glClearColor(0.12f, 0.14f, 0.18f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      const thps::Mat4 proj = thps::perspective(0.85f, 1.0f, 1.0f, 1000.0f);
      const thps::Vec3 fwd = thps::normalize(cam_target - cam_pos);
      const thps::Mat4 view = thps::view_from(cam_pos, fwd);
      thps::RenderSettings st;
      st.scene_only = true;
      st.include_characters = true;
      r.draw(proj * view, st);
      CHECK(glGetError() == GL_NO_ERROR);
      auto px = tgt.read_rgba_top_first();
      if (dump_dir && *dump_dir && suffix) {
        char path[512];
        std::snprintf(path, sizeof path, "%s/pw_%s_%s.png", dump_dir, kNames[k], suffix);
        thps::write_png(path, px, W, H);
      }
      return px;
    };

    // Front 3/4 view showing suit, visor, chest emblem, power washer, and interchangeable nozzle!
    rendered[static_cast<size_t>(k)] = render_view({32.0f, 44.0f, 108.0f}, {4.0f, 36.0f, 6.0f}, "front34");
    if (dump_dir && *dump_dir && k == 1) {
      render_view({-28.0f, 46.0f, -108.0f}, {0.0f, 38.0f, 0.0f}, "back34");
      render_view({72.0f, 42.0f, 46.0f}, {16.0f, 38.0f, 18.0f}, "wand_closeup");
    } else if (dump_dir && *dump_dir) {
      render_view({72.0f, 42.0f, 46.0f}, {16.0f, 38.0f, 18.0f}, "wand_closeup");
    }

    int lit = 0;
    for (size_t i = 0; i < rendered[static_cast<size_t>(k)].size(); i += 4) {
      if (std::abs(int(rendered[static_cast<size_t>(k)][i]) - 31) > 8 ||
          std::abs(int(rendered[static_cast<size_t>(k)][i + 1]) - 36) > 8 ||
          std::abs(int(rendered[static_cast<size_t>(k)][i + 2]) - 46) > 8) {
        ++lit;
      }
    }
    CHECK(lit > 1500);
  }

  // Verify switching nozzles visibly changes the rendered frame pixels!
  auto diff_pixels = [&](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    int diff = 0;
    for (size_t i = 0; i + 3 < a.size(); i += 4) {
      if (std::abs(int(a[i]) - int(b[i])) + std::abs(int(a[i + 1]) - int(b[i + 1])) +
              std::abs(int(a[i + 2]) - int(b[i + 2])) > 24) {
        ++diff;
      }
    }
    return diff;
  };
  const int d_nw = diff_pixels(rendered[0], rendered[2]);
  const int d_ns = diff_pixels(rendered[0], rendered[1]);
  const int d_sw = diff_pixels(rendered[1], rendered[2]);
  CHECK(d_nw > 40);
  CHECK(d_ns > 20);
  CHECK(d_sw > 40);
  std::printf("powerwash_char GL swap diff px: narrow-std=%d std-wide=%d narrow-wide=%d\n", d_ns, d_sw, d_nw);

  tgt.destroy();
  r.release();
  gl.destroy();
}

}  // namespace

int main() {
  test_texture_atlas();
  test_synthetic_skater(0.0f, false, false, "front_1bone");
  test_synthetic_skater(0.0f, true, false, "front_multibone");
  test_synthetic_skater(0.95f, true, true, "sideways_hawk_style");
  test_gl_upload_swap_and_draw();
  std::printf("powerwash_character_headless: %d checks, %d failures\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
