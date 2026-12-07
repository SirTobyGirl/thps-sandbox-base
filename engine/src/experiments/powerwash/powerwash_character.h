// Powerwash-mode Hazmat Cleaner character builder (clean-room, procedural PS1-era model & texture atlas).
// Modifies the loaded skater's mesh in-place (preserving skeleton rigging, animation, and PS1
// polygon density), dresses the skater in the yellow waterproof hazmat suit, blue-trimmed rubber boots,
// sky-blue full-face visor with red-ringed respirator, blue/charcoal backpack tank, hip PW tablet, and
// a handheld pressure washer wand whose 3D nozzle tip changes to match the active in-game nozzle preset.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "character.h"
#include "physics/pose.h"
#include "renderer.h"
#include "vmath.h"

namespace thps::experiments::powerwash {

// Matches kNozzlePresetCount in powerwash_sim.h (0 = Narrow/0-deg Red, 1 = Standard/15-deg Yellow, 2 = Wide/40-deg White).
enum class NozzleKind : int {
  Narrow = 0,
  Standard = 1,
  Wide = 2,
};

inline constexpr int kCharacterNozzleVariants = 3;

// Bone-local attachment geometry for the handheld power washer wand, used at runtime to evaluate
// the exact world-space nozzle tip and spray orientation directly from the animated hand bone.
struct NozzleMount {
  bool valid = false;
  uint32_t hand_bone = 0;
  float grip_local[3] = {0.0f, 0.0f, 0.0f};
  float barrel_base_local[3] = {0.0f, 0.0f, 0.0f};
  float tip_local[3] = {0.0f, 0.0f, 0.0f};
  float fan_right_local[3] = {1.0f, 0.0f, 0.0f};  // bone-local point offset along nozzle fan width axis (tip + unit_fan_right)
  float tip_width = 3.0f;                         // physical exit slot width in model units
  int nozzle_preset = 1;
};

struct WorldNozzlePose {
  bool valid = false;
  Vec3 tip_pos{0.0f, 0.0f, 0.0f};
  Vec3 barrel_base_pos{0.0f, 0.0f, 0.0f};
  Vec3 aim_dir{0.0f, -0.35f, -0.94f};
  Vec3 fan_right{1.0f, 0.0f, 0.0f};
  float tip_width = 3.0f;
  int nozzle_preset = 1;
};

struct CleanerBuildStats {
  size_t base_triangles = 0;
  size_t added_triangles = 0;
  size_t nozzle_triangles = 0;
  size_t total_triangles = 0;
  int classified_bones = 0;
  bool has_respirator = false;
  bool has_backpack = false;
  bool has_hip_tablet = false;
  bool has_washer_wand = false;
  uint32_t hand_bone = 0;
  float nozzle_span_width = 0.0f;   // measured lateral width of the 3D nozzle head
  float nozzle_tip_reach = 0.0f;    // measured distance from grip to nozzle tip
};

// Generates the 256x256 RGBA8 procedural PS1 texture atlas for the Powerwash hazmat cleaner,
// backpack, hip PW tablet, Powerwash deck, handheld pressure washer, and 3 color-coded nozzles.
Renderer::CustomTexture build_powerwash_texture_atlas();

// Core pure-data builder (testable headless on synthetic skeletons without a retail package).
bool build_powerwash_mesh_from_pose(std::span<const ThpsVertex> src_verts,
                                    std::span<const uint32_t> src_indices,
                                    const std::vector<uint16_t>& parents,
                                    const std::vector<phys::BonePose>& rest_pose,
                                    NozzleKind nozzle,
                                    Renderer::CustomMesh* out,
                                    NozzleMount* out_mount = nullptr,
                                    CleanerBuildStats* stats = nullptr);

// Builds the modified Powerwash cleaner character mesh from a loaded Character's rest pose (frame 0).
bool build_powerwash_character(const Character& ch,
                               NozzleKind nozzle,
                               Renderer::CustomMesh* out,
                               NozzleMount* out_mount = nullptr,
                               CleanerBuildStats* stats = nullptr);

// Evaluates the exact world-space position and spray basis of the mounted power washer nozzle tip
// from a posed bone array + skater world placement (matches Character::skin / skin_oriented exactly).
WorldNozzlePose evaluate_world_nozzle_from_pose(const std::vector<phys::BonePose>& pose,
                                                const NozzleMount& mount,
                                                Vec3 skater_pos,
                                                const float* body_mat,  // 9 floats row-major, or nullptr to use yaw
                                                float yaw,
                                                float scale = 1.0f,
                                                float flip = 0.0f);

// Convenience overload that composes the animation frame directly from a loaded Character.
WorldNozzlePose evaluate_world_nozzle(const Character& ch,
                                      uint32_t frame,
                                      const NozzleMount& mount,
                                      Vec3 skater_pos,
                                      const float* body_mat,
                                      float yaw,
                                      float scale = 1.0f,
                                      float flip = 0.0f);

}  // namespace thps::experiments::powerwash
