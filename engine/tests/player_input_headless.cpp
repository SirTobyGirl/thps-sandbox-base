// Headless unit tests for PlayerInputRouter (2-player split-screen join on 2nd controller,
// side assignment, conflict resolution, pass-pad-to-P2, swap sides, and hot-unplug).
#include <cstdio>

#include "player_input.h"

namespace {

int failures = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++failures;
  }
}

}  // namespace

int main() {
  using thps::InputKind;
  using thps::PlayerInputRouter;

  // 1) Startup 1P -> Pad 1 added -> Pad 1 press does NOT split -> Pad 2 press DOES split!
  {
    PlayerInputRouter r;
    check(!r.split_screen(), "starts in 1P mode");
    check(r.binding(0).kind == InputKind::Keyboard, "starts on keyboard when no pads");
    check(r.binding(1).kind == InputKind::None, "P2 starts unassigned");

    r.on_pad_added(10, "DualSense");
    check(!r.split_screen(), "adding Pad 1 stays in 1P");
    check(r.binding(0).kind == InputKind::KeyboardAndPad && r.binding(0).pad_id == 10, "P1 gets KB + Pad 1");
    check(!r.on_pad_button_pressed(10), "pressing button on P1's pad does not split screen");
    check(!r.split_screen(), "still 1P after P1 pad button");

    r.on_pad_added(20, "Xbox Pad");
    check(!r.split_screen(), "plugging Pad 2 waits for button press before splitting");
    check(r.on_pad_button_pressed(20), "any button on Pad 2 triggers 2P split screen");
    check(r.split_screen(), "split screen is now ON");
    check(r.owner_of_pad(10) == 0 && r.owner_of_pad(20) == 1, "Pad 1 -> Left(P1), Pad 2 -> Right(P2)");

    // Swap sides puts Pad 2 on Left(P1) and Pad 1 on Right(P2)
    r.swap_sides();
    check(r.owner_of_pad(20) == 0 && r.owner_of_pad(10) == 1, "swap_sides swaps P1 and P2 controllers");

    // Hot-unplug Pad 2 cleanly falls back
    r.on_pad_removed(20);
    check(r.pads().size() == 1, "removed pad gone from list");
    check(r.owner_of_pad(20) == -1, "removed pad no longer owned");
    check(r.owner_of_keyboard() == 0, "P1 fell back to keyboard when its pad disconnected");
  }

  // 2) Single controller: Pass controller to P2 while P1 uses Keyboard + Mouse
  {
    PlayerInputRouter r;
    r.on_pad_added(42, "Pro Controller");
    check(r.pass_pad_to_p2(), "pass_pad_to_p2 succeeds when 1 pad exists");
    check(r.split_screen(), "pass_pad_to_p2 enables split screen");
    check(r.binding(0).kind == InputKind::Keyboard, "Left (P1) is Keyboard + Mouse");
    check(r.binding(1).kind == InputKind::Pad && r.binding(1).pad_id == 42, "Right (P2) gets the controller");
    check(r.owner_of_keyboard() == 0 && r.owner_of_pad(42) == 1, "ownership matches P1=KB, P2=Pad");

    // Turning split screen OFF restores P1 to KB + Pad
    r.set_split_screen(false);
    check(!r.split_screen(), "split screen turned OFF");
    check(r.binding(0).kind == InputKind::KeyboardAndPad && r.binding(0).pad_id == 42, "P1 regains KB + Pad in 1P");
    check(r.binding(1).kind == InputKind::None, "P2 cleared in 1P");

    // Toggling split screen ON with only 1 pad auto-splits to P1=KB, P2=Pad!
    r.toggle_split_screen();
    check(r.split_screen(), "toggle turns split screen ON");
    check(r.binding(0).kind == InputKind::Keyboard && r.binding(1).uses_pad(42), "1-pad toggle auto-splits KB vs Pad");
  }

  // 3) Cycling bindings resolves conflicts automatically (never two players on the same device)
  {
    PlayerInputRouter r;
    r.on_pad_added(1, "PadA");
    r.on_pad_added(2, "PadB");
    r.on_pad_button_pressed(2);
    check(r.split_screen(), "2P active");
    for (int step = 0; step < 12; ++step) {
      r.cycle_binding(0, +1);
      if (r.binding(0).has_pad()) {
        check(!r.binding(1).uses_pad(r.binding(0).pad_id), "P1 and P2 never share the same pad");
      }
      if (r.binding(0).uses_keyboard()) {
        check(!r.binding(1).uses_keyboard(), "P1 and P2 never both claim keyboard");
      }
    }
    for (int step = 0; step < 12; ++step) {
      r.cycle_binding(1, -1);
      if (r.binding(1).has_pad()) {
        check(!r.binding(0).uses_pad(r.binding(1).pad_id), "P2 cycling never steals pad without resolving P1");
      }
      if (r.binding(1).uses_keyboard()) {
        check(!r.binding(0).uses_keyboard(), "P2 cycling never shares keyboard with P1");
      }
    }
  }

  // 4) Pass pad to P2 returns false cleanly when no controllers are connected
  {
    PlayerInputRouter r;
    check(!r.pass_pad_to_p2(), "pass_pad_to_p2 returns false with 0 pads");
    check(!r.split_screen(), "stays 1P when pass_pad_to_p2 fails");
  }

  if (failures > 0) {
    std::fprintf(stderr, "player_input_headless: %d failure(s)\n", failures);
    return 1;
  }
  std::puts("player_input_headless OK");
  return 0;
}
