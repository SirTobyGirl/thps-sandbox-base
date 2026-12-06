#include "experiments/portal/portal_character.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace thps::portal {
namespace {

constexpr int kAtlasSize = 256;
constexpr int kTileSize = 64;
constexpr float kPi = 3.14159265358979323846f;

struct RGB {
  float r, g, b;
};

inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline RGB lerp(RGB a, RGB b, float t) { return {lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t)}; }
inline RGB mul(RGB c, float s) { return {c.r * s, c.g * s, c.b * s}; }

inline uint8_t to_u8(float v) { return static_cast<uint8_t>(std::lround(clamp01(v) * 255.0f)); }

// Deterministic 2D hash for crisp PS1 fabric/grip noise.
inline float hash2(int x, int y) {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return static_cast<float>((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
}

void put_tile_pixel(std::vector<uint8_t>& rgba, int tx, int ty, int lx, int ly, RGB c) {
  const int x = tx * kTileSize + lx;
  const int y = ty * kTileSize + ly;
  const size_t idx = (static_cast<size_t>(y) * kAtlasSize + static_cast<size_t>(x)) * 4;
  rgba[idx + 0] = to_u8(c.r);
  rgba[idx + 1] = to_u8(c.g);
  rgba[idx + 2] = to_u8(c.b);
  rgba[idx + 3] = 255;
}

// Maps tile-local (u, v) in [0, 1] into atlas UV with a 2-texel gutter to eliminate edge bleed.
void tile_uv(int tx, int ty, float u, float v, float out_uv[2]) {
  const float u0 = (static_cast<float>(tx * kTileSize) + 2.0f) / static_cast<float>(kAtlasSize);
  const float v0 = (static_cast<float>(ty * kTileSize) + 2.0f) / static_cast<float>(kAtlasSize);
  const float span = static_cast<float>(kTileSize - 4) / static_cast<float>(kAtlasSize);
  out_uv[0] = u0 + clamp01(u) * span;
  out_uv[1] = v0 + clamp01(v) * span;
}

// ---- Reference Palette (sampled from the Chell character reference) ----
constexpr RGB kHairDark{0.08f, 0.06f, 0.055f};
constexpr RGB kHairMid{0.14f, 0.10f, 0.085f};
constexpr RGB kHairHi{0.23f, 0.17f, 0.14f};

constexpr RGB kSkinBase{0.84f, 0.61f, 0.45f};
constexpr RGB kSkinShadow{0.68f, 0.46f, 0.33f};
constexpr RGB kSkinHi{0.92f, 0.72f, 0.56f};
constexpr RGB kLipColor{0.64f, 0.33f, 0.28f};

constexpr RGB kTankWhite{0.91f, 0.90f, 0.86f};
constexpr RGB kTankShade{0.77f, 0.75f, 0.70f};
constexpr RGB kTankTrim{0.61f, 0.70f, 0.74f};
constexpr RGB kTankBand{0.55f, 0.64f, 0.68f};
constexpr RGB kTankBandDark{0.41f, 0.49f, 0.53f};
constexpr RGB kLogoDark{0.14f, 0.16f, 0.18f};

constexpr RGB kShortsDark{0.19f, 0.17f, 0.17f};
constexpr RGB kShortsMid{0.26f, 0.24f, 0.23f};

constexpr RGB kOrangeBase{0.79f, 0.30f, 0.12f};
constexpr RGB kOrangeHi{0.89f, 0.41f, 0.18f};
constexpr RGB kOrangeDark{0.52f, 0.17f, 0.06f};
constexpr RGB kLiningCream{0.91f, 0.87f, 0.79f};
constexpr RGB kLiningShade{0.78f, 0.72f, 0.63f};
constexpr RGB kKneePatch{0.42f, 0.16f, 0.08f};
constexpr RGB kKneeDark{0.31f, 0.11f, 0.05f};

constexpr RGB kWristWhite{0.92f, 0.91f, 0.88f};
constexpr RGB kWristLine{0.75f, 0.73f, 0.69f};

constexpr RGB kStrapBlack{0.09f, 0.09f, 0.10f};
constexpr RGB kBuckleGrey{0.36f, 0.38f, 0.41f};

constexpr RGB kBootWhite{0.93f, 0.93f, 0.90f};
constexpr RGB kBootShade{0.79f, 0.78f, 0.74f};
constexpr RGB kBootSeam{0.34f, 0.35f, 0.37f};
constexpr RGB kSoleBlack{0.08f, 0.08f, 0.095f};
constexpr RGB kCarbonEdge{0.27f, 0.29f, 0.33f};

constexpr RGB kPortalBlue{0.12f, 0.64f, 1.00f};
constexpr RGB kPortalOrange{1.00f, 0.48f, 0.10f};

void paint_torso_tile(std::vector<uint8_t>& rgba, int tx, int ty, bool front) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 1.0f - 0.18f * std::pow(clamp01(dx * 2.0f), 1.6f);
      const float rib = (std::sin(u * 64.0f) * 0.015f) + (hash2(x, y) - 0.5f) * 0.02f;
      RGB c = kTankWhite;

      if (v < 0.68f) {
        // Neck & bare shoulders above tank straps.
        const float scoop = front ? (0.14f + 0.05f * std::cos(clamp01(dx / 0.22f) * kPi * 0.5f))
                                  : (0.11f + 0.03f * std::cos(clamp01(dx / 0.18f) * kPi * 0.5f));
        const float arm_cut = front ? (0.37f + 0.14f * clamp01((v - 0.06f) / 0.24f))
                                    : (0.28f + 0.22f * clamp01((v - 0.06f) / 0.26f));
        if ((dx < 0.21f && v < scoop) || (v < 0.30f && dx > arm_cut)) {
          c = mul(lerp(kSkinShadow, kSkinBase, cyl), 1.0f + rib * 0.5f);
        } else if ((dx < 0.25f && v < scoop + 0.045f) || (v < 0.32f && dx > arm_cut - 0.045f)) {
          c = mul(kTankTrim, cyl);
        } else {
          // Ribbed off-white tank top with subtle lower-chest contour.
          const float bust = front ? (0.06f * std::sin(clamp01((v - 0.20f) / 0.38f) * kPi)) : 0.0f;
          const float wrinkle = 0.035f * std::sin(v * 38.0f + dx * 6.0f);
          c = mul(lerp(kTankShade, kTankWhite, clamp01(0.65f + bust + wrinkle)), cyl + rib);

          // Front chest Aperture-style circular shutter emblem + dark wordmark bar.
          if (front && v >= 0.23f && v <= 0.36f) {
            const float ex = (u - 0.31f) * 1.15f;
            const float ey = (v - 0.295f) * 1.25f;
            const float er = std::sqrt(ex * ex + ey * ey);
            if (er >= 0.028f && er <= 0.058f) {
              // Segmented aperture ring
              const float ang = std::atan2(ey, ex);
              if (std::fabs(std::sin(ang * 4.0f)) > 0.18f) c = kLogoDark;
            }
            // Bold pixel wordmark ("APERTURE" style graphic bar)
            if (u >= 0.40f && u <= 0.77f && v >= 0.265f && v <= 0.318f) {
              const int gx = static_cast<int>((u - 0.40f) * 68.0f);
              const int gy = static_cast<int>((v - 0.265f) * 90.0f);
              const bool letter_gap = (gx % 3 == 2);
              const bool mid_bar = (gy == 2) || (gy == 0 && (gx % 6 != 1)) || (gy == 4 && (gx % 6 != 4));
              if (!letter_gap && (mid_bar || (gx % 3 == 0))) c = kLogoDark;
            }
            // Fine subtitle rule below wordmark
            if (u >= 0.42f && u <= 0.75f && v >= 0.330f && v <= 0.344f && ((x % 2) == 0)) {
              c = lerp(c, kLogoDark, 0.65f);
            }
          }
        }
      } else if (v < 0.80f) {
        // Pale slate-blue fitted waistband at bottom of tank top.
        const float fold = 0.5f + 0.5f * std::sin((v - 0.68f) * 105.0f);
        c = mul(lerp(kTankBandDark, kTankBand, 0.55f + 0.35f * fold), cyl);
        if (v < 0.70f || v > 0.785f) c = mul(kTankBandDark, cyl);
      } else if (v < 0.94f) {
        // Dark charcoal undershorts waist section.
        c = mul(lerp(kShortsDark, kShortsMid, 0.55f * cyl), 1.0f + rib);
        if (dx < 0.018f) c = mul(kShortsDark, 0.75f);  // center vertical seam
      } else {
        // Seamless blend into burnt-orange tied waist below.
        c = mul(kOrangeBase, cyl);
      }

      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_face_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      // Hair cap & side bangs framing the face.
      const float bang_y = 0.20f + 0.14f * std::pow(clamp01(dx / 0.42f), 1.4f) - 0.04f * std::exp(-std::pow((u - 0.47f) * 14.0f, 2.0f));
      const float side_hair = 0.38f - 0.10f * clamp01((v - 0.52f) / 0.40f);
      if (v < bang_y || (dx > side_hair && v < 0.82f)) {
        const float strand = 0.5f + 0.5f * std::sin(u * 95.0f + v * 12.0f);
        RGB h = lerp(kHairDark, kHairMid, strand);
        if (v > 0.08f && v < 0.22f) h = lerp(h, kHairHi, 0.35f * strand);
        put_tile_pixel(rgba, tx, ty, x, y, h);
        continue;
      }

      // Warm tanned face base with nose/cheek highlight and jaw contour.
      const float oval = clamp01(1.0f - (dx * dx * 3.2f + (v - 0.56f) * (v - 0.56f) * 1.4f));
      RGB c = lerp(kSkinShadow, kSkinBase, 0.45f + 0.55f * oval);
      if (dx < 0.10f && v > 0.34f && v < 0.66f) c = lerp(c, kSkinHi, 0.28f);  // nose bridge highlight
      if (v > 0.88f) c = lerp(c, kSkinShadow, 0.45f);                          // chin/neck shadow

      // Arched dark eyebrows.
      for (float side : {-1.0f, 1.0f}) {
        const float ex = (u - (0.5f + side * 0.17f)) / 0.10f;
        const float arch = -0.022f * (1.0f - ex * ex);
        const float ey = (v - (0.415f + arch)) / 0.020f;
        if (std::fabs(ex) <= 1.0f && std::fabs(ey) <= 1.0f) {
          c = lerp(c, kHairDark, 0.85f);
        }
      }

      // Expressive dark almond eyes.
      for (float side : {-1.0f, 1.0f}) {
        const float cx = 0.5f + side * 0.165f;
        const float cy = 0.495f;
        const float ex = (u - cx) / 0.085f;
        const float ey = (v - cy) / 0.042f;
        const float d2 = ex * ex + ey * ey;
        if (d2 <= 1.0f) {
          c = RGB{0.90f, 0.87f, 0.83f};  // sclera
          const float ix = (u - cx) / 0.045f;
          const float iy = (v - cy) / 0.036f;
          if (ix * ix + iy * iy <= 1.0f) {
            c = RGB{0.16f, 0.11f, 0.09f};  // dark iris/pupil
            if ((u - (cx - 0.015f)) * (u - (cx - 0.015f)) + (v - (cy - 0.012f)) * (v - (cy - 0.012f)) < 0.00025f) {
              c = RGB{0.98f, 0.96f, 0.92f};  // catchlight
            }
          }
          if (ey < -0.55f) c = kHairDark;  // upper lash line
        }
      }

      // Subtle nose shadow.
      if (dx < 0.06f && v >= 0.62f && v <= 0.67f) {
        c = lerp(c, kSkinShadow, 0.55f);
      }

      // Lips.
      const float lx = (u - 0.5f) / 0.105f;
      const float ly = (v - 0.765f) / 0.038f;
      if (lx * lx + ly * ly <= 1.0f) {
        c = ly < 0.0f ? mul(kLipColor, 0.85f) : lerp(kLipColor, kSkinHi, 0.18f);
      }

      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_hair_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float strand = 0.5f + 0.5f * std::sin(u * 120.0f + std::sin(v * 14.0f) * 1.6f);
      const float sheen = std::exp(-std::pow((v - 0.36f) * 6.0f, 2.0f));
      RGB c = lerp(kHairDark, kHairMid, strand * 0.85f);
      c = lerp(c, kHairHi, sheen * (0.28f + 0.30f * strand));
      if (v > 0.05f && v < 0.11f) c = RGB{0.16f, 0.17f, 0.19f};  // hair tie band near ponytail root
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_arm_tile(std::vector<uint8_t>& rgba, int tx, int ty, bool with_wrist_wrap) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float cyl = 0.82f + 0.18f * std::sin(u * kPi);
      const float n = (hash2(x, y) - 0.5f) * 0.025f;
      RGB c = mul(lerp(kSkinShadow, kSkinBase, 0.55f + 0.35f * std::sin(u * kPi)), 1.0f + n);
      if (v > 0.88f) c = lerp(c, kSkinShadow, 0.20f);  // hand / fingers subtle shade
      if (with_wrist_wrap && v >= 0.69f && v <= 0.86f) {
        const float wrap_stripe = 0.5f + 0.5f * std::sin((v - 0.69f) * 145.0f + u * 4.0f);
        c = mul(lerp(kWristLine, kWristWhite, 0.55f + 0.45f * wrap_stripe), cyl);
        if (v < 0.708f || v > 0.842f) c = mul(kWristLine, cyl);
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_waist_tile(std::vector<uint8_t>& rgba, int tx, int ty, bool hanging_sleeve) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float n = (hash2(x, y) - 0.5f) * 0.03f;
      if (!hanging_sleeve && v < 0.22f) {
        const float cyl = 0.84f + 0.16f * std::sin(u * kPi);
        put_tile_pixel(rgba, tx, ty, x, y, mul(kShortsMid, cyl + n));
        continue;
      }
      const float fold = 0.5f + 0.5f * std::sin(u * 26.0f + v * 16.0f);
      RGB c = lerp(kOrangeDark, lerp(kOrangeBase, kOrangeHi, fold), 0.38f + 0.62f * fold);
      // Cream-white inner jumpsuit lining peeking out on folded sides of tied waist & sleeves.
      const bool lining = hanging_sleeve ? (u < 0.28f && v > 0.14f && v < 0.84f)
                                         : ((u < 0.26f || u > 0.74f) && v > 0.34f && v < 0.74f);
      if (lining) {
        c = lerp(kLiningShade, kLiningCream, 0.45f + 0.55f * fold);
      }
      if (!hanging_sleeve && std::fabs(u - 0.5f) < 0.09f && v > 0.30f && v < 0.78f) {
        // Knotted center fold shading.
        const float knot = 0.5f + 0.5f * std::sin(v * 34.0f);
        c = lerp(kOrangeDark, kOrangeHi, 0.30f + 0.55f * knot);
      }
      put_tile_pixel(rgba, tx, ty, x, y, mul(c, 1.0f + n));
    }
  }
}

