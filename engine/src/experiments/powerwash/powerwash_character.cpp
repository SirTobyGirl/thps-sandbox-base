#include "experiments/powerwash/powerwash_character.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace thps::experiments::powerwash {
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

// Maps tile-local (u, v) in [0, 1] into atlas UV with a 2-texel gutter to prevent bleed.
void tile_uv(int tx, int ty, float u, float v, float out_uv[2]) {
  const float u0 = (static_cast<float>(tx * kTileSize) + 2.0f) / static_cast<float>(kAtlasSize);
  const float v0 = (static_cast<float>(ty * kTileSize) + 2.0f) / static_cast<float>(kAtlasSize);
  const float span = static_cast<float>(kTileSize - 4) / static_cast<float>(kAtlasSize);
  out_uv[0] = u0 + clamp01(u) * span;
  out_uv[1] = v0 + clamp01(v) * span;
}

// ---- Reference Palette (sampled from the PowerWash Cleaner reference) ----
constexpr RGB kSuitYellow{0.89f, 0.72f, 0.14f};
constexpr RGB kSuitHi{0.97f, 0.85f, 0.34f};
constexpr RGB kSuitShade{0.64f, 0.48f, 0.08f};
constexpr RGB kSuitSeam{0.46f, 0.34f, 0.06f};

constexpr RGB kLogoWhite{0.96f, 0.97f, 0.99f};
constexpr RGB kElectricBlue{0.10f, 0.56f, 0.96f};
constexpr RGB kElectricBlueHi{0.28f, 0.74f, 1.00f};
constexpr RGB kElectricBlueDark{0.06f, 0.34f, 0.68f};

constexpr RGB kVisorLight{0.76f, 0.91f, 0.98f};
constexpr RGB kVisorMid{0.44f, 0.74f, 0.94f};
constexpr RGB kVisorHi{0.94f, 0.98f, 1.00f};
constexpr RGB kMaskBlack{0.11f, 0.12f, 0.14f};
constexpr RGB kMaskDark{0.18f, 0.20f, 0.23f};
constexpr RGB kMaskRed{0.86f, 0.16f, 0.14f};

constexpr RGB kCuffDark{0.16f, 0.17f, 0.19f};
constexpr RGB kGloveWhite{0.90f, 0.92f, 0.94f};
constexpr RGB kGloveShade{0.72f, 0.76f, 0.80f};

constexpr RGB kBeltBlack{0.11f, 0.12f, 0.13f};
constexpr RGB kBuckleSteel{0.48f, 0.52f, 0.56f};

constexpr RGB kBootBlack{0.12f, 0.14f, 0.15f};
constexpr RGB kBootHi{0.24f, 0.27f, 0.29f};
constexpr RGB kBootCyan{0.08f, 0.66f, 0.98f};

constexpr RGB kGunDark{0.14f, 0.16f, 0.19f};
constexpr RGB kGunMid{0.26f, 0.29f, 0.34f};
constexpr RGB kLanceSteel{0.76f, 0.80f, 0.85f};
constexpr RGB kLanceShade{0.46f, 0.51f, 0.57f};
constexpr RGB kBrass{0.86f, 0.68f, 0.22f};

constexpr RGB kNozzleRed{0.90f, 0.15f, 0.13f};
constexpr RGB kNozzleRedHi{1.00f, 0.38f, 0.30f};
constexpr RGB kNozzleYellow{0.96f, 0.77f, 0.08f};
constexpr RGB kNozzleYellowHi{1.00f, 0.91f, 0.38f};
constexpr RGB kNozzleWhite{0.94f, 0.97f, 1.00f};

// Signed-distance helper for a crisp water drop + lightning bolt badge in local badge coords [-1, 1].
bool in_lightning_bolt(float bx, float by) {
  // Upper-right diagonal half of bolt: y in [-0.58, 0.04]
  if (by >= -0.58f && by <= 0.05f) {
    const float t = (by + 0.58f) / 0.63f;
    const float cx = lerp(0.10f, -0.18f, t);
    const float hw = lerp(0.05f, 0.22f, t);
    if (std::fabs(bx - cx) <= hw) return true;
  }
  // Lower-left diagonal half of bolt: y in [-0.06, 0.62]
  if (by >= -0.06f && by <= 0.62f) {
    const float t = (by + 0.06f) / 0.68f;
    const float cx = lerp(0.18f, -0.14f, t);
    const float hw = lerp(0.22f, 0.04f, t);
    if (std::fabs(bx - cx) <= hw) return true;
  }
  return false;
}

RGB paint_water_bolt_emblem(float bx, float by, RGB bg) {
  // White circular badge with electric-blue water drop silhouette + white lightning bolt inside.
  const float r = std::hypot(bx, by);
  if (r > 1.02f) return bg;
  if (r > 0.94f) return lerp(bg, kLogoWhite, 0.65f);

  // Teardrop / water-drop shape inside circle: pointed top at by = -0.82, rounded bottom at by = +0.18.
  bool in_drop = false;
  if (by >= 0.05f) {
    const float dr = std::hypot(bx / 0.72f, (by - 0.14f) / 0.68f);
    in_drop = (dr <= 1.0f);
  } else if (by >= -0.82f) {
    const float t = clamp01((by + 0.82f) / 0.87f);
    const float half_w = 0.72f * std::pow(t, 0.78f);
    in_drop = (std::fabs(bx) <= half_w);
  }

  if (!in_drop) return kLogoWhite;
  if (in_lightning_bolt(bx, by)) return kLogoWhite;
  const float sheen = clamp01(0.45f - bx * 0.35f - by * 0.25f);
  return lerp(kElectricBlue, kElectricBlueHi, sheen * 0.45f);
}

