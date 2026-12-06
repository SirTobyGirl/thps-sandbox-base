// Tier 3: the gamepad mapping (ADR-077). No SDL, no controller needed.
#include <cstdio>

#include "gamepad.h"

using namespace thps;
static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

int main() {
  {  // a centred pad presses nothing
    phys::Input in;
    CHECK(!pad_to_input(PadSnapshot{}, &in));
    CHECK(!in.up && !in.down && !in.left && !in.right && !in.ollie && !in.flip && !in.grab && !in.grind);
    CHECK(in.analog_x == 0 && in.analog_y == 0);
  }
  {  // the PS1 layout: Cross ollie, Square flip, Circle grab, Triangle grind, L1 / R1 spin
    phys::Input in;
    PadSnapshot p;
    p.south = true;
    CHECK(pad_to_input(p, &in) && in.ollie && !in.flip && !in.grab && !in.grind);
    p = {};
    p.west = true;
    pad_to_input(p, &in);
    CHECK(in.flip && !in.ollie);
    p = {};
    p.east = true;
    pad_to_input(p, &in);
    CHECK(in.grab);
    p = {};
    p.north = true;
    pad_to_input(p, &in);
    CHECK(in.grind);
    p = {};
    p.l1 = true;
    pad_to_input(p, &in);
    CHECK(in.hold_spin_l && !in.hold_spin_r);
    p = {};
    p.r1 = true;
    pad_to_input(p, &in);
    CHECK(in.hold_spin_r && !in.hold_spin_l);
  }
  {  // d-pad
    phys::Input in;
    PadSnapshot p;
    p.dpad_left = true;
    p.dpad_up = true;
    pad_to_input(p, &in);
    CHECK(in.left && in.up && !in.right && !in.down);
  }
  {  // the stick: the dead zone is 20 of 127, the digital direction starts above 40 (SDL's +y is down, the physics' analog_y < 0 is up)
    phys::Input in;
    PadSnapshot p;
    p.left_x = 20 * 258 - 1;  // 19: inside the dead zone
    CHECK(!pad_to_input(p, &in) && in.analog_x == 0 && !in.right);
    p.left_x = 30 * 258;
    CHECK(pad_to_input(p, &in) && in.analog_x == 30 && !in.right);  // analog only, not yet digital
    p.left_x = 41 * 258;
    pad_to_input(p, &in);
    CHECK(in.analog_x == 41 && in.right && !in.left);
    p = {};
    p.left_y = -32768;  // stick pushed up
    pad_to_input(p, &in);
    CHECK(in.analog_y == -127 && in.up && !in.down);
    p.left_y = 32767;
    pad_to_input(p, &in);
    CHECK(in.analog_y == 127 && in.down && !in.up);
  }
  {  // Spider-Man and the blended set keep the keyboard's meaning of the buttons; triggers need a firm press
    phys::Input in;
    PadSnapshot p;
    p.north = true; p.west = true; p.east = true;
    pad_to_input(p, &in);
    CHECK(in.sp_punch && in.sp_kick && in.sp_web);
    p = {};
    p.l2 = 5000;
    p.r2 = 20000;
    pad_to_input(p, &in);
    CHECK(!in.sp_toggle && in.sp_dodge && in.revert);
    p.l2 = 30000;
    p.r2 = 1000;
    pad_to_input(p, &in);
    CHECK(in.sp_toggle && !in.revert);
    p = {};
    p.l3 = true; p.r3 = true;
    pad_to_input(p, &in);
    CHECK(in.sp_board_swing && in.sp_board_zip);
  }
  std::printf("gamepad_headless: %d checks, %d failures\n", checks, fails);
  return fails == 0 ? 0 : 1;
}