void paint_leg_tile(std::vector<uint8_t>& rgba, int tx, int ty, bool front) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 0.78f + 0.22f * std::sin(u * kPi);
      const float fold = 0.5f + 0.5f * std::sin(v * 42.0f + u * 8.0f);
      const float n = (hash2(x, y) - 0.5f) * 0.025f;
      RGB c = mul(lerp(kOrangeDark, lerp(kOrangeBase, kOrangeHi, fold * 0.65f), 0.48f + 0.48f * cyl), 1.0f + n);

      if (v >= 0.36f && v <= 0.57f) {
        if (front && dx < 0.34f) {
          // Dark burnt-sienna rectangular knee reinforcement pad.
          const bool border = (dx > 0.30f || v < 0.385f || v > 0.545f);
          c = mul(border ? kKneeDark : lerp(kKneeDark, kKneePatch, 0.55f + 0.35f * cyl), 1.0f + n);
        } else if (!front && v > 0.43f && v < 0.50f) {
          c = mul(kOrangeDark, 0.90f);  // back-of-knee crease
        }
      } else if ((v >= 0.64f && v <= 0.71f) || (v >= 0.76f && v <= 0.82f)) {
        // Two crisp jet-black horizontal Long Fall Boot shin straps.
        c = kStrapBlack;
        if (front && dx < 0.08f) c = kBuckleGrey;
      } else if (v > 0.82f && v < 0.91f) {
        // V-cutout showing a sliver of bare shin skin framed by the cream-white boot cuff.
        const float notch = 0.22f * clamp01((0.91f - v) / 0.09f);
        if (front && dx < notch + 0.08f) {
          c = mul(kSkinBase, cyl);
        } else {
          c = mul(lerp(kBootShade, kBootWhite, cyl), 1.0f + n * 0.5f);
          if (front && std::fabs(dx - (notch + 0.095f)) < 0.03f) c = kBootSeam;
        }
      } else if (v >= 0.91f) {
        // Cream-white Long Fall Boot upper shaft.
        c = mul(lerp(kBootShade, kBootWhite, cyl), 1.0f + n * 0.5f);
        if (dx < 0.025f) c = kBootSeam;
      }

      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_boot_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 0.78f + 0.22f * std::sin(u * kPi);
      RGB c;
      if (v < 0.74f) {
        // Glossy cream-white sculpted Long Fall Boot upper with sleek technical seam lines.
        const float spec = std::exp(-std::pow((u - 0.44f) * 6.5f, 2.0f));
        c = lerp(kBootShade, kBootWhite, clamp01(0.45f + 0.45f * cyl + 0.22f * spec));
        if (dx < 0.025f || (v > 0.34f && v < 0.38f) || (v > 0.70f && v < 0.74f)) {
          c = lerp(c, kBootSeam, 0.72f);
        }
      } else {
        // Jet-black rubber sole & black toe cap.
        c = (v < 0.79f) ? kCarbonEdge : kSoleBlack;
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_spring_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const bool edge = (u < 0.16f || u > 0.84f);
      const float weave = ((x + y) & 1) ? 0.02f : 0.0f;
      RGB c = edge ? kCarbonEdge : RGB{kSoleBlack.r + weave, kSoleBlack.g + weave, kSoleBlack.b + weave};
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_board_tiles(std::vector<uint8_t>& rgba) {
  // Tile (0, 3): Top grip tape with Portal Blue & Orange stripes.
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float g = 0.10f + 0.05f * hash2(x, y);
      RGB c{g, g, g + 0.01f};
      if (v > 0.12f && v < 0.19f && u > 0.14f && u < 0.86f) c = kPortalBlue;
      if (v > 0.81f && v < 0.88f && u > 0.14f && u < 0.86f) c = kPortalOrange;
      put_tile_pixel(rgba, 0, 3, x, y, c);
    }
  }
  // Tile (1, 3): Bottom Aperture laboratory white deck with interlocking Blue & Orange portal rings.
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      RGB c{0.91f, 0.92f, 0.94f};
      if (u < 0.09f || u > 0.91f) c = RGB{0.20f, 0.22f, 0.25f};
      const float db = std::hypot((u - 0.5f) * 1.45f, (v - 0.34f) * 1.0f);
      const float dor = std::hypot((u - 0.5f) * 1.45f, (v - 0.66f) * 1.0f);
      if (db > 0.14f && db < 0.23f) c = kPortalBlue;
      if (dor > 0.14f && dor < 0.23f) c = kPortalOrange;
      put_tile_pixel(rgba, 1, 3, x, y, c);
    }
  }
}