void paint_torso_tile(std::vector<uint8_t>& rgba, int tx, int ty, bool front) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 0.82f + 0.18f * std::cos(clamp01(dx * 2.0f) * kPi * 0.5f);
      const float fold = 0.5f + 0.5f * std::sin(v * 28.0f + u * 7.0f);
      const float vinyl = std::exp(-std::pow((u - 0.38f) * 4.5f, 2.0f)) * 0.16f;
      const float noise = (hash2(x, y) - 0.5f) * 0.025f;

      RGB c = mul(lerp(kSuitShade, lerp(kSuitYellow, kSuitHi, fold * 0.45f + vinyl), 0.42f + 0.58f * cyl), 1.0f + noise);

      // Subtle collar seam at top of jumpsuit.
      if (v < 0.09f) {
        c = lerp(c, kSuitShade, 0.35f);
        if (v > 0.07f && v < 0.09f) c = lerp(c, kSuitSeam, 0.5f);
      }

      // Bright electric-blue padded backpack shoulder straps + dark grey chest buckles.
      const float strap_cx = front ? (0.28f + 0.06f * clamp01(v / 0.55f)) : 0.30f;
      const float strap_w = front ? 0.062f : 0.072f;
      if (v < (front ? 0.64f : 0.52f) && std::fabs(dx - strap_cx) < strap_w) {
        const float edge = std::fabs(dx - strap_cx) / strap_w;
        c = lerp(kElectricBlueHi, kElectricBlue, edge);
        if (edge > 0.78f) c = kElectricBlueDark;
        // Dark strap buckle clip on front straps.
        if (front && v >= 0.30f && v <= 0.42f) {
          c = (v > 0.33f && v < 0.39f && edge < 0.55f) ? kBuckleSteel : kMaskBlack;
        }
        if (front && v > 0.54f) c = kMaskDark;
      }

      // Front center chest PowerWash circular badge (white circle + blue water drop + lightning bolt).
      if (front) {
        const float bx = (u - 0.50f) / 0.195f;
        const float by = (v - 0.36f) / 0.195f;
        if (bx * bx + by * by <= 1.05f) {
          c = paint_water_bolt_emblem(bx, by, c);
        }
      } else {
        // Subtle vertical back-seam crease.
        if (dx < 0.022f && v > 0.10f && v < 0.86f) c = lerp(c, kSuitSeam, 0.45f);
      }

      // Black utility belt band at very bottom of torso.
      if (v >= 0.86f) {
        c = (v < 0.89f || v > 0.97f) ? kMaskDark : kBeltBlack;
        if (front && dx < 0.09f && v >= 0.88f && v <= 0.98f) {
          c = (dx > 0.065f || v < 0.90f || v > 0.96f) ? kBuckleSteel : kMaskBlack;
        }
      }

      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_visor_face_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float noise = (hash2(x, y) - 0.5f) * 0.02f;

      // Yellow hazmat hood background framing the full-face visor.
      const float hood_cyl = 0.80f + 0.20f * std::cos(clamp01(dx * 2.0f) * kPi * 0.5f);
      RGB c = mul(lerp(kSuitShade, kSuitYellow, 0.40f + 0.60f * hood_cyl), 1.0f + noise);

      // Black temple strap clips on the sides.
      if (v >= 0.42f && v <= 0.54f && dx >= 0.34f) {
        c = kMaskBlack;
      }

      // Large oval full-face visor (black gasket frame + glossy frosted sky-blue shield).
      const float vx = (u - 0.50f) / 0.37f;
      const float vy = (v - 0.48f) / 0.41f;
      const float vr = std::hypot(vx, vy);
      if (vr <= 1.06f) {
        if (vr >= 0.86f) {
          c = kMaskBlack;
          // Small red top visor brand accent ("URBAN X" badge on upper rim).
          if (vy < -0.78f && std::fabs(vx) < 0.34f) c = kMaskRed;
        } else {
          // Frosted sky-blue curved visor with crisp diagonal specular sheen.
          const float grad = clamp01(0.55f + vy * 0.35f + vx * 0.15f);
          c = lerp(kVisorLight, kVisorMid, grad);
          const float diag = std::fabs((u - 0.44f) * 0.85f + (v - 0.38f) * 0.52f);
          if (diag < 0.09f && v < 0.66f) {
            c = lerp(c, kVisorHi, clamp01(1.0f - diag / 0.09f) * 0.85f);
          }
          // Subtle inner rim shadow.
          if (vr > 0.76f) c = lerp(c, kElectricBlueDark, (vr - 0.76f) / 0.10f * 0.45f);
        }
      }

      // Prominent black respirator mouthpiece at bottom center ringed by bright red collar!
      const float rx = (u - 0.50f) / 0.18f;
      const float ry = (v - 0.76f) / 0.17f;
      const float rr = std::hypot(rx, ry);
      if (rr <= 1.05f) {
        if (rr >= 0.72f) {
          c = kMaskRed;  // bright red circular respirator gasket
        } else {
          // Ribbed jet-black respirator grill.
          const bool rib = ((y % 3) == 0) && std::fabs(rx) < 0.55f;
          c = rib ? kMaskDark : kMaskBlack;
        }
      }

      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_hood_back_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 0.78f + 0.22f * std::sin(u * kPi);
      const float fold = 0.5f + 0.5f * std::sin(v * 26.0f + dx * 12.0f);
      const float n = (hash2(x, y) - 0.5f) * 0.025f;
      RGB c = mul(lerp(kSuitShade, lerp(kSuitYellow, kSuitHi, fold * 0.35f), 0.35f + 0.65f * cyl), 1.0f + n);
      if (dx < 0.025f) c = lerp(c, kSuitSeam, 0.45f);  // center hood seam
      if (v >= 0.44f && v <= 0.52f) c = lerp(kMaskBlack, kMaskDark, 0.35f);  // black visor retention strap around hood
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_arm_glove_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float cyl = 0.78f + 0.22f * std::sin(u * kPi);
      const float fold = 0.5f + 0.5f * std::sin(v * 34.0f + u * 6.0f);
      const float n = (hash2(x, y) - 0.5f) * 0.025f;
      RGB c;
      if (v < 0.58f) {
        // Golden yellow waterproof hazmat sleeve.
        c = mul(lerp(kSuitShade, lerp(kSuitYellow, kSuitHi, fold * 0.4f), 0.40f + 0.60f * cyl), 1.0f + n);
      } else if (v < 0.76f) {
        // Dark charcoal/black fitted wrist cuff band.
        c = mul(lerp(kMaskBlack, kCuffDark, 0.45f + 0.55f * cyl), 1.0f + n * 0.5f);
        if (v < 0.60f || v > 0.74f) c = kMaskBlack;
      } else {
        // Crisp white rubber glove covering the hand & fingers.
        const float finger = 0.5f + 0.5f * std::sin(u * 26.0f);
        c = mul(lerp(kGloveShade, kGloveWhite, 0.48f + 0.42f * cyl + 0.10f * finger), 1.0f + n * 0.4f);
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_belt_waist_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 0.80f + 0.20f * std::sin(u * kPi);
      const float fold = 0.5f + 0.5f * std::sin(v * 30.0f + u * 9.0f);
      RGB c = lerp(kSuitShade, lerp(kSuitYellow, kSuitHi, fold * 0.35f), 0.40f + 0.60f * cyl);
      if (v >= 0.22f && v <= 0.48f) {
        // Heavy black utility belt + rectangular dark metallic buckle.
        c = (v < 0.25f || v > 0.45f) ? kMaskDark : kBeltBlack;
        if (dx < 0.10f) {
          c = (dx > 0.07f || v < 0.26f || v > 0.44f || std::fabs(dx) < 0.018f) ? kBuckleSteel : kBeltBlack;
        }
      } else if (v > 0.48f && v < 0.76f && u > 0.54f && u < 0.64f) {
        // Short hanging black belt strap tail.
        c = kBeltBlack;
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_backpack_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float dx = std::fabs(u - 0.5f);
      const float cyl = 0.78f + 0.22f * std::sin(u * kPi);
      RGB c;
      if (v < 0.36f || dx > 0.34f) {
        // Bright electric-blue outer shell & top tank frame.
        const bool rib = ((y % 6) < 2) && dx > 0.36f;
        c = rib ? kElectricBlueDark : lerp(kElectricBlueDark, lerp(kElectricBlue, kElectricBlueHi, 0.35f), 0.45f + 0.55f * cyl);
      } else {
        // Dark charcoal central pressure housing with vents.
        const bool vent = (v > 0.46f && v < 0.80f && dx < 0.24f && ((y % 5) == 0));
        c = vent ? kMaskBlack : mul(kGunMid, 0.80f + 0.25f * cyl);
      }
      if (v > 0.88f) c = kMaskBlack;
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_hip_tablet_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const bool border = (u < 0.11f || u > 0.89f || v < 0.08f || v > 0.92f);
      RGB c = border ? kElectricBlue : kGunDark;
      // Three crisp light-grey status bars matching the reference hip tablet.
      if (u > 0.22f && u < 0.78f) {
        if ((v > 0.20f && v < 0.28f) || (v > 0.36f && v < 0.44f) || (v > 0.52f && v < 0.60f)) {
          c = kGloveWhite;
        }
      }
      // Subtle "PW" monogram bars near bottom of tablet.
      if (v > 0.70f && v < 0.84f && u > 0.24f && u < 0.76f) {
        const bool p_bar = (u > 0.25f && u < 0.31f) || (u > 0.25f && u < 0.44f && (v < 0.74f || (v > 0.77f && v < 0.80f))) || (u > 0.40f && u < 0.45f && v < 0.80f);
        const bool w_bar = (u > 0.52f && u < 0.57f) || (u > 0.61f && u < 0.65f && v > 0.75f) || (u > 0.70f && u < 0.75f) || (u > 0.52f && u < 0.75f && v > 0.81f);
        if (p_bar || w_bar) c = kBuckleSteel;
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_leg_boot_tile(std::vector<uint8_t>& rgba, int tx, int ty, bool front) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float cyl = 0.76f + 0.24f * std::sin(u * kPi);
      const float fold = 0.5f + 0.5f * std::sin(v * 38.0f + u * 8.0f);
      const float n = (hash2(x, y) - 0.5f) * 0.025f;
      RGB c;
      if (v < 0.54f) {
        // Golden yellow baggy waterproof suit trousers.
        c = mul(lerp(kSuitShade, lerp(kSuitYellow, kSuitHi, fold * 0.42f), 0.38f + 0.62f * cyl), 1.0f + n);
        if (front && v > 0.36f && v < 0.48f) c = lerp(c, kSuitHi, 0.14f);
        if (!front && v > 0.39f && v < 0.46f) c = lerp(c, kSuitShade, 0.28f);
        if (v > 0.49f) c = lerp(c, kSuitShade, 0.35f);  // cinched pant hem above boot
      } else if (v < 0.60f) {
        // Bright cyan / electric-blue rubber boot top collar trim!
        c = lerp(kElectricBlueDark, kBootCyan, 0.45f + 0.55f * cyl);
      } else {
        // Tall dark charcoal/black rubber boot shaft with subtle vertical sheen.
        const float sheen = std::exp(-std::pow((u - 0.45f) * 5.0f, 2.0f));
        c = lerp(kBootBlack, kBootHi, clamp01(0.35f * cyl + 0.55f * sheen));
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_boot_foot_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float cyl = 0.78f + 0.22f * std::sin(u * kPi);
      RGB c;
      if (v < 0.75f) {
        const float sheen = std::exp(-std::pow((u - 0.44f) * 5.2f, 2.0f));
        c = lerp(kBootBlack, kBootHi, clamp01(0.35f * cyl + 0.55f * sheen));
      } else if (v < 0.85f) {
        // Crisp cyan / electric-blue sole accent stripe matching the reference boots!
        c = lerp(kElectricBlueDark, kBootCyan, 0.55f + 0.45f * cyl);
      } else {
        c = kMaskBlack;
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_washer_gun_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  // Tile (0, 3): Power washer gun body & metallic lance.
  // v in [0.00, 0.46]: dark gunmetal body + bright electric-blue housing panels + yellow trigger accent
  // v in [0.46, 0.82]: brushed steel lance barrel
  // v in [0.82, 1.00]: warm brass quick-connect coupling collar
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float cyl = 0.75f + 0.25f * std::sin(u * kPi);
      RGB c;
      if (v < 0.46f) {
        c = lerp(kGunDark, kGunMid, 0.45f * cyl);
        // Electric-blue side motor shell panel.
        if (v > 0.12f && v < 0.36f && u > 0.16f && u < 0.84f) {
          c = lerp(kElectricBlueDark, kElectricBlueHi, 0.45f + 0.45f * cyl);
        }
        // Bright safety-yellow trigger guard / accent stripe.
        if (v > 0.37f && v < 0.44f && u > 0.25f && u < 0.75f) {
          c = kNozzleYellow;
        }
      } else if (v < 0.82f) {
        // Brushed metallic steel lance barrel with specular highlight.
        const float spec = std::exp(-std::pow((u - 0.38f) * 6.0f, 2.0f));
        c = lerp(kLanceShade, kLanceSteel, clamp01(0.45f * cyl + 0.55f * spec));
        if ((y % 8) == 0) c = mul(c, 0.92f);
      } else {
        // Brass quick-connect coupling collar.
        const float spec = std::exp(-std::pow((u - 0.40f) * 5.0f, 2.0f));
        c = lerp(mul(kBrass, 0.72f), kSuitHi, clamp01(0.45f * cyl + 0.45f * spec));
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_nozzle_strip_tile(std::vector<uint8_t>& rgba, int tx, int ty) {
  // Tile (1, 3): 3 vertical color-coded nozzle zones:
  // u in [0.00, 0.333): NARROW   (0-deg Red high-pressure pinpoint turbo nozzle)
  // u in [0.333, 0.667): STANDARD (15-deg Yellow flat-fan nozzle)
  // u in [0.667, 1.000]: WIDE     (40-deg White & Cyan wide duckbill spreader nozzle)
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      RGB c;
      if (u < 0.3333f) {
        const float lu = u / 0.3333f;
        const float spec = std::exp(-std::pow((lu - 0.40f) * 4.5f, 2.0f));
        if (v < 0.20f) c = lerp(mul(kBrass, 0.75f), kSuitHi, 0.45f + 0.35f * spec);
        else if (v > 0.86f) c = kGunMid;
        else c = lerp(kNozzleRed, kNozzleRedHi, 0.35f + 0.45f * spec);
      } else if (u < 0.6667f) {
        const float lu = (u - 0.3333f) / 0.3333f;
        const float spec = std::exp(-std::pow((lu - 0.42f) * 4.5f, 2.0f));
        if (v < 0.20f) c = lerp(mul(kBrass, 0.75f), kSuitHi, 0.45f + 0.35f * spec);
        else if (v > 0.80f) c = kMaskBlack;  // crisp dark horizontal fan slit lip
        else c = lerp(kNozzleYellow, kNozzleYellowHi, 0.30f + 0.45f * spec);
      } else {
        const float lu = (u - 0.6667f) / 0.3333f;
        const float spec = std::exp(-std::pow((lu - 0.45f) * 4.5f, 2.0f));
        if (v < 0.18f) c = lerp(kLanceShade, kLanceSteel, 0.55f + 0.35f * spec);
        else if (v > 0.82f) c = kMaskBlack;  // wide fan spray slot
        else if (v >= 0.44f && v <= 0.60f) c = lerp(kElectricBlue, kBootCyan, 0.55f + 0.35f * spec);
        else c = lerp(kGloveShade, kNozzleWhite, 0.65f + 0.30f * spec);
      }
      put_tile_pixel(rgba, tx, ty, x, y, c);
    }
  }
}

void paint_board_tiles(std::vector<uint8_t>& rgba) {
  // Tile (2, 3): Top grip tape with safety-yellow & electric-blue powerwash stripes.
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      const float g = 0.10f + 0.05f * hash2(x, y);
      RGB c{g, g, g + 0.01f};
      if (v > 0.12f && v < 0.19f && u > 0.14f && u < 0.86f) c = kSuitYellow;
      if (v > 0.81f && v < 0.88f && u > 0.14f && u < 0.86f) c = kElectricBlue;
      put_tile_pixel(rgba, 2, 3, x, y, c);
    }
  }
  // Tile (3, 3): Bottom PowerWash yellow-and-blue deck with central water-drop bolt emblem!
  for (int y = 0; y < kTileSize; ++y) {
    const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kTileSize);
    for (int x = 0; x < kTileSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kTileSize);
      RGB c = lerp(kSuitYellow, kSuitHi, 0.25f * std::sin(v * kPi));
      if (u < 0.12f || u > 0.88f) c = kElectricBlue;
      const float bx = (u - 0.50f) / 0.32f;
      const float by = (v - 0.50f) / 0.24f;
      if (bx * bx + by * by <= 1.05f) c = paint_water_bolt_emblem(bx, by, c);
      put_tile_pixel(rgba, 3, 3, x, y, c);
    }
  }
}

