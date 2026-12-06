// Combo scoring (clean-room, from the clean-room format spec 2026-12-01 section 6): trick awards with repeat
// depreciation, the combo bank, spin multiplier, landing, bail rollback and the special meter.
#pragma once
#include <cstdint>

namespace thps::phys {

struct TrickEntry {
  int32_t slot = 0, points = 0;
};

struct LandResult {
  int32_t combo_score = 0;
  int32_t speed_bonus = 0;  // landing speed boost: min(20, unmultiplied sum / 100)
  int32_t entries = 0;
};

class Scoring {
 public:
  static constexpr int kSlots = 84;
  static constexpr int kSpecialThreshold = 3000, kSpecialTime = 750;

  int32_t run_trick_count[kSlots] = {}, combo_trick_count[kSlots] = {};
  TrickEntry queue[20];
  int32_t queue_count = 0;
  bool combo_active = false, has_scored_trick = false;
  int32_t num_180_spins = 0, spin_tally = 0;
  int32_t special_meter = 0, special_active_timer = 0;
  int32_t landed_bank = 0, total_score = 0, landed_hold_timer = 0;

  void takeoff() { combo_active = true; }
  // Awards a trick. `base_score < 0` bypasses depreciation (gaps, bonuses, spin-only ollies). Returns the points.
  int32_t award(int32_t slot, int32_t base_score);
  void hold_bonus(int32_t delta);
  // The trick base score after repeat depreciation for the current use count of `slot`.
  int32_t repeat_score(int32_t slot, int32_t base) const;
  // Rotation while airborne: every +-2048 brads is one more half-turn.
  void add_spin(int32_t brads, bool no_spin_score = false);
  int32_t unmultiplied_sum() const;
  static int32_t combo_score_of(int32_t sum, int32_t n, int32_t s);
  LandResult land(bool from_vert, bool no_spin_score = false);
  void bail();
  void tick();  // per-tick decay of the special meter and timer
  void roll_total();  // one frame of the landed-bank roll-up
  int32_t stat_bonus() const { return special_active_timer > 0 ? 3 : 0; }
};

}  // namespace thps::phys
