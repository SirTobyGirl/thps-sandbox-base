// Portal-mode Chell character builder (clean-room, procedural PS1-era model & texture atlas).
// Modifies the loaded skater's mesh in-place (preserving skeleton rigging, animation, and PS1
// polygon density), sculpts Chell's silhouette, attaches low-poly ponytail / tied orange waist
// wrap / Long Fall Boot heel springs, and maps every triangle onto a crisp 256x256 Chell atlas.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "character.h"
#include "physics/pose.h"
#include "renderer.h"

namespace thps::portal {

struct ChellBuildStats {
  size_t base_triangles = 0;
  size_t added_triangles = 0;
  size_t total_triangles = 0;
  int classified_bones = 0;
  bool has_ponytail = false;
  bool has_waist_wrap = false;
  int heel_springs = 0;
};

// Generates the 256x256 RGBA8 procedural PS1 texture atlas for Chell + Aperture test-chamber deck.
Renderer::CustomTexture build_chell_texture_atlas();

// Core pure-data builder (testable headless on synthetic skeletons without a retail package).
bool build_chell_mesh_from_pose(std::span<const ThpsVertex> src_verts,
                                std::span<const uint32_t> src_indices,
                                const std::vector<uint16_t>& parents,
                                const std::vector<phys::BonePose>& rest_pose,
                                Renderer::CustomMesh* out,
                                ChellBuildStats* stats = nullptr);

// Builds the modified Chell character mesh from a loaded Character's rest pose (frame 0).
bool build_chell_character(const Character& ch, Renderer::CustomMesh* out, ChellBuildStats* stats = nullptr);

}  // namespace thps::portal