// ---- Skeleton & Geometry Helpers ----

Vec3 safe_norm(Vec3 v, Vec3 fallback) {
  const float len2 = dot(v, v);
  if (len2 < 1e-8f) return fallback;
  return v * (1.0f / std::sqrt(len2));
}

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

Vec3 bone_local_to_world(const float p_local[3],
                         const phys::BonePose& bp,
                         Vec3 skater_pos,
                         const float* body_mat,
                         float yaw,
                         float scale,
                         float flip) {
  float w[3];
  for (int r = 0; r < 3; ++r) {
    w[r] = (bp.R.m[r][0] * p_local[0] + bp.R.m[r][1] * p_local[1] + bp.R.m[r][2] * p_local[2]) / 4096.0f + bp.t[r] / 16.0f;
  }
  if (flip != 0.0f) {
    const float cf = std::cos(flip), sf = std::sin(flip);
    const float dy = w[1] + 40.0f, dz = w[2];
    w[1] = -40.0f + dy * cf - dz * sf;
    w[2] = dy * sf + dz * cf;
  }
  const float x = w[0] * scale, y = -w[1] * scale, z = w[2] * scale;
  if (body_mat != nullptr) {
    return {
        skater_pos.x + body_mat[0] * x + body_mat[1] * y + body_mat[2] * z,
        skater_pos.y + body_mat[3] * x + body_mat[4] * y + body_mat[5] * z,
        skater_pos.z + body_mat[6] * x + body_mat[7] * y + body_mat[8] * z,
    };
  }
  const float cy = std::cos(yaw), sy = std::sin(yaw);
  return {
      skater_pos.x + cy * x + sy * z,
      skater_pos.y + y,
      skater_pos.z - sy * x + cy * z,
  };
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
  static const Vec3 kLight = safe_norm(Vec3{0.42f, 0.78f, 0.46f}, {0.0f, 1.0f, 0.0f});
  const float ndl = std::max(0.0f, dot(outward_n, kLight));
  const float lit = 0.76f + 0.32f * ndl;
  return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(lit * 128.0f)), 90, 144));
}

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