// ---- Skeleton & Geometry Helpers ----

Vec3 to_char_yup(const ThpsVertex& v, const phys::BonePose& b) {
  float w[3];
  for (int r = 0; r < 3; ++r)
    w[r] = (b.R.m[r][0] * v.pos[0] + b.R.m[r][1] * v.pos[1] + b.R.m[r][2] * v.pos[2]) / 4096.0f + b.t[r] / 16.0f;
  return {w[0], -w[1], w[2]};
}

void to_bone_local(Vec3 p_yup, const phys::BonePose& b, float out_pos[3]) {
  const float dx = p_yup.x - b.t[0] / 16.0f;
  const float dy = -p_yup.y - b.t[1] / 16.0f;
  const float dz = p_yup.z - b.t[2] / 16.0f;
  for (int c = 0; c < 3; ++c) {
    out_pos[c] = (b.R.m[0][c] * dx + b.R.m[1][c] * dy + b.R.m[2][c] * dz) / 4096.0f;
  }
}

enum class BoneRole { Unknown, Board, Head, Torso, Pelvis, LeftArm, RightArm, LeftLeg, RightLeg, LeftFoot, RightFoot };

struct BoneStats {
  Vec3 bmin{1e9f, 1e9f, 1e9f};
  Vec3 bmax{-1e9f, -1e9f, -1e9f};
  Vec3 sum{0, 0, 0};
  Vec3 center{0, 0, 0};
  size_t count = 0;
  BoneRole role = BoneRole::Unknown;
};

bool is_descendant(int bone, int ancestor, const std::vector<uint16_t>& parents) {
  int cur = bone;
  for (size_t step = 0; step < parents.size() + 1; ++step) {
    if (cur == ancestor) return true;
    const int p = static_cast<int>(parents[static_cast<size_t>(cur)]);
    if (p == cur) break;
    cur = p;
  }
  return false;
}

uint8_t shade_byte(Vec3 outward_n) {
  static const Vec3 kLight = normalize(Vec3{0.42f, 0.78f, 0.46f});
  const float ndl = std::max(0.0f, dot(outward_n, kLight));
  const float lit = 0.74f + 0.34f * ndl;  // 1.0 == 128 in PS1 textured vertex modulation
  return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(lit * 128.0f)), 88, 144));
}

// Emits a triangle into the custom mesh in character-space Y-up, converting each vertex back to `bone`'s local space.
void emit_local_tri(Renderer::CustomMesh& out,
                    uint32_t bone,
                    const phys::BonePose& pose,
                    Vec3 a, Vec3 b, Vec3 c,
                    const float uva[2], const float uvb[2], const float uvc[2],
                    Vec3 part_center) {
  Vec3 n = cross(b - a, c - a);
  const float nl = std::sqrt(dot(n, n));
  n = nl > 1e-6f ? n * (1.0f / nl) : Vec3{0, 1, 0};
  const Vec3 cen = (a + b + c) * (1.0f / 3.0f);
  if (dot(n, cen - part_center) < 0.0f) n = n * -1.0f;
  const uint8_t sh = shade_byte(n);

  const Vec3 pts[3] = {a, b, c};
  const float* uvs[3] = {uva, uvb, uvc};
  const uint32_t base = static_cast<uint32_t>(out.vertices.size());
  for (int k = 0; k < 3; ++k) {
    ThpsVertex v{};
    to_bone_local(pts[k], pose, v.pos);
    v.uv[0] = uvs[k][0];
    v.uv[1] = uvs[k][1];
    v.rgba[0] = v.rgba[1] = v.rgba[2] = sh;
    v.rgba[3] = 255;
    v.part = bone;
    out.vertices.push_back(v);
    out.indices.push_back(base + static_cast<uint32_t>(k));
  }
}

