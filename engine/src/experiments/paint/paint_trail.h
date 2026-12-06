// THPS-Paint core logic (no GL, no SDL, no disc): a bounded, deterministic trail of paint dabs laid along the skater's path,
// plus pure edge-detected controls (toggle, clear, colour picker).
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>

namespace thps::experiments::paint {

struct Dab {
  float x = 0, y = 0, z = 0;     // Y-up world units, surface position where the dab was laid
  float nx = 0, ny = 1, nz = 0;  // Y-up unit surface normal (for laying the ribbon flat on ground, ramps and walls)
  float speed = 0;               // skater speed in world units per 30 Hz tick (drives ribbon width)
  uint8_t color = 0;             // index into kPalette (0..kPaletteCount-1)
  uint32_t tick = 0;             // fixed logic tick of the dab
  uint32_t stroke = 0;           // dabs of one stroke are joined; a lifted brush (airborne, toggle off, respawn) starts a new stroke
};

// Eight flat colours, RGB 0..255 (the single source of truth for paint colours). In AUTO mode the trail cycles through them
// every `kDabsPerColor` dabs; `[` / `]` can also lock a specific palette colour.
inline constexpr size_t kPaletteCount = 8;
inline constexpr uint8_t kPalette[kPaletteCount][3] = {
    {255, 64, 64}, {255, 160, 32}, {255, 232, 48}, {64, 220, 96},
    {48, 200, 255}, {80, 96, 255}, {176, 80, 255}, {255, 96, 200},
};
inline constexpr const char* kPaletteNames[kPaletteCount] = {
    "RED", "ORANGE", "YELLOW", "GREEN", "CYAN", "BLUE", "VIOLET", "PINK",
};
inline constexpr int kDabsPerColor = 24;
inline constexpr size_t kDefaultCapacity = 4096;

class PaintTrail {
 public:
  // `capacity` dabs are kept (the oldest fall off); a new dab needs the skater to have moved at least `spacing` world units since the last one.
  explicit PaintTrail(size_t capacity = kDefaultCapacity, float spacing = 24.0f)
      : capacity_(capacity ? capacity : 1), spacing2_(spacing * spacing) {}

  // Lays a dab at (x, y, z) when `painting` and far enough from the last dab. Returns true when one was added.
  // `color_override < 0` uses automatic palette cycling; `>= 0` locks `kPalette[color_override % kPaletteCount]`.
  // Deterministic: the same sequence of calls gives the same trail.
  bool add(float x, float y, float z, uint32_t tick, bool painting = true, float speed = 0.0f,
           float nx = 0.0f, float ny = 1.0f, float nz = 0.0f, int color_override = -1) {
    if (!painting) {
      lifted_ = true;
      return false;
    }
    if (!dabs_.empty() && !lifted_) {
      const Dab& l = dabs_.back();
      const float dx = x - l.x, dy = y - l.y, dz = z - l.z;
      if (dx * dx + dy * dy + dz * dz < spacing2_) return false;
    }
    if (lifted_ && !dabs_.empty()) ++stroke_;
    lifted_ = false;
    Dab d;
    d.x = x;
    d.y = y;
    d.z = z;
    d.nx = nx;
    d.ny = ny;
    d.nz = nz;
    d.speed = speed < 0.0f ? 0.0f : speed;
    d.tick = tick;
    d.stroke = stroke_;
    if (color_override >= 0) {
      d.color = static_cast<uint8_t>(static_cast<size_t>(color_override) % kPaletteCount);
    } else {
      d.color = static_cast<uint8_t>((total_ / static_cast<uint64_t>(kDabsPerColor)) % kPaletteCount);
    }
    ++total_;
    dabs_.push_back(d);
    if (dabs_.size() > capacity_) dabs_.pop_front();
    ++revision_;
    return true;
  }

  void clear() {
    if (!dabs_.empty()) ++revision_;
    dabs_.clear();
    lifted_ = true;  // `total_` keeps counting so AUTO colours do not restart
  }

  const std::deque<Dab>& dabs() const { return dabs_; }
  size_t size() const { return dabs_.size(); }
  size_t capacity() const { return capacity_; }
  uint64_t total_laid() const { return total_; }
  uint64_t revision() const { return revision_; }
  bool is_lifted() const { return lifted_; }

 private:
  size_t capacity_;
  float spacing2_;
  std::deque<Dab> dabs_;
  uint64_t total_ = 0;
  uint64_t revision_ = 0;
  uint32_t stroke_ = 0;
  bool lifted_ = true;  // the brush was lifted (or never down): the next dab starts a new stroke
};

// Rising-edge detector for user controls (kept outside PaintTrail's deterministic state).
// `color_index == -1` means AUTO palette cycling; `0..7` locks that entry in `kPalette`.
class PaintControls {
 public:
  struct Actions {
    bool toggled = false;
    bool cleared = false;
    bool color_changed = false;
  };

  Actions update(bool toggle_down, bool clear_down, bool prev_color_down, bool next_color_down) {
    Actions a;
    if (toggle_down && !prev_toggle_) {
      painting_ = !painting_;
      a.toggled = true;
    }
    if (clear_down && !prev_clear_) {
      a.cleared = true;
    }
    constexpr int kStates = static_cast<int>(kPaletteCount) + 1;  // AUTO (-1) plus 0..7
    if (next_color_down && !prev_next_) {
      color_index_ = ((color_index_ + 2) % kStates) - 1;
      a.color_changed = true;
    }
    if (prev_color_down && !prev_prev_) {
      color_index_ = ((color_index_ + kStates) % kStates) - 1;
      a.color_changed = true;
    }
    prev_toggle_ = toggle_down;
    prev_clear_ = clear_down;
    prev_prev_ = prev_color_down;
    prev_next_ = next_color_down;
    return a;
  }

  bool painting() const { return painting_; }
  int color_index() const { return color_index_; }
  const char* color_label() const {
    if (color_index_ < 0 || static_cast<size_t>(color_index_) >= kPaletteCount) return "AUTO";
    return kPaletteNames[static_cast<size_t>(color_index_)];
  }

 private:
  bool painting_ = true;
  int color_index_ = -1;  // -1 = AUTO cycle, 0..7 = locked kPalette entry
  bool prev_toggle_ = false;
  bool prev_clear_ = false;
  bool prev_prev_ = false;
  bool prev_next_ = false;
};

}  // namespace thps::experiments::paint