// Emits a closed 6-face tapered oriented frustum / box from `p0` to `p1` with local right `rx`, up `ry`.
void emit_frustum(Renderer::CustomMesh& out,
                  uint32_t bone,
                  const phys::BonePose& pose,
                  Vec3 p0, float hw0, float hh0,
                  Vec3 p1, float hw1, float hh1,
                  Vec3 rx, Vec3 ry,
                  int tx, int ty,
                  float u0, float v0, float u1, float v1,
                  bool cap0 = true, bool cap1 = true,
                  float* out_max_lat = nullptr,
                  Vec3 lat_origin = {0, 0, 0},
                  bool full_cap1_uv = false) {
  const Vec3 c = (p0 + p1) * 0.5f;
  const std::array<Vec3, 4> r0 = {
      p0 - rx * hw0 - ry * hh0,
      p0 + rx * hw0 - ry * hh0,
      p0 + rx * hw0 + ry * hh0,
      p0 - rx * hw0 + ry * hh0,
  };
  const std::array<Vec3, 4> r1 = {
      p1 - rx * hw1 - ry * hh1,
      p1 + rx * hw1 - ry * hh1,
      p1 + rx * hw1 + ry * hh1,
      p1 - rx * hw1 + ry * hh1,
  };
  if (out_max_lat != nullptr) {
    for (const Vec3& q : r0) *out_max_lat = std::max(*out_max_lat, std::fabs(dot(q - lat_origin, rx)));
    for (const Vec3& q : r1) *out_max_lat = std::max(*out_max_lat, std::fabs(dot(q - lat_origin, rx)));
  }
  for (int i = 0; i < 4; ++i) {
    const int j = (i + 1) & 3;
    emit_quad(out, bone, pose, r0[i], r0[j], r1[j], r1[i], tx, ty, u0, v0, u1, v1, c);
  }
  if (cap0) emit_quad(out, bone, pose, r0[3], r0[2], r0[1], r0[0], tx, ty, u0, v0, u1, lerp(v0, v1, 0.25f), c);
  if (cap1) {
    if (full_cap1_uv) {
      // Upright panel projection: top (+ry: r1[3], r1[2]) maps to v0, bottom (-ry: r1[0], r1[1]) maps to v1.
      emit_quad(out, bone, pose, r1[3], r1[2], r1[1], r1[0], tx, ty, u0, v0, u1, v1, c);
    } else {
      emit_quad(out, bone, pose, r1[0], r1[1], r1[2], r1[3], tx, ty, u0, lerp(v0, v1, 0.78f), u1, v1, c);
    }
  }
}

}  // namespace

Renderer::CustomTexture build_powerwash_texture_atlas() {
  Renderer::CustomTexture tex;
  tex.width = kAtlasSize;
  tex.height = kAtlasSize;
  tex.rgba.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4, 255);

  for (size_t i = 0; i < tex.rgba.size(); i += 4) {
    tex.rgba[i + 0] = 128;
    tex.rgba[i + 1] = 128;
    tex.rgba[i + 2] = 128;
    tex.rgba[i + 3] = 255;
  }

  // Row 0: Suit torso front/back, Visor + respirator front, Yellow hood back
  paint_torso_tile(tex.rgba, 0, 0, true);
  paint_torso_tile(tex.rgba, 1, 0, false);
  paint_visor_face_tile(tex.rgba, 2, 0);
  paint_hood_back_tile(tex.rgba, 3, 0);

  // Row 1: Sleeve+cuff+glove, Belt/waist, Backpack tank, Hip PW tablet
  paint_arm_glove_tile(tex.rgba, 0, 1);
  paint_belt_waist_tile(tex.rgba, 1, 1);
  paint_backpack_tile(tex.rgba, 2, 1);
  paint_hip_tablet_tile(tex.rgba, 3, 1);

  // Row 2: Suit trousers + tall black rubber boots (front/back), Boot foot + cyan trim, spare/gun
  paint_leg_boot_tile(tex.rgba, 0, 2, true);
  paint_leg_boot_tile(tex.rgba, 1, 2, false);
  paint_boot_foot_tile(tex.rgba, 2, 2);
  paint_backpack_tile(tex.rgba, 3, 2);

  // Row 3: Power washer gun/lance, 3 color-coded nozzle zones, PowerWash skateboard grip + deck
  paint_washer_gun_tile(tex.rgba, 0, 3);
  paint_nozzle_strip_tile(tex.rgba, 1, 3);
  paint_board_tiles(tex.rgba);
  return tex;
}