void emit_quad(Renderer::CustomMesh& out,
               uint32_t bone,
               const phys::BonePose& pose,
               Vec3 p00, Vec3 p10, Vec3 p11, Vec3 p01,
               int tx, int ty,
               float u0, float v0, float u1, float v1,
               Vec3 part_center) {
  float uv00[2], uv10[2], uv11[2], uv01[2];
  tile_uv(tx, ty, u0, v0, uv00);
  tile_uv(tx, ty, u1, v0, uv10);
  tile_uv(tx, ty, u1, v1, uv11);
  tile_uv(tx, ty, u0, v1, uv01);
  emit_local_tri(out, bone, pose, p00, p10, p11, uv00, uv10, uv11, part_center);
  emit_local_tri(out, bone, pose, p00, p11, p01, uv00, uv11, uv01, part_center);
}

}  // namespace

Renderer::CustomTexture build_chell_texture_atlas() {
  Renderer::CustomTexture tex;
  tex.width = kAtlasSize;
  tex.height = kAtlasSize;
  tex.rgba.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4, 255);

  // Fill background with neutral opaque grey first.
  for (size_t i = 0; i < tex.rgba.size(); i += 4) {
    tex.rgba[i + 0] = 128;
    tex.rgba[i + 1] = 128;
    tex.rgba[i + 2] = 128;
    tex.rgba[i + 3] = 255;
  }

  paint_torso_tile(tex.rgba, 0, 0, true);
  paint_torso_tile(tex.rgba, 1, 0, false);
  paint_face_tile(tex.rgba, 2, 0);
  paint_hair_tile(tex.rgba, 3, 0);

  paint_arm_tile(tex.rgba, 0, 1, false);
  paint_arm_tile(tex.rgba, 1, 1, true);
  paint_waist_tile(tex.rgba, 2, 1, false);
  paint_waist_tile(tex.rgba, 3, 1, true);

  paint_leg_tile(tex.rgba, 0, 2, true);
  paint_leg_tile(tex.rgba, 1, 2, false);
  paint_boot_tile(tex.rgba, 2, 2);
  paint_spring_tile(tex.rgba, 3, 2);

  paint_board_tiles(tex.rgba);
  return tex;
}

