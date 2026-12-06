#include "sfx_events.h"

#include <algorithm>

namespace thps::phys {

void SoundEvents::reset() {
  for (uint32_t* v : {&roll_voice_, &grind_voice_, &wall_voice_, &air_voice_}) {
    if (*v) sink_->stop(*v);
    *v = 0;
  }
  air_vol_ = 0;
}

uint32_t SoundEvents::play(int32_t id, int32_t vol, int32_t pitch_jitter, Prng& rng) {
  vol = std::min(vol, 16384);
  if (pitch_jitter != 0) rng.next(pitch_jitter * 2);  // the result is discarded; only the stream position matters
  return sink_->play(id, vol);
}

SoundEvents::Roll SoundEvents::roll_for(int terrain, int32_t level) {
  switch (terrain) {
    case 1: return level == 8 ? Roll{171, 150, 100} : Roll{73, 100, 100};
    case 2: return {1, 100, 100};
    case 3: return {33, 100, 100};
    case 4: return level == 7 ? Roll{169, 50, 110} : Roll{56, 40, 90};
    case 5: return {61, 100, 100};
    case 6: return {72, 100, 100};
    case 8: return {57, 50, 110};
    case 10: return {71, 75, 150};
    case 11: return {0, 90, 70};
    case 12: return level == 8 ? Roll{143, 50, 100} : Roll{55, 50, 100};
    case 13: return {56, 40, 100};
    case 14: return {105, 100, 100};
    case 15: return {119, 60, 150};
    default: return {0, 70, 100};  // 0 and anything else: concrete
  }
}

int32_t SoundEvents::grind_loop_id(bool boardslide, int rail_type, int32_t level) {
  if (rail_type == 0 || rail_type == 2) return boardslide ? sfx::kBoardslide : sfx::kGrindTruck;
  return level == 8 ? sfx::kGrindRoswell : sfx::kGrindMetal;
}

void SoundEvents::pickup_bonus(int32_t points) {
  const uint32_t v = sink_->play(sfx::kBonus, 8192);
  if (v) sink_->set_pitch(v, points >= 500 ? 1500 : (points >= 200 ? 1114 : 900));
}

void SoundEvents::glass(int32_t level_id) { sink_->play(level_id == 1 || level_id == 4 ? sfx::kGlassBank1 : sfx::kGlass, 8192); }

void SoundEvents::prop_hit(int type, int32_t variant, int32_t level) {
  const int32_t v = variant > 0 ? 1 : 0;
  switch (type) {
    case 1: sink_->play(104, 8192); break;
    case 2: sink_->play(level == 0 ? 83 + v : 106, 8192); break;
    case 3: sink_->play(40, 8192); break;
    case 4: sink_->play(82, 8192); break;
    case 5: sink_->play(83 + v, 8192); break;
    default: break;
  }
}

void SoundEvents::prop_bounce(int type, int32_t variant, int32_t level) {
  if (type != 3 && variant < 0) return;  // after five bounces the retail code draws nothing and stays quiet
  const bool v = variant > 0;
  switch (type) {
    case 1: sink_->play(v ? 102 : 103, 8192); break;
    case 2: sink_->play(level == 0 ? 83 + (v ? 1 : 0) : (v ? 106 : 107), 8192); break;
    case 3: sink_->play(40, 8192); break;
    case 4: sink_->play(v ? 80 : 81, 8192); break;
    case 5: sink_->play(83 + (v ? 1 : 0), 8192); break;
    default: break;
  }
}

void SoundEvents::loops(const SoundFrame& f, Prng& rng) {
  const SkaterState& s = *f.s;
  // Wallride: SFX 15 while in the state, no modulation.
  if (s.state == kWallride) {
    if (!wall_voice_) wall_voice_ = sink_->play(sfx::kWallride, 8192);
  } else if (wall_voice_) {
    sink_->stop(wall_voice_);
    wall_voice_ = 0;
  }
  // Grind: chosen on entry from the grind style and rail type.
  if (s.state == kOnRail) {
    if (!grind_voice_) grind_voice_ = sink_->play(grind_loop_id(s.grind_style != 0, s.rail_type, f.level_id), 8192);
  } else if (grind_voice_) {
    sink_->stop(grind_voice_);
    grind_voice_ = 0;
  }
  // Rolling: ground or manual and not bailing; a terrain change restarts it.
  const bool roll_on = (s.state == kGround || s.state == kManual) && !s.bailing;
  if (roll_voice_ && (!roll_on || s.terrain_id != roll_terrain_)) {
    sink_->stop(roll_voice_);
    roll_voice_ = 0;
  }
  if (roll_on && !roll_voice_) {
    const Roll r = roll_for(s.terrain_id, f.level_id);
    roll_terrain_ = s.terrain_id;
    roll_vol_scale_ = r.vol_scale;
    roll_pitch_scale_ = r.pitch_scale;
    roll_voice_ = sink_->play(r.id, 8192);
  }
  if (roll_voice_ && f.max_speed >= 16) {
    const int32_t spd = vec_speed(s.vel), ms = f.max_speed;
    const int32_t raw_vol = static_cast<int32_t>((static_cast<int64_t>(spd) * 2024) / (ms / 16));
    sink_->modify_vol(roll_voice_, raw_vol * roll_vol_scale_ / 100, raw_vol * roll_vol_scale_ / 100);
    const int32_t raw_pitch = std::clamp<int32_t>(static_cast<int32_t>((static_cast<int64_t>(spd) * 2048) / ms), 700, 1023);
    sink_->set_pitch(roll_voice_, raw_pitch * roll_pitch_scale_ / 100);
  }
  // Air wheel spin: starts at the speed-dependent volume and decays by 1/32 per tick.
  const bool air_on = s.state == kInAir || s.state == kOnInvisible || s.state == kHandplant;
  if (!air_on) {
    if (air_voice_) sink_->stop(air_voice_);
    air_voice_ = 0;
  } else if (!air_voice_ && f.max_speed >= 16) {
    const int32_t spd = s.state == kHandplant ? 300000 : vec_speed(s.vel);
    air_vol_ = static_cast<uint16_t>((static_cast<int64_t>(spd) * 200) / (f.max_speed / 16));
    const int32_t v = air_vol_ * 2 / 3;
    air_voice_ = play(sfx::kWheelSpin, v, v, rng);
    if (air_voice_) {
      const int32_t pitch = std::clamp<int32_t>(static_cast<uint16_t>((static_cast<int64_t>(spd) * 2048) / f.max_speed), 400, 1023);
      sink_->set_pitch(air_voice_, pitch);
    }
  } else if (air_voice_ && air_vol_ != 0) {
    air_vol_ -= static_cast<uint32_t>(air_vol_) >> 5;
    sink_->modify_vol(air_voice_, air_vol_, air_vol_);
  }
}

void SoundEvents::events(const SoundFrame& f, Prng& rng) {
  const SkaterState& s = *f.s;
  const bool metal_truck = f.prev_state == kOnRail && s.rail_type == 1 && s.grind_style == 0;
  bool ollie_sound = false;
  if (f.skater_events)
    for (uint8_t k : *f.skater_events) {
      if (k == static_cast<uint8_t>(SoundKind::Revert)) {
        sink_->play(sfx::kBrake, 8192);
      } else {
        ollie_sound = true;
        sink_->play(k == static_cast<uint8_t>(SoundKind::OllieOffMetalRail) ? sfx::kOllieMetal : sfx::kOllie, 8192);
      }
    }
  // Leaving a metal rail by its end or a sharp bend: the same sound as the ollie off it.
  if (!ollie_sound && metal_truck && s.state != kOnRail && !s.bailing) sink_->play(sfx::kOllieMetal, 8192);
  // Landing on the ground (or directly into a manual) after a trick-ready flight.
  if (f.prev_air_trick_ready && f.prev_state != kGround && f.prev_state != kManual && (s.state == kGround || s.state == kManual) && !s.bailing) {
    switch (s.terrain_id) {
      case 2: sink_->play(38 + rng.next(2), 8192); break;
      case 10: case 12: sink_->play(sfx::kLandMetal, 8192); break;
      case 6: break;
      default: sink_->play(sfx::kLand, 8192);
    }
  }
  // Catching a rail.
  if (s.state == kOnRail && f.prev_state != kOnRail) {
    if (s.rail_type == 1) sink_->play(36 + rng.next(2), 8192);
    else if (s.rail_type == 2) sink_->play(38 + rng.next(2), 8192);
  }
  if (s.state == kHandplant && f.prev_state != kHandplant) sink_->play(sfx::kHandplant, 8192);
  // Bail start: both female sounds, or one of two male ones.
  if (s.bailing && !f.prev_bailing) {
    if (f.female) {
      sink_->play(sfx::kBailFemale, 8192);
      sink_->play(sfx::kBrake, 8192);
    } else {
      sink_->play(rng.next(2) ? sfx::kBailMale1 : sfx::kBailMale2, 8192);
    }
  }
  if (f.bail_slam) sink_->play(sfx::kHandplant, 8192);
}

void SoundEvents::tick(const SoundFrame& f, Prng& rng) {
  loops(f, rng);
  events(f, rng);
}

}  // namespace thps::phys