bool build_powerwash_mesh_from_pose(std::span<const ThpsVertex> src_verts,
                                    std::span<const uint32_t> src_indices,
                                    const std::vector<uint16_t>& parents,
                                    const std::vector<phys::BonePose>& rest_pose,
                                    NozzleKind nozzle,
                                    Renderer::CustomMesh* out,
                                    NozzleMount* out_mount,
                                    CleanerBuildStats* stats) {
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

  // 1. Identify skateboard bones.
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0) continue;
    const Vec3 ext = bstats[b].bmax - bstats[b].bmin;
    const float hspan = std::max(ext.x, ext.z);
    if (bstats[b].center.y < all_min.y + 0.16f * all_h && (hspan > 2.2f * std::max(0.5f, ext.y) || hspan > 0.34f * all_h)) {
      bstats[b].role = BoneRole::Board;
    }
  }

  // 2. Human body bounds & spine center.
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

  // 4. Anatomical lateral & forward axes.
  Vec3 lat_axis{1, 0, 0};
  {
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
      lat_axis = safe_norm(Vec3{std::cos(ang), 0.0f, std::sin(ang)}, {1.0f, 0.0f, 0.0f});
    }
  }
  Vec3 fwd_xz = safe_norm(Vec3{-lat_axis.z, 0.0f, lat_axis.x}, {0.0f, 0.0f, 1.0f});
  {
    // Orient fwd_xz toward the side where toes (feet relative to lower legs) and reaching arms/hands
    // (relative to central spine) project forward.
    Vec3 spine_c = body_center;
    Vec3 shin_sum{0, 0, 0};
    size_t shin_cnt = 0;
    {
      Vec3 sc{0, 0, 0};
      size_t sn = 0;
      for (size_t b = 0; b < nb; ++b) {
        if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board) continue;
        const float t = norm_y(bstats[b].center.y);
        const Vec3 d = bstats[b].center - body_center;
        const float lat_d = std::fabs(dot(Vec3{d.x, 0, d.z}, lat_axis));
        if (t >= 0.42f && t <= 0.86f && lat_d < 0.11f * body_h) {
          sc = sc + bstats[b].center * static_cast<float>(bstats[b].count);
          sn += bstats[b].count;
        }
        if (t >= 0.14f && t < 0.36f) {
          shin_sum = shin_sum + bstats[b].center;
          ++shin_cnt;
        }
      }
      if (sn > 0) spine_c = sc * (1.0f / static_cast<float>(sn));
    }
    const Vec3 shin_ref = shin_cnt > 0 ? shin_sum * (1.0f / static_cast<float>(shin_cnt)) : spine_c;
    float reach = 0.0f;
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board) continue;
      const float t = norm_y(bstats[b].center.y);
      if (t < 0.14f) {
        const Vec3 d = bstats[b].center - shin_ref;
        reach += dot(Vec3{d.x, 0, d.z}, fwd_xz) * 1.5f;
      } else if (t >= 0.38f && t <= 0.72f) {
        const Vec3 d = bstats[b].center - spine_c;
        const float lat_d = std::fabs(dot(Vec3{d.x, 0, d.z}, lat_axis));
        if (lat_d >= 0.11f * body_h) {
          reach += dot(Vec3{d.x, 0, d.z}, fwd_xz);
        }
      }
    }
    if (reach < -1e-3f) fwd_xz = fwd_xz * -1.0f;
    if (std::fabs(reach) <= 1e-3f && fwd_xz.z < 0.0f) fwd_xz = fwd_xz * -1.0f;
  }
  const Vec3 right_xz = safe_norm(cross(Vec3{0, 1, 0}, fwd_xz), {1.0f, 0.0f, 0.0f});

  // 5. Classify remaining bones.
  int pelvis_bone = -1;
  float best_pelvis_score = 1e9f;
  int torso_bone = -1;
  float best_torso_score = 1e9f;

  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].count == 0 || bstats[b].role != BoneRole::Unknown) continue;
    const float t = norm_y(bstats[b].center.y);
    const Vec3 d = bstats[b].center - body_center;
    const float abs_lat = std::fabs(dot(Vec3{d.x, 0, d.z}, right_xz));
    if (t >= 0.42f && t <= 0.62f && abs_lat < 0.12f * body_h) {
      const float score = std::fabs(t - 0.50f) + abs_lat / body_h;
      if (score < best_pelvis_score) {
        best_pelvis_score = score;
        pelvis_bone = static_cast<int>(b);
      }
    }
  }
  if (pelvis_bone >= 0) bstats[static_cast<size_t>(pelvis_bone)].role = BoneRole::Pelvis;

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
      const float ts = std::fabs(t - 0.70f) + abs_lat / body_h;
      if (ts < best_torso_score) { best_torso_score = ts; torso_bone = static_cast<int>(b); }
    } else if (t >= 0.46f && (abs_lat >= 0.11f * body_h || horiz_dist >= 0.14f * body_h)) {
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
      bool from_arm = false;
      if (parents.size() == nb) {
        for (int ab : left_arm_bones) {
          if (is_descendant(static_cast<int>(b), ab, parents)) {
            bstats[b].role = BoneRole::LeftArm;
            left_arm_bones.push_back(static_cast<int>(b));
            from_arm = true;
            break;
          }
        }
        for (int ab : right_arm_bones) {
          if (!from_arm && is_descendant(static_cast<int>(b), ab, parents)) {
            bstats[b].role = BoneRole::RightArm;
            right_arm_bones.push_back(static_cast<int>(b));
            from_arm = true;
            break;
          }
        }
      }
      if (!from_arm) {
        if (t < 0.14f) {
          bstats[b].role = (lat >= 0.0f) ? BoneRole::RightFoot : BoneRole::LeftFoot;
        } else {
          bstats[b].role = (lat >= 0.0f) ? BoneRole::RightLeg : BoneRole::LeftLeg;
        }
      }
    } else {
      bstats[b].role = BoneRole::Torso;
      const float ts = std::fabs(t - 0.70f) + abs_lat / body_h;
      if (ts < best_torso_score) { best_torso_score = ts; torso_bone = static_cast<int>(b); }
    }
  }

  // Second pass: catch any lower arm/hand descendants that appeared earlier in bone index order than their upper-arm parent.
  if (parents.size() == nb) {
    bool changed = true;
    while (changed) {
      changed = false;
      for (size_t b = 0; b < nb; ++b) {
        if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board ||
            bstats[b].role == BoneRole::LeftArm || bstats[b].role == BoneRole::RightArm) continue;
        for (int ab : right_arm_bones) {
          if (static_cast<int>(b) != ab && is_descendant(static_cast<int>(b), ab, parents)) {
            bstats[b].role = BoneRole::RightArm;
            right_arm_bones.push_back(static_cast<int>(b));
            changed = true;
            break;
          }
        }
        if (changed) break;
        for (int ab : left_arm_bones) {
          if (static_cast<int>(b) != ab && is_descendant(static_cast<int>(b), ab, parents)) {
            bstats[b].role = BoneRole::LeftArm;
            left_arm_bones.push_back(static_cast<int>(b));
            changed = true;
            break;
          }
        }
        if (changed) break;
      }
    }
  }

  if (pelvis_bone < 0) {
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board || bstats[b].role == BoneRole::Head) continue;
      const float score = std::fabs(norm_y(bstats[b].center.y) - 0.50f);
      if (score < best_pelvis_score) { best_pelvis_score = score; pelvis_bone = static_cast<int>(b); }
    }
  }
  if (torso_bone < 0) {
    for (size_t b = 0; b < nb; ++b) {
      if (bstats[b].count == 0 || bstats[b].role == BoneRole::Board || bstats[b].role == BoneRole::Head) continue;
      const float score = std::fabs(norm_y(bstats[b].center.y) - 0.70f);
      if (score < best_torso_score) { best_torso_score = score; torso_bone = static_cast<int>(b); }
    }
  }

  // Leg & arm span metrics.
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

  // 6. Subtle seam-safe hazmat suit silhouette modifications on Tony Hawk's model:
  // slightly fuller waterproof jumpsuit torso & thighs, sleeker rubber boot calves, softly rounded hooded head.
  const Vec3 head_center = (head_bone >= 0) ? bstats[static_cast<size_t>(head_bone)].center
                                            : Vec3{body_center.x, body_ymin + 0.91f * body_h, body_center.z};
  const float head_h = (head_bone >= 0)
                           ? std::max(4.0f, bstats[static_cast<size_t>(head_bone)].bmax.y - bstats[static_cast<size_t>(head_bone)].bmin.y)
                           : 0.14f * body_h;
  const float head_half_w = std::max(3.0f, head_h * 0.48f);

  auto sculpt_point = [&](Vec3 p, BoneRole role) -> Vec3 {
    if (role == BoneRole::Board) return p;
    const float t = norm_y(p.y);
    if (role == BoneRole::Head) {
      // Gentle hazmat hood puff around the head.
      const Vec3 hd = p - head_center;
      return head_center + Vec3{hd.x * 1.06f, hd.y * 1.04f, hd.z * 1.06f};
    }
    if (role == BoneRole::Torso || role == BoneRole::Pelvis) {
      // Slightly looser waterproof suit torso, subtly cinched at the utility belt (t ~ 0.54).
      const float belt_pinch = std::exp(-std::pow((t - 0.53f) / 0.055f, 2.0f));
      const float suit_puff = std::exp(-std::pow((t - 0.70f) / 0.13f, 2.0f));
      const float s = 1.0f + 0.06f * suit_puff - 0.04f * belt_pinch;
      const Vec3 d = p - body_center;
      return {body_center.x + d.x * s, p.y, body_center.z + d.z * s};
    }
    if (role == BoneRole::LeftLeg || role == BoneRole::RightLeg) {
      // Slightly bloused waterproof suit thighs/knees (t ~ 0.34), sleeker rubber boot shaft below (t ~ 0.18).
      const Vec3 axis = (role == BoneRole::RightLeg) ? right_leg_c : left_leg_c;
      const float thigh_blouse = std::exp(-std::pow((t - 0.33f) / 0.10f, 2.0f));
      const float boot_taper = std::exp(-std::pow((t - 0.17f) / 0.09f, 2.0f));
      const float s = 1.0f + 0.06f * thigh_blouse - 0.08f * boot_taper;
      return {axis.x + (p.x - axis.x) * s, p.y, axis.z + (p.z - axis.z) * s};
    }
    return p;
  };

  // 7. Rebuild base character triangles with sculpted hazmat suit silhouette & crisp atlas UVs.
  out->vertices.clear();
  out->indices.clear();
  out->batches.clear();
  out->textures.clear();
  out->textures.push_back(build_powerwash_texture_atlas());

  const size_t base_tris = src_indices.size() / 3;
  out->vertices.reserve(src_indices.size() + 420);
  out->indices.reserve(src_indices.size() + 420);

  const float torso_half_w = std::max(4.0f, 0.155f * body_h);
  const float leg_half_w = std::max(2.5f, 0.068f * body_h);

  Vec3 board_min{1e9f, 1e9f, 1e9f}, board_max{-1e9f, -1e9f, -1e9f};
  bool has_board = false;
  for (size_t b = 0; b < nb; ++b) {
    if (bstats[b].role != BoneRole::Board) continue;
    has_board = true;
    board_min.x = std::min(board_min.x, bstats[b].bmin.x); board_min.y = std::min(board_min.y, bstats[b].bmin.y); board_min.z = std::min(board_min.z, bstats[b].bmin.z);
    board_max.x = std::max(board_max.x, bstats[b].bmax.x); board_max.y = std::max(board_max.y, bstats[b].bmax.y); board_max.z = std::max(board_max.z, bstats[b].bmax.z);
  }
  const Vec3 board_ext = has_board ? (board_max - board_min) : Vec3{1.0f, 1.0f, 1.0f};
  const bool board_along_z = has_board && (board_ext.z >= board_ext.x);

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

    BoneRole tri_role = r[0];
    if (r[1] == r[2]) tri_role = r[1];
    const Vec3 cen = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
    const float cen_t = norm_y(cen.y);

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
        tile_uv(fn.y > 0.25f ? 2 : 3, 3, u, vv, v.uv);
      } else if (tri_role == BoneRole::Head) {
        const Vec3 hd = p[k] - head_center;
        const float hu = 0.5f + dot(Vec3{hd.x, 0, hd.z}, right_xz) / (2.0f * head_half_w);
        const float hv = clamp01(0.5f - hd.y / std::max(1.0f, head_h));
        if (dot(fn, fwd_xz) > 0.18f) {
          tile_uv(2, 0, hu, hv, v.uv);  // Full-face sky-blue visor + red-ringed respirator
        } else {
          tile_uv(3, 0, hu, hv, v.uv);  // Yellow hazmat hood
        }
      } else if (tri_role == BoneRole::LeftArm || tri_role == BoneRole::RightArm) {
        const bool is_right = (tri_role == BoneRole::RightArm);
        const Vec3 root = is_right ? rarm_root : larm_root;
        const float alen = is_right ? rarm_len : larm_len;
        const Vec3 ad = p[k] - root;
        const float s = clamp01(std::sqrt(dot(ad, ad)) / alen);
        const float au = 0.5f + 0.42f * clamp01(dot(Vec3{ad.x, 0, ad.z}, fwd_xz) / std::max(1.0f, 0.08f * body_h));
        tile_uv(0, 1, au, s, v.uv);  // Yellow sleeve -> black cuff -> white rubber glove
      } else if (tri_role == BoneRole::LeftFoot || tri_role == BoneRole::RightFoot || cen_t < 0.105f) {
        const Vec3 leg_c = (tri_role == BoneRole::RightFoot || lat >= 0.0f) ? right_leg_c : left_leg_c;
        const float fu = 0.5f + dot(Vec3{p[k].x - leg_c.x, 0, p[k].z - leg_c.z}, right_xz) / (2.2f * leg_half_w);
        const float fv = clamp01(1.0f - vt / 0.13f);
        tile_uv(2, 2, fu, fv, v.uv);  // Black rubber boot foot + cyan sole stripe
      } else if (tri_role == BoneRole::LeftLeg || tri_role == BoneRole::RightLeg || cen_t < 0.46f) {
        const Vec3 leg_c = (tri_role == BoneRole::RightLeg || lat >= 0.0f) ? right_leg_c : left_leg_c;
        const float lu = 0.5f + dot(Vec3{p[k].x - leg_c.x, 0, p[k].z - leg_c.z}, right_xz) / (2.2f * leg_half_w);
        const float lv = clamp01((0.49f - vt) / 0.38f);
        tile_uv(is_front ? 0 : 1, 2, lu, lv, v.uv);  // Yellow trousers -> cyan collar -> tall black rubber boot
      } else if (tri_role == BoneRole::Pelvis && cen_t < 0.56f) {
        const float wu = 0.5f + lat / (2.1f * torso_half_w);
        const float wv = clamp01((0.57f - vt) / 0.14f);
        tile_uv(1, 1, wu, wv, v.uv);  // Black utility belt & buckle over yellow suit
      } else {
        const float tu = 0.5f + lat / (2.0f * torso_half_w);
        const float tv = clamp01((0.84f - vt) / 0.34f);
        tile_uv(is_front ? 0 : 1, 0, tu, tv, v.uv);  // Yellow suit torso + blue chest emblem + backpack straps
      }

      out->vertices.push_back(v);
      out->indices.push_back(out_base + static_cast<uint32_t>(k));
    }
  }

  // 8. Low-poly PS1-density PowerWash Cleaner attachments.
  const size_t tris_before_add = out->indices.size() / 3;
  bool has_respirator = false;
  bool has_backpack = false;
  bool has_hip_tablet = false;
  bool has_washer_wand = false;
  size_t nozzle_tris = 0;
  float nozzle_span_width = 0.0f;
  float nozzle_tip_reach = 0.0f;
  uint32_t chosen_hand_bone = 0;

  // 8a. 3D Respirator Mouthpiece + Red Collar on Head bone.
  if (head_bone >= 0) {
    const uint32_t hb = static_cast<uint32_t>(head_bone);
    const phys::BonePose& hp = rest_pose[hb];
    const BoneStats& hs = bstats[hb];
    const float hr = std::max(3.2f, head_h * 0.46f);
    const float front_d = std::max(hr * 0.85f, 0.52f * (std::fabs(fwd_xz.x) * (hs.bmax.x - hs.bmin.x) + std::fabs(fwd_xz.z) * (hs.bmax.z - hs.bmin.z)));
    const Vec3 resp_base = head_center + fwd_xz * (front_d * 0.90f) + Vec3{0.0f, -head_h * 0.22f, 0.0f};
    const Vec3 resp_mid = resp_base + fwd_xz * (0.016f * body_h);
    const Vec3 resp_tip = resp_mid + fwd_xz * (0.032f * body_h);
    // Red circular gasket collar (sampled from red zone of nozzle strip tile (1,3) or visor red ring).
    emit_frustum(*out, hb, hp,
                 resp_base, 0.034f * body_h, 0.036f * body_h,
                 resp_mid, 0.032f * body_h, 0.034f * body_h,
                 right_xz, Vec3{0, 1, 0},
                 1, 3, 0.08f, 0.35f, 0.24f, 0.72f, true, false);
    // Dark charcoal ribbed respirator snout.
    emit_frustum(*out, hb, hp,
                 resp_mid, 0.025f * body_h, 0.028f * body_h,
                 resp_tip, 0.019f * body_h, 0.022f * body_h,
                 right_xz, Vec3{0, 1, 0},
                 0, 3, 0.05f, 0.02f, 0.14f, 0.10f, false, true);
    has_respirator = true;
  }

  // 8b. 3D Blue & Charcoal Pressurized Backpack Tank on Torso bone.
  if (torso_bone >= 0) {
    const uint32_t tb = static_cast<uint32_t>(torso_bone);
    const phys::BonePose& tp = rest_pose[tb];
    const BoneStats& ts = bstats[tb];
    const Vec3 text = ts.bmax - ts.bmin;
    const float torso_sag = std::fabs(fwd_xz.x) * text.x + std::fabs(fwd_xz.z) * text.z;
    const Vec3 back_dir = fwd_xz * -1.0f;
    const Vec3 pack_back0 = Vec3{ts.center.x, body_ymin + 0.68f * body_h, ts.center.z} + back_dir * std::max(0.065f * body_h, torso_sag * 0.48f);
    const Vec3 pack_back1 = pack_back0 + back_dir * (0.105f * body_h);
    emit_frustum(*out, tb, tp,
                 pack_back0, 0.115f * body_h, 0.145f * body_h,
                 pack_back1, 0.102f * body_h, 0.135f * body_h,
                 right_xz, Vec3{0, 1, 0},
                 2, 1, 0.06f, 0.06f, 0.94f, 0.94f, true, true, nullptr, {0, 0, 0}, true);
    has_backpack = true;
  }

  // 8c. 3D Right-Hip Utility Tablet ("PW") on Pelvis bone.
  if (pelvis_bone >= 0) {
    const uint32_t pb = static_cast<uint32_t>(pelvis_bone);
    const phys::BonePose& pp = rest_pose[pb];
    const BoneStats& ps = bstats[pb];
    const Vec3 pext = ps.bmax - ps.bmin;
    const float pelv_lat = std::fabs(right_xz.x) * pext.x + std::fabs(right_xz.z) * pext.z;
    const float hip_off = std::max(0.095f * body_h, pelv_lat * 0.56f);
    const Vec3 tab_in = Vec3{ps.center.x, body_ymin + 0.47f * body_h, ps.center.z} + right_xz * hip_off + fwd_xz * (0.015f * body_h);
    const Vec3 tab_out = tab_in + right_xz * (0.022f * body_h);
    const Vec3 tab_up = safe_norm(Vec3{0.0f, 0.96f, 0.0f} - fwd_xz * 0.25f, {0, 1, 0});
    const Vec3 tab_fwd = safe_norm(cross(right_xz, tab_up), fwd_xz);
    emit_frustum(*out, pb, pp,
                 tab_in, 0.042f * body_h, 0.068f * body_h,
                 tab_out, 0.040f * body_h, 0.066f * body_h,
                 tab_fwd, tab_up,
                 3, 1, 0.04f, 0.04f, 0.96f, 0.96f, true, true, nullptr, {0, 0, 0}, true);
    has_hip_tablet = true;
  }

  // 8d. 3D Handheld Pressure Washer Gun + Lance + Interchangeable Nozzle in the Player's Hand!
  // Pick the distal-most right-arm bone (leaf hand/forearm bone farthest from the right shoulder).
  int hand_bone = -1;
  Vec3 grip_pos = body_center + right_xz * (0.20f * body_h) + fwd_xz * (0.08f * body_h);
  {
    auto pick_distal_hand = [&](const std::vector<int>& arm_list, Vec3 shoulder) -> int {
      if (arm_list.empty()) return -1;
      int best_b = -1;
      float best_score = -1e9f;
      for (int ab : arm_list) {
        if (ab < 0 || static_cast<size_t>(ab) >= nb || bstats[static_cast<size_t>(ab)].count == 0) continue;
        // Prefer leaf bones within this arm chain (hand > forearm > upper arm).
        bool has_arm_child = false;
        if (parents.size() == nb) {
          for (int other : arm_list) {
            if (other != ab && is_descendant(other, ab, parents)) {
              has_arm_child = true;
              break;
            }
          }
        }
        float max_vdist = 0.0f;
        for (size_t i = 0; i < src_verts.size(); ++i) {
          if (static_cast<int>(src_verts[i].part) != ab) continue;
          const Vec3 d = char_pts[i] - shoulder;
          max_vdist = std::max(max_vdist, std::sqrt(dot(d, d)));
        }
        const float score = max_vdist + (has_arm_child ? 0.0f : 0.25f * body_h);
        if (score > best_score) {
          best_score = score;
          best_b = ab;
        }
      }
      return best_b;
    };

    hand_bone = pick_distal_hand(right_arm_bones, rarm_root);
    Vec3 active_shoulder = rarm_root;
    if (hand_bone < 0) {
      hand_bone = pick_distal_hand(left_arm_bones, larm_root);
      active_shoulder = larm_root;
    }
    if (hand_bone < 0) hand_bone = torso_bone >= 0 ? torso_bone : 0;

    if (hand_bone >= 0 && static_cast<size_t>(hand_bone) < nb && bstats[static_cast<size_t>(hand_bone)].count > 0) {
      const BoneStats& hs = bstats[static_cast<size_t>(hand_bone)];
      const Vec3 ext = hs.bmax - hs.bmin;
      const float bone_diag = std::sqrt(dot(ext, ext));
      if (bone_diag < 0.14f * body_h) {
        // Dedicated small hand bone: palm is right at its center!
        grip_pos = hs.center;
      } else {
        // Combined forearm+hand or single-bone arm: find distal vertices (top 20% farthest from shoulder) for palm center!
        float min_d = 1e9f, max_d = -1e9f;
        for (size_t i = 0; i < src_verts.size(); ++i) {
          if (static_cast<int>(src_verts[i].part) != hand_bone) continue;
          const Vec3 d = char_pts[i] - active_shoulder;
          const float dist = std::sqrt(dot(d, d));
          min_d = std::min(min_d, dist);
          max_d = std::max(max_d, dist);
        }
        const float thresh = lerp(min_d, max_d, 0.78f);
        Vec3 palm_sum{0, 0, 0};
        size_t palm_cnt = 0;
        for (size_t i = 0; i < src_verts.size(); ++i) {
          if (static_cast<int>(src_verts[i].part) != hand_bone) continue;
          const Vec3 d = char_pts[i] - active_shoulder;
          if (std::sqrt(dot(d, d)) >= thresh) {
            palm_sum = palm_sum + char_pts[i];
            ++palm_cnt;
          }
        }
        grip_pos = palm_cnt > 0 ? (palm_sum * (1.0f / static_cast<float>(palm_cnt))) : hs.center;
      }
    }
  }

  if (hand_bone >= 0 && static_cast<size_t>(hand_bone) < nb) {
    chosen_hand_bone = static_cast<uint32_t>(hand_bone);
    const phys::BonePose& hp = rest_pose[chosen_hand_bone];

    // Orient the power washer naturally forward-and-downward out of the hand without clipping the body:
    // On a sideways THPS skater (board runs along Z, travel = -Z), aim forward along -Z + slightly outward + slightly chest-front.
    // On a front-facing synthetic skater, aim forward along chest fwd_xz + slightly outward.
    const Vec3 outward_xz = safe_norm(Vec3{grip_pos.x - body_center.x, 0.0f, grip_pos.z - body_center.z}, right_xz);
    Vec3 aim_horiz;
    if (board_along_z) {
      aim_horiz = safe_norm(Vec3{0.0f, 0.0f, -1.0f} * 0.78f + outward_xz * 0.34f + fwd_xz * 0.24f, {0.0f, 0.0f, -1.0f});
    } else {
      aim_horiz = safe_norm(fwd_xz * 0.86f + outward_xz * 0.24f, fwd_xz);
    }
    const Vec3 gun_fwd = safe_norm(aim_horiz * 0.91f + Vec3{0.0f, -0.41f, 0.0f}, {0.0f, -0.41f, -0.91f});
    const Vec3 gun_right = safe_norm(cross(Vec3{0.0f, 1.0f, 0.0f}, gun_fwd), right_xz);
    const Vec3 gun_up = safe_norm(cross(gun_fwd, gun_right), {0.0f, 1.0f, 0.0f});

    // 1) Pistol grip held right inside the gloved palm (tilted slightly back).
    const Vec3 grip_bot = grip_pos - gun_up * (0.050f * body_h) - gun_fwd * (0.025f * body_h);
    const Vec3 grip_top = grip_pos + gun_up * (0.048f * body_h) + gun_fwd * (0.012f * body_h);
    emit_frustum(*out, chosen_hand_bone, hp,
                 grip_bot, 0.018f * body_h, 0.022f * body_h,
                 grip_top, 0.020f * body_h, 0.024f * body_h,
                 gun_right, gun_fwd,
                 0, 3, 0.05f, 0.04f, 0.18f, 0.14f, true, true);

    // Trigger guard loop in front of the grip (safety-yellow accent).
    const Vec3 trig_a = grip_pos - gun_up * (0.020f * body_h) + gun_fwd * (0.018f * body_h);
    const Vec3 trig_b = grip_pos + gun_up * (0.025f * body_h) + gun_fwd * (0.058f * body_h);
    emit_frustum(*out, chosen_hand_bone, hp,
                 trig_a, 0.008f * body_h, 0.008f * body_h,
                 trig_b, 0.008f * body_h, 0.008f * body_h,
                 gun_right, gun_up,
                 0, 3, 0.30f, 0.38f, 0.70f, 0.43f, true, true);

    // 2) Main ergonomic pressure washer receiver / blue-accented housing resting above the hand.
    const Vec3 body_back = grip_top - gun_fwd * (0.075f * body_h) + gun_up * (0.024f * body_h);
    const Vec3 body_front = grip_top + gun_fwd * (0.145f * body_h) + gun_up * (0.024f * body_h);
    emit_frustum(*out, chosen_hand_bone, hp,
                 body_back, 0.028f * body_h, 0.038f * body_h,
                 body_front, 0.026f * body_h, 0.032f * body_h,
                 gun_right, gun_up,
                 0, 3, 0.06f, 0.04f, 0.94f, 0.43f, true, true);

    // 3) Brushed steel high-pressure lance barrel extending forward from receiver.
    const Vec3 lance_start = body_front;
    const Vec3 lance_end = lance_start + gun_fwd * (0.240f * body_h);
    emit_frustum(*out, chosen_hand_bone, hp,
                 lance_start, 0.016f * body_h, 0.016f * body_h,
                 lance_end, 0.013f * body_h, 0.013f * body_h,
                 gun_right, gun_up,
                 0, 3, 0.08f, 0.50f, 0.92f, 0.79f, false, false);

    // 4) Brass quick-connect coupling collar at the end of the lance.
    const Vec3 collar_end = lance_end + gun_fwd * (0.032f * body_h);
    emit_frustum(*out, chosen_hand_bone, hp,
                 lance_end, 0.021f * body_h, 0.021f * body_h,
                 collar_end, 0.021f * body_h, 0.021f * body_h,
                 gun_right, gun_up,
                 0, 3, 0.08f, 0.84f, 0.92f, 0.97f, true, true);

    // 5) Interchangeable 3D Nozzle Attachment matching the active in-game nozzle preset!
    const size_t tris_before_nozzle = out->indices.size() / 3;
    Vec3 nozzle_tip = collar_end;
    float tip_width = 0.055f * body_h;
    float max_nozzle_lat = 0.0f;

    if (nozzle == NozzleKind::Narrow) {
      // 0-DEG RED PINPOINT TURBO LANCE: elongated sleek tapered crimson-red high-pressure needle!
      const Vec3 mid = collar_end + gun_fwd * (0.048f * body_h);
      nozzle_tip = collar_end + gun_fwd * (0.155f * body_h);
      tip_width = 0.016f * body_h;
      // Red knurled base shroud
      emit_frustum(*out, chosen_hand_bone, hp,
                   collar_end, 0.024f * body_h, 0.024f * body_h,
                   mid, 0.020f * body_h, 0.020f * body_h,
                   gun_right, gun_up,
                   1, 3, 0.06f, 0.24f, 0.27f, 0.62f, false, false, &max_nozzle_lat, collar_end);
      // Long sleek tapered pinpoint turbo tip
      emit_frustum(*out, chosen_hand_bone, hp,
                   mid, 0.019f * body_h, 0.019f * body_h,
                   nozzle_tip, 0.008f * body_h, 0.008f * body_h,
                   gun_right, gun_up,
                   1, 3, 0.06f, 0.40f, 0.27f, 0.94f, false, true, &max_nozzle_lat, collar_end);
    } else if (nozzle == NozzleKind::Wide) {
      // 40-DEG WHITE & CYAN WIDE DUCKBILL / T-BAR SPREADER: dramatic broad horizontal spreader bar!
      const Vec3 neck_end = collar_end + gun_fwd * (0.042f * body_h);
      nozzle_tip = collar_end + gun_fwd * (0.088f * body_h);
      tip_width = 0.230f * body_h;
      // Flaring neck from brass coupling out to the wide white/cyan spreader bar
      emit_frustum(*out, chosen_hand_bone, hp,
                   collar_end, 0.022f * body_h, 0.022f * body_h,
                   neck_end, 0.085f * body_h, 0.024f * body_h,
                   gun_right, gun_up,
                   1, 3, 0.72f, 0.22f, 0.94f, 0.56f, false, false, &max_nozzle_lat, collar_end);
      // Broad T-bar duckbill spreader housing (nearly 3x wider than Standard!)
      emit_frustum(*out, chosen_hand_bone, hp,
                   neck_end, 0.132f * body_h, 0.024f * body_h,
                   nozzle_tip, 0.138f * body_h, 0.018f * body_h,
                   gun_right, gun_up,
                   1, 3, 0.72f, 0.34f, 0.94f, 0.92f, true, true, &max_nozzle_lat, collar_end);
      // Angled cyan-trimmed side wing end-caps on left & right ends of the spreader bar
      for (float side : {-1.0f, 1.0f}) {
        const Vec3 wing_in = neck_end + gun_right * (side * 0.125f * body_h);
        const Vec3 wing_out = nozzle_tip + gun_right * (side * 0.155f * body_h);
        emit_frustum(*out, chosen_hand_bone, hp,
                     wing_in, 0.016f * body_h, 0.026f * body_h,
                     wing_out, 0.014f * body_h, 0.020f * body_h,
                     gun_right, gun_up,
                     1, 3, 0.72f, 0.45f, 0.94f, 0.62f, true, true, &max_nozzle_lat, collar_end);
      }
    } else {
      // 15-DEG YELLOW STANDARD FLAT-FAN NOZZLE: compact yellow flared fan shroud with dark spray slit.
      const Vec3 mid = collar_end + gun_fwd * (0.044f * body_h);
      nozzle_tip = collar_end + gun_fwd * (0.092f * body_h);
      tip_width = 0.062f * body_h;
      emit_frustum(*out, chosen_hand_bone, hp,
                   collar_end, 0.024f * body_h, 0.024f * body_h,
                   mid, 0.036f * body_h, 0.026f * body_h,
                   gun_right, gun_up,
                   1, 3, 0.39f, 0.24f, 0.60f, 0.68f, false, false, &max_nozzle_lat, collar_end);
      emit_frustum(*out, chosen_hand_bone, hp,
                   mid, 0.042f * body_h, 0.024f * body_h,
                   nozzle_tip, 0.048f * body_h, 0.016f * body_h,
                   gun_right, gun_up,
                   1, 3, 0.39f, 0.50f, 0.60f, 0.94f, false, true, &max_nozzle_lat, collar_end);
    }

    nozzle_tris = (out->indices.size() / 3) - tris_before_nozzle;
    nozzle_span_width = max_nozzle_lat * 2.0f;
    const Vec3 reach_v = nozzle_tip - grip_pos;
    nozzle_tip_reach = std::sqrt(dot(reach_v, reach_v));
    has_washer_wand = true;

    if (out_mount) {
      out_mount->valid = true;
      out_mount->hand_bone = chosen_hand_bone;
      to_bone_local(grip_pos, hp, out_mount->grip_local);
      to_bone_local(lance_start, hp, out_mount->barrel_base_local);
      to_bone_local(nozzle_tip, hp, out_mount->tip_local);
      to_bone_local(nozzle_tip + gun_right, hp, out_mount->fan_right_local);
      out_mount->tip_width = tip_width;
      out_mount->nozzle_preset = static_cast<int>(nozzle);
    }
  }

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
    stats->nozzle_triangles = nozzle_tris;
    stats->classified_bones = 0;
    for (const BoneStats& bs : bstats)
      if (bs.count > 0 && bs.role != BoneRole::Unknown) ++stats->classified_bones;
    stats->has_respirator = has_respirator;
    stats->has_backpack = has_backpack;
    stats->has_hip_tablet = has_hip_tablet;
    stats->has_washer_wand = has_washer_wand;
    stats->hand_bone = chosen_hand_bone;
    stats->nozzle_span_width = nozzle_span_width;
    stats->nozzle_tip_reach = nozzle_tip_reach;
  }
  return !out->vertices.empty() && !out->indices.empty();
}