bool build_chell_mesh_from_pose(std::span<const ThpsVertex> src_verts,
                                std::span<const uint32_t> src_indices,
                                const std::vector<uint16_t>& parents,
                                const std::vector<phys::BonePose>& rest_pose,
                                Renderer::CustomMesh* out,
                                ChellBuildStats* stats) {
  if (!out || src_verts.empty() || src_indices.size() < 3 || rest_pose.empty()) return false;

  const size_t nb = rest_pose.size();
  std::vector<BoneStats> bstats(nb);
  Vec3 all_min{1e9f, 1e9f, 1e9f}, all_max{-1e9f, -1e9f, -1e9f};

  std::vector<Vec3> char_pts(src_verts.size());
  for (size_t i = 0; i < src_verts.size(); ++i) {
    const size_t b = src_verts[i].part < nb ? src_verts[i].part : 0;
    const Vec3 p = to_char_yup(src_verts[i], rest_pose[b]);
    char_pts[i] = p;
    BoneStats& bs = bstats[b];
    bs.bmin.x = std::min(bs.bmin.x, p.x); bs.bmin.y = std::min(bs.bmin.y, p.y); bs.bmin.z = std::min(bs.bmin.z, p.z);
    bs.bmax.x = std::max(bs.bmax.x, p.x); bs.bmax.y = std::max(bs.bmax.y, p.y); bs.bmax.z = std::max(bs.bmax.z, p.z);
    bs.sum = bs.sum + p;
    ++bs.count;
    all_min.x = std::min(all_min.x, p.x); all_min.y = std::min(all_min.y, p.y); all_min.z = std::min(all_min.z, p.z);
    all_max.x = std::max(all_max.x, p.x); all_max.y = std::max(all_max.y, p.y); all_max.z = std::max(all_max.z, p.z);
  }
  for (BoneStats& bs : bstats) {
    if (bs.count > 0) bs.center = bs.sum * (1.0f / static_cast<float>(bs.count));
  }
  const float all_h = std::max(1.0f, all_max.y - all_min.y);

  // 1. Identify skateboard bones (flat wide geometry near the very bottom).
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0) continue;
    const Vec3 ext = bstats[b].bmax - bstats[b].bmin;
    const float hspan = std::max(ext.x, ext.z);
    if (bstats[b].center.y < all_min.y + 0.16f * all_h && (hspan > 2.2f * std::max(0.5f, ext.y) || hspan > 0.34f * all_h)) {
      bstats[b].role = BoneRole::Board;
    }
  }

  // 2. Compute human-body vertical bounds & horizontal spine center.
  float body_ymin = 1e9f, body_ymax = -1e9f;
  Vec3 spine_sum{0, 0, 0};
  size_t spine_cnt = 0;
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board) continue;
    body_ymin = std::min(body_ymin, bstats[b].bmin.y);
    body_ymax = std::max(body_ymax, bstats[b].bmax.y);
  }
  if (body_ymin >= body_ymax) {
    body_ymin = all_min.y;
    body_ymax = all_max.y;
  }
  const float body_h = std::max(1.0f, body_ymax - body_ymin);
  auto norm_y = [&](float y) { return (y - body_ymin) / body_h; };

  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board) continue;
    const float t = norm_y(bstats[b].center.y);
    if (t >= 0.42f && t <= 0.88f) {
      spine_sum = spine_sum + bstats[b].center * static_cast<float>(bstats[b].count);
      spine_cnt += bstats[b].count;
    }
  }
  const Vec3 body_center = spine_cnt > 0 ? spine_sum * (1.0f / static_cast<float>(spine_cnt))
                                         : (all_min + all_max) * 0.5f;

  // 3. Identify Head bone (highest human bone).
  int head_bone = -1;
  float best_head_y = -1e9f;
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board) continue;
    if (bstats[b].bmax.y > best_head_y) {
      best_head_y = bstats[b].bmax.y;
      head_bone = static_cast<int>(b);
    }
  }
  if (head_bone >= 0 && norm_y(bstats[static_cast<size_t>(head_bone)].center.y) >= 0.72f) {
    bstats[static_cast<size_t>(head_bone)].role = BoneRole::Head;
  } else {
    head_bone = -1;
  }

  // 4. Determine anatomical lateral (right_xz) and forward (fwd_xz) axes from upper-body & leg spread.
  Vec3 lat_axis{1, 0, 0};
  {
    // Principal horizontal axis of upper-body non-head bones (shoulders/arms spread along right/left).
    float cxx = 0, cxz = 0, czz = 0;
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board || static_cast<int>(b) == head_bone) continue;
      const float t = norm_y(bstats[b].center.y);
      if (t >= 0.52f && t <= 0.86f) {
        const float dx = bstats[b].center.x - body_center.x;
        const float dz = bstats[b].center.z - body_center.z;
        cxx += dx * dx;
        cxz += dx * dz;
        czz += dz * dz;
      }
    }
    if (cxx + czz > 1e-3f) {
      const float ang = 0.5f * std::atan2(2.0f * cxz, cxx - czz);
      lat_axis = normalize(Vec3{std::cos(ang), 0.0f, std::sin(ang)});
    }
  }
  Vec3 fwd_xz = normalize(Vec3{-lat_axis.z, 0.0f, lat_axis.x});
  // Orient fwd_xz toward the side where hands/feet reach forward relative to torso center.
  {
    float reach = 0.0f;
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board) continue;
      const float t = norm_y(bstats[b].center.y);
      if (t < 0.22f || (t > 0.38f && t < 0.62f)) {
        const Vec3 d = bstats[b].center - body_center;
        reach += dot(Vec3{d.x, 0, d.z}, fwd_xz);
      }
    }
    if (reach < -1e-3f) fwd_xz = fwd_xz * -1.0f;
    // If symmetric (e.g. T-pose where reach ≈ 0), default to +Z-facing.
    if (std::fabs(reach) <= 1e-3f && fwd_xz.z < 0.0f) fwd_xz = fwd_xz * -1.0f;
  }
  // Left-handed Y-up: right = up x fwd.
  const Vec3 right_xz = normalize(cross(Vec3{0, 1, 0}, fwd_xz));

  // 5. Classify remaining bones into Pelvis, Torso, Left/Right Arm, Left/Right Leg, Left/Right Foot.
  int pelvis_bone = -1;
  float best_pelvis_score = 1e9f;
  int left_foot_bone = -1, right_foot_bone = -1;
  float best_lfoot_y = 1e9f, best_rfoot_y = 1e9f;

  // Compute skeleton root / central spine bones first.
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0 || bstats[b].role != BoneRole::Unknown) continue;
    const float t = norm_y(bstats[b].center.y);
    const Vec3 d = bstats[b].center - body_center;
    const float lat = dot(Vec3{d.x, 0, d.z}, right_xz);
    const float abs_lat = std::fabs(lat);

    if (t >= 0.42f && t <= 0.62f && abs_lat < 0.12f * body_h) {
      const float score = std::fabs(t - 0.50f) + abs_lat / body_h;
      if (score < best_pelvis_score) {
        best_pelvis_score = score;
        pelvis_bone = static_cast<int>(b);
      }
    }
  }
  if (pelvis_bone >= 0) bstats[static_cast<size_t>(pelvis_bone)].role = BoneRole::Pelvis;

  // Identify arms vs torso vs legs.
  std::vector<int> left_arm_bones, right_arm_bones;
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0 || bstats[b].role != BoneRole::Unknown) continue;
    const float t = norm_y(bstats[b].center.y);
    const Vec3 d = bstats[b].center - body_center;
    const float lat = dot(Vec3{d.x, 0, d.z}, right_xz);
    const float abs_lat = std::fabs(lat);
    const float horiz_dist = std::hypot(d.x, d.z);

    if (t >= 0.54f && abs_lat < 0.11f * body_h && horiz_dist < 0.14f * body_h) {
      bstats[b].role = BoneRole::Torso;
    } else if (t >= 0.46f && (abs_lat >= 0.11f * body_h || horiz_dist >= 0.14f * body_h)) {
      // Check whether this bone has a descendant reaching down to foot level (if so, it's a leg/hip!).
      bool reaches_low = false;
      if (parents.size() == nb) {
        for (size_t c = 0; c < nb; ++c) {
          if (bstats[c].count == 0 || bstats[c].role == BoneRole::Board) continue;
          if (is_descendant(static_cast<int>(c), static_cast<int>(b), parents) && norm_y(bstats[c].center.y) < 0.26f) {
            reaches_low = true;
            break;
          }
        }
      }
      if (reaches_low) {
        bstats[b].role = (lat >= 0.0f) ? BoneRole::RightLeg : BoneRole::LeftLeg;
      } else {
        bstats[b].role = (lat >= 0.0f) ? BoneRole::RightArm : BoneRole::LeftArm;
        if (lat >= 0.0f) right_arm_bones.push_back(static_cast<int>(b));
        else left_arm_bones.push_back(static_cast<int>(b));
      }
    } else if (t < 0.46f) {
      // Lower body: legs or feet (unless hanging hand clearly descendant of an arm bone!).
      bool from_arm = false;
      if (parents.size() == nb) {
        for (int ab : left_arm_bones)
          if (is_descendant(static_cast<int>(b), ab, parents)) { bstats[b].role = BoneRole::LeftArm; from_arm = true; break; }
        for (int ab : right_arm_bones)
          if (!from_arm && is_descendant(static_cast<int>(b), ab, parents)) { bstats[b].role = BoneRole::RightArm; from_arm = true; break; }
      }
      if (!from_arm) {
        if (t < 0.14f) {
          if (lat >= 0.0f) {
            bstats[b].role = BoneRole::RightFoot;
            if (bstats[b].center.y < best_rfoot_y) { best_rfoot_y = bstats[b].center.y; right_foot_bone = static_cast<int>(b); }
          } else {
            bstats[b].role = BoneRole::LeftFoot;
            if (bstats[b].center.y < best_lfoot_y) { best_lfoot_y = bstats[b].center.y; left_foot_bone = static_cast<int>(b); }
          }
        } else {
          bstats[b].role = (lat >= 0.0f) ? BoneRole::RightLeg : BoneRole::LeftLeg;
        }
      }
    } else {
      bstats[b].role = BoneRole::Torso;
    }
  }

  // Fallback for left/right foot bones if none were strictly below t = 0.14: pick lowest leg bone on each side.
  if (left_foot_bone < 0 || right_foot_bone < 0) {
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0) continue;
      if (bstats[b].role == BoneRole::LeftLeg && bstats[b].center.y < best_lfoot_y) {
        best_lfoot_y = bstats[b].center.y;
        left_foot_bone = static_cast<int>(b);
      }
      if (bstats[b].role == BoneRole::RightLeg && bstats[b].center.y < best_rfoot_y) {
        best_rfoot_y = bstats[b].center.y;
        right_foot_bone = static_cast<int>(b);
      }
    }
  }
  // Fallback for pelvis bone if none centered in 0.42..0.62: pick Torso bone closest to t = 0.50.
  if (pelvis_bone < 0) {
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board || bstats[b].role == BoneRole::Head) continue;
      const float score = std::fabs(norm_y(bstats[b].center.y) - 0.50f);
      if (score < best_pelvis_score) {
        best_pelvis_score = score;
        pelvis_bone = static_cast<int>(b);
      }
    }
  }

  // Compute left/right leg axes and arm shoulder->hand spans for crisp UV mapping and sculpting.
  Vec3 left_leg_c = body_center - right_xz * (0.09f * body_h);
  Vec3 right_leg_c = body_center + right_xz * (0.09f * body_h);
  {
    Vec3 ls{0, 0, 0}, rs{0, 0, 0};
    size_t lc = 0, rc = 0;
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].role == BoneRole::LeftLeg || bstats[b].role == BoneRole::LeftFoot) { ls = ls + bstats[b].sum; lc += bstats[b].count; }
      if (bstats[b].role == BoneRole::RightLeg || bstats[b].role == BoneRole::RightFoot) { rs = rs + bstats[b].sum; rc += bstats[b].count; }
    }
    if (lc > 0) left_leg_c = ls * (1.0f / static_cast<float>(lc));
    if (rc > 0) right_leg_c = rs * (1.0f / static_cast<float>(rc));
  }

  auto compute_arm_span = [&](BoneRole arm_role, Vec3* out_root, float* out_len) {
    Vec3 shoulder = body_center + (arm_role == BoneRole::RightArm ? right_xz : right_xz * -1.0f) * (0.11f * body_h);
    shoulder.y = body_ymin + 0.80f * body_h;
    float max_d = 0.25f * body_h;
    for (size_t i = 0; i < src_verts.size(); ++i) {
      const size_t b = src_verts[i].part < nb ? src_verts[i].part : 0;
      if (bstats[b].role != arm_role) continue;
      const Vec3 d = char_pts[i] - shoulder;
      max_d = std::max(max_d, std::sqrt(dot(d, d)));
    }
    *out_root = shoulder;
    *out_len = std::max(1.0f, max_d);
  };
  Vec3 larm_root, rarm_root;
  float larm_len = 1.0f, rarm_len = 1.0f;
  compute_arm_span(BoneRole::LeftArm, &larm_root, &larm_len);
  compute_arm_span(BoneRole::RightArm, &rarm_root, &rarm_len);

  // 6. Seam-safe Chell silhouette sculpting (continuous function of character-space point so welded stitches stay welded!).
  auto sculpt_point = [&](Vec3 p, BoneRole role) -> Vec3 {
    if (role == BoneRole::Board) return p;
    const float t = norm_y(p.y);
    // Gentle athletic waist taper around tank-top waist (t in 0.54..0.72).
    if (role == BoneRole::Torso || role == BoneRole::Pelvis) {
      const float w = std::exp(-std::pow((t - 0.62f) / 0.075f, 2.0f));
      const float s = 1.0f - 0.13f * w;
      const Vec3 d = p - body_center;
      const float lat = dot(Vec3{d.x, 0, d.z}, right_xz);
      const float sag = dot(Vec3{d.x, 0, d.z}, fwd_xz);
      return {body_center.x + right_xz.x * (lat * s) + fwd_xz.x * (sag * (1.0f - 0.08f * w)),
              p.y,
              body_center.z + right_xz.z * (lat * s) + fwd_xz.z * (sag * (1.0f - 0.08f * w))};
    }
    // Slim baggy 90s skate pants into fitted orange jumpsuit trousers + tapered Long Fall Boot calves.
    if (role == BoneRole::LeftLeg || role == BoneRole::RightLeg) {
      const Vec3 axis = (role == BoneRole::RightLeg) ? right_leg_c : left_leg_c;
      const float w_leg = clamp01(1.0f - std::fabs(t - 0.28f) / 0.22f);
      const float s = 1.0f - 0.13f * w_leg;
      return {axis.x + (p.x - axis.x) * s, p.y, axis.z + (p.z - axis.z) * s};
    }
    return p;
  };

  // 7. Build output custom mesh: rebuild existing triangles with sculpted vertices, clean Chell UVs, and PS1 Gouraud shading.
  out->vertices.clear();
  out->indices.clear();
  out->batches.clear();
  out->textures.clear();
  out->textures.push_back(build_chell_texture_atlas());

  const size_t base_tris = src_indices.size() / 3;
  out->vertices.reserve(src_indices.size() + 260);
  out->indices.reserve(src_indices.size() + 260);

  const float torso_half_w = std::max(4.0f, 0.15f * body_h);
  const float leg_half_w = std::max(2.5f, 0.065f * body_h);
  const Vec3 head_center = (head_bone >= 0) ? bstats[static_cast<size_t>(head_bone)].center
                                            : Vec3{body_center.x, body_ymin + 0.91f * body_h, body_center.z};
  const float head_h = (head_bone >= 0)
                           ? std::max(4.0f, bstats[static_cast<size_t>(head_bone)].bmax.y - bstats[static_cast<size_t>(head_bone)].bmin.y)
                           : 0.14f * body_h;
  const float head_half_w = std::max(3.0f, head_h * 0.45f);

  // Board axes for crisp deck graphic projection.
  Vec3 board_min{1e9f, 1e9f, 1e9f}, board_max{-1e9f, -1e9f, -1e9f};
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].role != BoneRole::Board) continue;
    board_min.x = std::min(board_min.x, bstats[b].bmin.x); board_min.y = std::min(board_min.y, bstats[b].bmin.y); board_min.z = std::min(board_min.z, bstats[b].bmin.z);
    board_max.x = std::max(board_max.x, bstats[b].bmax.x); board_max.y = std::max(board_max.y, bstats[b].bmax.y); board_max.z = std::max(board_max.z, bstats[b].bmax.z);
  }
  const Vec3 board_ext = board_max - board_min;
  const bool board_along_z = board_ext.z >= board_ext.x;

  for (size_t ti = 0; ti < base_tris; ++ti) {
    const uint32_t idx[3] = {src_indices[ti * 3 + 0], src_indices[ti * 3 + 1], src_indices[ti * 3 + 2]};
    if (idx[0] >= src_verts.size() || idx[1] >= src_verts.size() || idx[2] >= src_verts.size()) continue;

    Vec3 p[3];
    size_t b[3];
    BoneRole r[3];
    for (int k = 0; k < 3; ++k) {
      b[k] = src_verts[idx[k]].part < nb ? src_verts[idx[k]].part : 0;
      r[k] = bstats[b[k]].role;
      p[k] = sculpt_point(char_pts[idx[k]], r[k]);
    }

    // Majority role for this triangle so all 3 vertices share one atlas tile (zero seam streaks).
    BoneRole tri_role = r[0];
    if (r[1] == r[2]) tri_role = r[1];
    const Vec3 cen = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
    const float cen_t = norm_y(cen.y);

    // Outward-oriented face normal (independent of PS1 winding).
    Vec3 part_ref = body_center;
    if (tri_role == BoneRole::Head) part_ref = head_center;
    else if (tri_role == BoneRole::LeftLeg || tri_role == BoneRole::LeftFoot) part_ref = {left_leg_c.x, cen.y, left_leg_c.z};
    else if (tri_role == BoneRole::RightLeg || tri_role == BoneRole::RightFoot) part_ref = {right_leg_c.x, cen.y, right_leg_c.z};
    else if (tri_role == BoneRole::Board) part_ref = (board_min + board_max) * 0.5f;
    else part_ref = {body_center.x, cen.y, body_center.z};

    Vec3 fn = cross(p[1] - p[0], p[2] - p[0]);
    const float fnl = std::sqrt(dot(fn, fn));
    fn = fnl > 1e-6f ? fn * (1.0f / fnl) : Vec3{0, 1, 0};
    if (dot(fn, cen - part_ref) < 0.0f) fn = fn * -1.0f;
    const bool is_front = dot(fn, fwd_xz) >= 0.0f;
    const uint8_t sh = shade_byte(fn);

    const uint32_t out_base = static_cast<uint32_t>(out->vertices.size());
    for (int k = 0; k < 3; ++k) {
      ThpsVertex v = src_verts[idx[k]];
      to_bone_local(p[k], rest_pose[b[k]], v.pos);
      v.rgba[0] = v.rgba[1] = v.rgba[2] = sh;
      v.rgba[3] = 255;

      const float vt = norm_y(p[k].y);
      const Vec3 d = p[k] - body_center;
      const float lat = dot(Vec3{d.x, 0, d.z}, right_xz);

      if (tri_role == BoneRole::Board) {
        const float u = board_along_z
                            ? (p[k].x - board_min.x) / std::max(1.0f, board_ext.x)
                            : (p[k].z - board_min.z) / std::max(1.0f, board_ext.z);
        const float vv = board_along_z
                             ? (p[k].z - board_min.z) / std::max(1.0f, board_ext.z)
                             : (p[k].x - board_min.x) / std::max(1.0f, board_ext.x);
        tile_uv(fn.y > 0.25f ? 0 : 1, 3, u, vv, v.uv);
      } else if (tri_role == BoneRole::Head) {
        const Vec3 hd = p[k] - head_center;
        const float hu = 0.5f + dot(Vec3{hd.x, 0, hd.z}, right_xz) / (2.0f * head_half_w);
        const float hv = clamp01(0.5f - hd.y / std::max(1.0f, head_h));
        if (dot(fn, fwd_xz) > 0.20f && (cen.y < head_center.y + 0.34f * head_h)) {
          tile_uv(2, 0, hu, hv, v.uv);  // Face
        } else {
          tile_uv(3, 0, hu, hv, v.uv);  // Dark hair
        }
      } else if (tri_role == BoneRole::LeftArm || tri_role == BoneRole::RightArm) {
        const bool is_right = (tri_role == BoneRole::RightArm);
        const Vec3 root = is_right ? rarm_root : larm_root;
        const float alen = is_right ? rarm_len : larm_len;
        const Vec3 ad = p[k] - root;
        const float s = clamp01(std::sqrt(dot(ad, ad)) / alen);
        const float au = 0.5f + 0.45f * clamp01(dot(Vec3{ad.x, 0, ad.z}, fwd_xz) / std::max(1.0f, 0.08f * body_h));
        tile_uv(is_right ? 1 : 0, 1, au, s, v.uv);
      } else if (tri_role == BoneRole::LeftFoot || tri_role == BoneRole::RightFoot || cen_t < 0.105f) {
        const Vec3 leg_c = (tri_role == BoneRole::RightFoot || lat >= 0.0f) ? right_leg_c : left_leg_c;
        const float fu = 0.5f + dot(Vec3{p[k].x - leg_c.x, 0, p[k].z - leg_c.z}, right_xz) / (2.2f * leg_half_w);
        const float fv = clamp01(1.0f - vt / 0.13f);
        tile_uv(2, 2, fu, fv, v.uv);  // Long Fall Boot + black sole
      } else if (tri_role == BoneRole::LeftLeg || tri_role == BoneRole::RightLeg || cen_t < 0.46f) {
        const Vec3 leg_c = (tri_role == BoneRole::RightLeg || lat >= 0.0f) ? right_leg_c : left_leg_c;
        const float lu = 0.5f + dot(Vec3{p[k].x - leg_c.x, 0, p[k].z - leg_c.z}, right_xz) / (2.2f * leg_half_w);
        const float lv = clamp01((0.49f - vt) / 0.36f);
        tile_uv(is_front ? 0 : 1, 2, lu, lv, v.uv);  // Orange trousers + knee pad + black straps + boot cuff
      } else if (tri_role == BoneRole::Pelvis && cen_t < 0.53f) {
        const float wu = 0.5f + lat / (2.1f * torso_half_w);
        const float wv = clamp01((0.56f - vt) / 0.14f);
        tile_uv(2, 1, wu, wv, v.uv);  // Dark shorts top + tied orange waist
      } else {
        // Upper torso & upper pelvis: continuous Front/Back Tank Top projection.
        const float tu = 0.5f + lat / (2.0f * torso_half_w);
        const float tv = clamp01((0.83f - vt) / 0.35f);
        tile_uv(is_front ? 0 : 1, 0, tu, tv, v.uv);
      }

      out->vertices.push_back(v);
      out->indices.push_back(out_base + static_cast<uint32_t>(k));
    }
  }

  // 8. Low-poly PS1-density Chell silhouette attachments (~76 triangles total).
  const size_t tris_before_add = out->indices.size() / 3;
  bool has_ponytail = false;
  bool has_waist_wrap = false;
  int heel_springs = 0;

  // 8a. Dark Ponytail attached to Head bone (16 triangles).
  if (head_bone >= 0) {
    const uint32_t hb = static_cast<uint32_t>(head_bone);
    const phys::BonePose& hp = rest_pose[hb];
    const float hr = std::max(3.5f, head_h * 0.46f);
    // Sweep cleanly out the back of the head (opposite facing direction).
    const Vec3 back_dir = normalize(fwd_xz * -1.0f);
    const Vec3 root = head_center + back_dir * (hr * 0.78f) + Vec3{0, hr * 0.05f, 0};
    const Vec3 mid1 = root + back_dir * (hr * 0.72f) + Vec3{0, -hr * 0.35f, 0};
    const Vec3 mid2 = root + back_dir * (hr * 0.96f) + Vec3{0, -hr * 1.10f, 0};
    const Vec3 tip = root + back_dir * (hr * 0.85f) + Vec3{0, -hr * 1.72f, 0};

    auto ring4 = [&](Vec3 c, float rx, float ry) {
      std::array<Vec3, 4> r;
      r[0] = c + right_xz * rx;
      r[1] = c + Vec3{0, ry, 0};
      r[2] = c - right_xz * rx;
      r[3] = c - Vec3{0, ry, 0};
      return r;
    };
    const auto r0 = ring4(root, hr * 0.26f, hr * 0.26f);
    const auto r1 = ring4(mid1, hr * 0.42f, hr * 0.34f);
    const auto r2 = ring4(mid2, hr * 0.28f, hr * 0.22f);
    for (int i = 0; i < 4; ++i) {
      const int j = (i + 1) & 3;
      emit_quad(*out, hb, hp, r0[i], r0[j], r1[j], r1[i], 3, 0, 0.1f, 0.06f, 0.9f, 0.42f, mid1);
      emit_quad(*out, hb, hp, r1[i], r1[j], r2[j], r2[i], 3, 0, 0.1f, 0.42f, 0.9f, 0.82f, mid2);
      float ua[2], ub[2], uc[2];
      tile_uv(3, 0, 0.2f, 0.82f, ua);
      tile_uv(3, 0, 0.8f, 0.82f, ub);
      tile_uv(3, 0, 0.5f, 0.98f, uc);
      emit_local_tri(*out, hb, hp, r2[i], r2[j], tip, ua, ub, uc, mid2);
    }
    has_ponytail = true;
  }

  // 8b. Tied Orange Jumpsuit Waist Sash + Front Draped Knot Sleeves attached to Pelvis bone (32 triangles).
  if (pelvis_bone >= 0) {
    const uint32_t pb = static_cast<uint32_t>(pelvis_bone);
    const phys::BonePose& pp = rest_pose[pb];
    const BoneStats& ps = bstats[pb];
    const Vec3 pext = ps.bmax - ps.bmin;
    const float wy = std::clamp(ps.center.y, body_ymin + 0.46f * body_h, body_ymin + 0.54f * body_h);
    const float pelv_lat = std::fabs(right_xz.x) * pext.x + std::fabs(right_xz.z) * pext.z;
    const float pelv_sag = std::fabs(fwd_xz.x) * pext.x + std::fabs(fwd_xz.z) * pext.z;
    const float rx = std::clamp(pelv_lat * 0.52f, 0.075f * body_h, 0.115f * body_h);
    const float rz = std::clamp(pelv_sag * 0.52f, 0.060f * body_h, 0.095f * body_h);
    const float band_h = 0.062f * body_h;
    const Vec3 wcen{ps.center.x, wy, ps.center.z};

    constexpr int kSegs = 8;
    std::array<Vec3, kSegs> top_r, bot_r;
    for (int i = 0; i < kSegs; ++i) {
      const float a = static_cast<float>(i) * (2.0f * kPi / static_cast<float>(kSegs));
      const float ca = std::cos(a), sa = std::sin(a);
      const Vec3 rad = right_xz * (ca * rx) + fwd_xz * (sa * rz);
      top_r[static_cast<size_t>(i)] = wcen + rad * 0.98f + Vec3{0, band_h * 0.45f, 0};
      bot_r[static_cast<size_t>(i)] = wcen + rad * 1.07f + Vec3{0, -band_h * 0.58f, 0};
    }
    for (int i = 0; i < kSegs; ++i) {
      const int j = (i + 1) % kSegs;
      const float u0 = static_cast<float>(i) / static_cast<float>(kSegs);
      const float u1 = static_cast<float>(i + 1) / static_cast<float>(kSegs);
      emit_quad(*out, pb, pp, top_r[static_cast<size_t>(i)], top_r[static_cast<size_t>(j)],
                bot_r[static_cast<size_t>(j)], bot_r[static_cast<size_t>(i)], 2, 1, u0, 0.28f, u1, 0.95f, wcen);
    }

    // Two knotted sleeves draping closely downward at the front of the hips.
    for (float side : {-1.0f, 1.0f}) {
      const Vec3 s_top = wcen + fwd_xz * (rz * 0.96f) + right_xz * (side * rx * 0.14f) + Vec3{0, -band_h * 0.15f, 0};
      const Vec3 s_bot = s_top + fwd_xz * (rz * 0.12f) + right_xz * (side * rx * 0.24f) + Vec3{0, -0.095f * body_h, 0};
      const Vec3 w_dir = right_xz * (rx * 0.22f);
      const Vec3 thk = fwd_xz * (rz * 0.13f);
      emit_quad(*out, pb, pp, s_top - w_dir + thk, s_top + w_dir + thk, s_bot + w_dir * 0.85f + thk * 0.6f, s_bot - w_dir * 0.85f + thk * 0.6f, 3, 1, 0.08f, 0.08f, 0.92f, 0.92f, wcen);
      emit_quad(*out, pb, pp, s_top + w_dir, s_top - w_dir, s_bot - w_dir * 0.85f, s_bot + w_dir * 0.85f, 3, 1, 0.08f, 0.08f, 0.92f, 0.92f, wcen);
      emit_quad(*out, pb, pp, s_top + w_dir + thk, s_top + w_dir, s_bot + w_dir * 0.85f, s_bot + w_dir * 0.85f + thk * 0.6f, 3, 1, 0.08f, 0.08f, 0.35f, 0.92f, wcen);
      emit_quad(*out, pb, pp, s_top - w_dir, s_top - w_dir + thk, s_bot - w_dir * 0.85f + thk * 0.6f, s_bot - w_dir * 0.85f, 3, 1, 0.08f, 0.08f, 0.35f, 0.92f, wcen);
    }
    has_waist_wrap = true;
  }

  // 8c. Iconic Curved Black Long Fall Boot Heel Springs attached to Left & Right Foot bones (16 tris each).
  auto add_heel_spring = [&](int foot_b) {
    if (foot_b < 0 || static_cast<size_t>(foot_b) >= nb) return;
    const uint32_t fb = static_cast<uint32_t>(foot_b);
    const phys::BonePose& fp = rest_pose[fb];
    const BoneStats& fs = bstats[fb];
    const Vec3 fext = fs.bmax - fs.bmin;
    const Vec3 fcen{fs.center.x, fs.bmin.y, fs.center.z};
    // Align spring strictly behind the foot's own heel (opposite toe direction along the shoe's major horizontal axis).
    Vec3 heel_dir = fwd_xz * -1.0f;
    if (std::fabs(fext.x - fext.z) > 0.5f) {
      Vec3 major = (fext.x > fext.z) ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
      if (dot(major, fwd_xz) > 0.0f) major = major * -1.0f;
      heel_dir = major;
    }
    const Vec3 spring_right = normalize(cross(Vec3{0, 1, 0}, heel_dir * -1.0f));
    const float back_off = std::max(2.0f, 0.42f * std::max(fext.x, fext.z));
    const float bow = 0.048f * body_h;
    const float half_w = std::max(0.75f, 0.013f * body_h);
    const float thk = std::max(0.55f, 0.010f * body_h);

    const std::array<Vec3, 5> spine = {
        fcen + heel_dir * (back_off * 0.80f) + Vec3{0, 0.145f * body_h, 0},
        fcen + heel_dir * (back_off + bow * 0.72f) + Vec3{0, 0.110f * body_h, 0},
        fcen + heel_dir * (back_off + bow) + Vec3{0, 0.062f * body_h, 0},
        fcen + heel_dir * (back_off + bow * 0.65f) + Vec3{0, 0.024f * body_h, 0},
        fcen + heel_dir * (back_off * 0.45f) + Vec3{0, 0.006f * body_h, 0},
    };
    for (size_t s = 0; s + 1 < spine.size(); ++s) {
      const Vec3 a = spine[s], bb = spine[s + 1];
      const Vec3 lw = spring_right * half_w;
      const Vec3 dt = heel_dir * -thk;
      emit_quad(*out, fb, fp, a - lw, a + lw, bb + lw, bb - lw, 3, 2, 0.1f, 0.1f, 0.9f, 0.9f, fcen);
      if (s == 1 || s == 2) {
        emit_quad(*out, fb, fp, a + lw, a + lw + dt, bb + lw + dt, bb + lw, 3, 2, 0.1f, 0.1f, 0.9f, 0.9f, fcen);
        emit_quad(*out, fb, fp, a - lw + dt, a - lw, bb - lw, bb - lw + dt, 3, 2, 0.1f, 0.1f, 0.9f, 0.9f, fcen);
      }
    }
    ++heel_springs;
  };
  add_heel_spring(left_foot_bone);
  if (right_foot_bone != left_foot_bone) add_heel_spring(right_foot_bone);

  // Single opaque textured batch for the entire Chell model.
  ThpsBatch batch{};
  batch.first_index = 0;
  batch.index_count = static_cast<uint32_t>(out->indices.size());
  batch.texture = 0;
  batch.blend = THPS_BLEND_OPAQUE;
  batch.tiling = 0;
  out->batches.push_back(batch);

  if (stats) {
    stats->base_triangles = base_tris;
    stats->total_triangles = out->indices.size() / 3;
    stats->added_triangles = stats->total_triangles - tris_before_add;
    stats->classified_bones = 0;
    for (const BoneStats& bs : bstats)
      if (bs.count > 0 && bs.role != BoneRole::Unknown) ++stats->classified_bones;
    stats->has_ponytail = has_ponytail;
    stats->has_waist_wrap = has_waist_wrap;
    stats->heel_springs = heel_springs;
  }
  return !out->vertices.empty() && !out->indices.empty();
}

