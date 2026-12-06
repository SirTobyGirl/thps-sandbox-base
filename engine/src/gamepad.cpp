#include "gamepad.h"

#include <algorithm>
#include <cstdlib>

namespace thps {

namespace {
// SDL axis (-32768..32767) -> -127..127 with the retail dead zone: values inside it read as 0.
int stick(int16_t v) {
  int s = std::clamp(static_cast<int>(v) / 258, -127, 127);
  return std::abs(s) < kPadDeadZone ? 0 : s;
}
}  // namespace

bool pad_to_input(const PadSnapshot& p, phys::Input* in) {
  const int ax = stick(p.left_x), ay = stick(p.left_y);
  in->analog_x = ax;
  in->analog_y = ay;
  // The digital directions come from the d-pad or the stick past the physics' threshold, so every controller (the skater,
  // the THPS 4 controller and Spider-Man read the digital ones) behaves the same on either.
  in->left = p.dpad_left || ax <= -kPadDigitalAt;
  in->right = p.dpad_right || ax >= kPadDigitalAt;
  in->up = p.dpad_up || ay <= -kPadDigitalAt;
  in->down = p.dpad_down || ay >= kPadDigitalAt;
  in->ollie = p.south;
  in->flip = p.west;
  in->grab = p.east;
  in->grind = p.north;
  in->hold_spin_l = p.l1;
  in->hold_spin_r = p.r1;
  // Spider-Man keeps the keyboard's meaning of the three face buttons (punch = grind key, kick = flip key, web = grab key).
  in->sp_punch = p.north;
  in->sp_kick = p.west;
  in->sp_web = p.east;
  in->sp_swing = p.l1;
  in->sp_zip = p.r1;
  in->sp_dodge = p.r2 > kPadTriggerOn;
  in->revert = p.r2 > kPadTriggerOn;
  in->sp_toggle = p.l2 > kPadTriggerOn;  // blended: board <-> Spider-Man
  in->sp_board_swing = p.l3;
  in->sp_board_zip = p.r3;
  return p.dpad_up || p.dpad_down || p.dpad_left || p.dpad_right || p.south || p.west || p.east || p.north || p.l1 || p.r1 || p.l3 || p.r3 || ax != 0 || ay != 0 ||
         p.l2 > kPadTriggerOn || p.r2 > kPadTriggerOn;
}

}  // namespace thps