bool build_powerwash_character(const Character& ch,
                               NozzleKind nozzle,
                               Renderer::CustomMesh* out,
                               NozzleMount* out_mount,
                               CleanerBuildStats* stats) {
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
    for (size_t b = 0; b < bones; ++b) {
      pose[b].R.m[0][0] = pose[b].R.m[1][1] = pose[b].R.m[2][2] = 4096;
    }
  }

  return build_powerwash_mesh_from_pose(verts, indices, ch.bone_parents(), pose, nozzle, out, out_mount, stats);
}

WorldNozzlePose evaluate_world_nozzle_from_pose(const std::vector<phys::BonePose>& pose,
                                                const NozzleMount& mount,
                                                Vec3 skater_pos,
                                                const float* body_mat,
                                                float yaw,
                                                float scale,
                                                float flip) {
  WorldNozzlePose out;
  if (!mount.valid || pose.empty()) return out;
  const size_t b = mount.hand_bone < pose.size() ? static_cast<size_t>(mount.hand_bone) : 0;
  const phys::BonePose& bp = pose[b];

  const Vec3 base_w = bone_local_to_world(mount.barrel_base_local, bp, skater_pos, body_mat, yaw, scale, flip);
  const Vec3 tip_w = bone_local_to_world(mount.tip_local, bp, skater_pos, body_mat, yaw, scale, flip);
  const Vec3 right_pt_w = bone_local_to_world(mount.fan_right_local, bp, skater_pos, body_mat, yaw, scale, flip);

  out.valid = true;
  out.barrel_base_pos = base_w;
  out.tip_pos = tip_w;
  out.aim_dir = safe_norm(tip_w - base_w, {0.0f, -0.35f, -0.94f});
  out.fan_right = safe_norm(right_pt_w - tip_w, {1.0f, 0.0f, 0.0f});
  out.tip_width = mount.tip_width * scale;
  out.nozzle_preset = mount.nozzle_preset;
  return out;
}

WorldNozzlePose evaluate_world_nozzle(const Character& ch,
                                      uint32_t frame,
                                      const NozzleMount& mount,
                                      Vec3 skater_pos,
                                      const float* body_mat,
                                      float yaw,
                                      float scale,
                                      float flip) {
  WorldNozzlePose out;
  const size_t bones = ch.bone_count();
  if (!mount.valid || bones == 0) return out;

  std::vector<phys::BonePose> pose;
  if (ch.frame_count() > 0) {
    const uint32_t f = frame % ch.frame_count();
    const int16_t* bone_data = ch.frame_data(f);
    if (ch.mesh().stride() == 12) {
      pose.assign(bones, phys::BonePose{});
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
    pose.assign(bones, phys::BonePose{});
    for (size_t b = 0; b < bones; ++b) {
      pose[b].R.m[0][0] = pose[b].R.m[1][1] = pose[b].R.m[2][2] = 4096;
    }
  }
  return evaluate_world_nozzle_from_pose(pose, mount, skater_pos, body_mat, yaw, scale, flip);
}

}  // namespace thps::experiments::powerwash