bool build_chell_character(const Character& ch, Renderer::CustomMesh* out, ChellBuildStats* stats) {
  if (!out || ch.bone_count() == 0) return false;
  const Scene& sc = ch.mesh();
  const auto verts = sc.vertices();
  const auto indices = sc.indices();
  if (verts.empty() || indices.size() < 3) return false;

  const size_t bones = ch.bone_count();
  std::vector<phys::BonePose> pose(bones);
  if (ch.frame_count() > 0) {
    const int16_t* bone_data = ch.frame_data(0);
    if (sc.stride() == 12) {
      for (size_t b = 0; b < bones; ++b) {
        for (int k = 0; k < 9; ++k) {
          pose[b].R.m[k / 3][k % 3] = bone_data[b * 12 + k];
          if (k < 3) pose[b].t[k] = bone_data[b * 12 + 9 + k];
        }
      }
    } else {
      phys::compose_pose(ch.bone_parents(), ch.bone_order(), bone_data, &pose);
    }
  } else {
    // Identity rest pose fallback if no animation frames are loaded yet.
    for (size_t b = 0; b < bones; ++b) {
      pose[b].R.m[0][0] = pose[b].R.m[1][1] = pose[b].R.m[2][2] = 4096;
    }
  }

  return build_chell_mesh_from_pose(verts, indices, ch.bone_parents(), pose, out, stats);
}

}  // namespace thps::portal
