// Headless unit tests for StartMenu (navigation, level select scrolling, recording label, restart toggle).
#include <cstdio>
#include <string>
#include <vector>

#include "start_menu.h"

namespace {

int failures = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++failures;
  }
}

bool contains_substr(const std::vector<std::string>& lines, const std::string& sub) {
  for (const auto& l : lines) {
    if (l.find(sub) != std::string::npos) return true;
  }
  return false;
}

}  // namespace

int main() {
  using thps::MenuAction;
  using thps::MenuActionKind;
  using thps::MenuKey;
  using thps::StartMenu;

  // 1) Open/close, Resume, Restart, Record, Quit in skate mode
  {
    StartMenu m;
    m.configure({"skmall", "skschl", "skware"}, "skware", true);
    check(!m.is_open(), "starts closed");
    check(m.render_lines(false, 0.0).empty(), "no lines when closed");

    MenuAction a = m.on_key(MenuKey::Toggle);
    check(m.is_open(), "Toggle opens menu");
    check(a.kind == MenuActionKind::None, "opening returns None");
    check(m.main_cursor() == 0, "cursor starts on Resume");

    // Confirm Resume
    a = m.on_key(MenuKey::Confirm);
    check(!m.is_open() && a.kind == MenuActionKind::Resume, "Resume closes menu");

    // Open -> Down -> Restart
    m.open();
    m.on_key(MenuKey::Down);
    a = m.on_key(MenuKey::Confirm);
    check(!m.is_open() && a.kind == MenuActionKind::Restart, "Restart fires and closes");

    // Open -> Down x4 (Restart, LevelSelect, Options, Record) -> Record
    m.open();
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    auto lines_idle = m.render_lines(false, 0.0);
    check(contains_substr(lines_idle, "> RECORD GAMEPLAY (F9)"), "record item highlighted when idle");
    auto lines_rec = m.render_lines(true, 65.0);
    check(contains_substr(lines_rec, "> STOP RECORDING (1:05)"), "stop recording timer formatted");
    a = m.on_key(MenuKey::Confirm);
    check(a.kind == MenuActionKind::ToggleRecord, "Confirm on Record returns ToggleRecord");
    check(m.is_open(), "ToggleRecord leaves open/close decision to host");

    // Down -> Video Replay
    m.on_key(MenuKey::Down);
    auto lines_rep = m.render_lines(false, 0.0);
    check(contains_substr(lines_rep, "> VIDEO REPLAY"), "video replay item highlighted");
    a = m.on_key(MenuKey::Confirm);
    check(!m.is_open() && a.kind == MenuActionKind::VideoReplay, "VideoReplay fires and closes");

    // Open -> Down x6 (Restart, LevelSelect, Options, Record, VideoReplay, Quit) -> Quit
    m.open();
    for (int i = 0; i < 6; ++i) m.on_key(MenuKey::Down);
    a = m.on_key(MenuKey::Confirm);
    check(!m.is_open() && a.kind == MenuActionKind::Quit, "Quit fires and closes");

    // Wrap-around Up from 0 -> Quit
    m.open();
    m.on_key(MenuKey::Up);
    a = m.on_key(MenuKey::Confirm);
    check(a.kind == MenuActionKind::Quit, "Up from top wraps to Quit");
  }

  // 2) Level Select submenu navigation, current highlight, Back, SwitchLevel
  {
    StartMenu m;
    m.configure({"skmall", "skschl", "skware"}, "skschl", true);
    m.open();
    m.on_key(MenuKey::Down);  // Restart
    m.on_key(MenuKey::Down);  // Level Select
    MenuAction a = m.on_key(MenuKey::Confirm);
    check(a.kind == MenuActionKind::None, "entering Level Select returns None");
    check(m.screen() == StartMenu::Screen::LevelSelect, "switched to LevelSelect screen");
    check(m.level_cursor() == 1, "level cursor pre-selects current level");

    auto lines = m.render_lines(false, 0.0);
    check(contains_substr(lines, "> SKSCHL  [CURRENT]"), "current level highlighted and tagged");

    // Back returns to Main without closing
    a = m.on_key(MenuKey::Back);
    check(m.is_open() && m.screen() == StartMenu::Screen::Main && a.kind == MenuActionKind::None, "Back returns to Main");

    // Re-enter Level Select, move Up to skmall, Confirm
    m.on_key(MenuKey::Confirm);
    m.on_key(MenuKey::Up);
    a = m.on_key(MenuKey::Confirm);
    check(!m.is_open() && a.kind == MenuActionKind::SwitchLevel && a.level == "skmall", "Confirm switches to chosen level");

    // Re-enter Level Select, pick BACK item at bottom
    m.open();
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Confirm);
    m.on_key(MenuKey::Up);  // skmall
    m.on_key(MenuKey::Up);  // wraps to BACK
    check(m.level_cursor() == 3, "Up from 0 wraps to BACK");
    a = m.on_key(MenuKey::Confirm);
    check(m.is_open() && m.screen() == StartMenu::Screen::Main && a.kind == MenuActionKind::None, "Confirm on BACK returns to Main");
  }

  // 3) Free-fly mode (no Restart) & scrolling long level list (> kMaxVisibleLevels)
  {
    std::vector<std::string> many;
    for (int i = 0; i < 15; ++i) many.push_back("lvl" + std::to_string(i));
    StartMenu m;
    m.configure(many, "lvl12", false);
    m.open();
    auto main_lines = m.render_lines(false, 0.0);
    check(!contains_substr(main_lines, "RESTART LEVEL"), "free-fly hides Restart Level");
    check(contains_substr(main_lines, "LEVEL SELECT (15)"), "level count shown");

    m.on_key(MenuKey::Down);  // Level Select (index 1 when no Restart)
    m.on_key(MenuKey::Confirm);
    check(m.screen() == StartMenu::Screen::LevelSelect, "entered Level Select in free-fly");
    check(m.level_cursor() == 12, "pre-selected lvl12");
    auto lines = m.render_lines(false, 0.0);
    check(contains_substr(lines, "^ MORE ^"), "scrolling shows upper indicator");
    check(contains_substr(lines, "> LVL12  [CURRENT]"), "scrolled window includes current level");

    // Toggle closes directly from submenu
    MenuAction a = m.on_key(MenuKey::Toggle);
    check(!m.is_open() && a.kind == MenuActionKind::Resume, "Toggle closes directly from submenu");
  }

  // 4) Status message rendering
  {
    StartMenu m;
    m.configure({"skware"}, "skware", true);
    m.open();
    m.set_status("saved clip.mp4");
    auto lines = m.render_lines(false, 0.0);
    check(contains_substr(lines, "SAVED CLIP.MP4"), "status message displayed uppercase");
    m.close();
    check(m.status().empty(), "close clears transient status");
  }

  // 5) build_mode_list + BootModeMenu navigation, level cycling, confirm, quit
  {
    const auto modes = thps::build_mode_list({"powerwash", "paint", "ghosts", "portal"});
    check(modes.size() == 5, "Classic + 4 registered experiments");
    check(modes[0].id == "none" && modes[0].label == "CLASSIC", "Classic is first");
    check(modes[1].id == "ghosts" && modes[2].id == "paint" && modes[3].id == "portal" && modes[4].id == "powerwash",
          "registered experiments sorted alphabetically");

    thps::BootModeMenu boot;
    boot.configure(modes, {"skmall", "skschl", "skware"}, "warehouse");
    check(boot.selected_mode_id() == "none", "defaults to Classic");
    check(boot.selected_level() == "skware", "warehouse alias pre-selects skware");

    boot.on_key(MenuKey::Down);  // ghosts
    boot.on_key(MenuKey::Right); // wraps to skmall
    check(boot.selected_mode_id() == "ghosts", "Down selects ghosts");
    check(boot.selected_level() == "skmall", "Right wraps level to skmall");
    auto lines = boot.render_lines();
    check(contains_substr(lines, "> GHOSTS"), "boot menu highlights ghosts");
    check(contains_substr(lines, "LEVEL: < SKMALL >"), "boot menu shows cycled level");

    thps::BootAction start = boot.on_key(MenuKey::Confirm);
    check(start.kind == thps::BootActionKind::Start && start.mode_id == "ghosts" && start.level == "skmall",
          "Confirm starts chosen mode and level");

    thps::BootAction quit = boot.on_key(MenuKey::Back);
    check(quit.kind == thps::BootActionKind::Quit, "Back quits boot screen");
  }

  // 6) StartMenu ModeSelect submenu switching
  {
    const auto modes = thps::build_mode_list({"ghosts", "powerwash"});
    StartMenu m;
    m.configure({"skware"}, "skware", modes, "powerwash", true);
    m.open();
    // Main items: Resume(0), Restart(1), LevelSelect(2), ModeSelect(3), Record(4), Quit(5)
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    auto main_lines = m.render_lines(false, 0.0);
    check(contains_substr(main_lines, "> GAME MODE (POWERWASH)"), "Game Mode item shows active mode");

    m.on_key(MenuKey::Confirm);
    check(m.screen() == StartMenu::Screen::ModeSelect, "Confirm enters ModeSelect submenu");
    check(m.mode_cursor() == 2, "mode cursor pre-selects current mode (powerwash)");
    auto sub_lines = m.render_lines(false, 0.0);
    check(contains_substr(sub_lines, "> POWERWASH") && contains_substr(sub_lines, "[CURRENT]"), "current mode tagged");

    m.on_key(MenuKey::Up);  // ghosts
    MenuAction sw = m.on_key(MenuKey::Confirm);
    check(!m.is_open() && sw.kind == MenuActionKind::SwitchMode && sw.mode == "ghosts", "Confirm switches to ghosts mode");
  }

  // 7) StartMenu Options submenu (2P split screen & controller routing)
  {
    StartMenu m;
    m.configure({"skware"}, "skware", {}, "", true);
    m.open();
    // Main items: Resume(0), Restart(1), LevelSelect(2), Options(3), Record(4), Quit(5)
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Confirm);
    check(m.screen() == StartMenu::Screen::Options, "entered Options submenu");

    thps::OptionsView ov;
    ov.split_screen = true;
    ov.left_label = "KB + MOUSE";
    ov.right_label = "PAD 1";
    ov.detected_pads = 1;
    ov.sound_enabled = true;
    ov.new_moveset = true;
    auto lines = m.render_lines(false, 0.0, &ov);
    check(contains_substr(lines, "SPLIT SCREEN:  < ON (2P) >"), "Options renders split screen status");
    check(contains_substr(lines, "LEFT  (P1):    < KB + MOUSE >"), "Options renders P1 label");
    check(contains_substr(lines, "RIGHT (P2):    < PAD 1 >"), "Options renders P2 label");
    check(contains_substr(lines, "SOUND:         < ON >"), "Options renders Sound ON");
    check(contains_substr(lines, "NEW MOVESET:   < ON (MANUAL/REVERT/WALK) >"), "Options renders New Moveset ON");

    ov.sound_enabled = false;
    ov.new_moveset = false;
    auto lines_off = m.render_lines(false, 0.0, &ov);
    check(contains_substr(lines_off, "SOUND:         < OFF >"), "Options renders Sound OFF");
    check(contains_substr(lines_off, "NEW MOVESET:   < OFF (CLASSIC) >"), "Options renders New Moveset OFF");

    check(m.on_key(MenuKey::Confirm).kind == MenuActionKind::OptionToggleSplit, "row 0 toggles split screen");
    m.on_key(MenuKey::Down);
    MenuAction c1 = m.on_key(MenuKey::Right);
    check(c1.kind == MenuActionKind::OptionCycleP1 && c1.dir == 1, "row 1 Right cycles P1 +1");
    m.on_key(MenuKey::Down);
    MenuAction c2 = m.on_key(MenuKey::Left);
    check(c2.kind == MenuActionKind::OptionCycleP2 && c2.dir == -1, "row 2 Left cycles P2 -1");
    m.on_key(MenuKey::Down);
    check(m.on_key(MenuKey::Confirm).kind == MenuActionKind::OptionSwapSides, "row 3 swaps sides");
    m.on_key(MenuKey::Down);
    check(m.on_key(MenuKey::Confirm).kind == MenuActionKind::OptionPassPadToP2, "row 4 passes pad to P2");
    m.on_key(MenuKey::Down);
    check(m.on_key(MenuKey::Confirm).kind == MenuActionKind::OptionToggleSound, "row 5 Confirm toggles sound");
    check(m.on_key(MenuKey::Right).kind == MenuActionKind::OptionToggleSound, "row 5 Right toggles sound");
    m.on_key(MenuKey::Down);
    check(m.on_key(MenuKey::Confirm).kind == MenuActionKind::OptionToggleMoveset, "row 6 Confirm toggles moveset");
    check(m.on_key(MenuKey::Left).kind == MenuActionKind::OptionToggleMoveset, "row 6 Left toggles moveset");
    m.on_key(MenuKey::Down);
    m.on_key(MenuKey::Confirm);  // BACK
    check(m.screen() == StartMenu::Screen::Main, "row 7 BACK returns to Main");
  }

  // Portal Destination menu in BootModeMenu and StartMenu.
  {
    const auto modes = thps::build_mode_list({"paint", "portal"});
    thps::BootModeMenu bm;
    bm.configure(modes, {"skware", "skschl", "skmall"}, "skware", "portal");
    check(bm.selected_mode_id() == "portal", "boot menu selects portal");
    check(bm.selected_level() == "skware", "boot menu starts on skware");
    check(bm.selected_portal_dest() == "skschl", "boot menu picks distinct default portal dest");
    bm.on_key(MenuKey::CycleAltNext);
    check(bm.selected_portal_dest() == "skmall", "CycleAltNext advances portal dest");
    bm.on_key(MenuKey::CycleAltNext);
    check(bm.selected_portal_dest() == "skschl", "CycleAltNext skips starting level");
    const auto lines = bm.render_lines();
    bool has_link_line = false;
    for (const auto& l : lines)
      if (l.find("PORTAL LINK:") != std::string::npos) has_link_line = true;
    check(has_link_line, "boot menu renders PORTAL LINK row when portal mode is selected");
    thps::BootAction ba = bm.on_key(MenuKey::Confirm);
    check(ba.kind == thps::BootActionKind::Start && ba.portal_dest == "skschl", "BootAction carries portal_dest");

    StartMenu sm;
    sm.configure({"skware", "skschl", "skmall"}, "skware", modes, "portal", true);
    sm.set_portal_dest("skschl");
    sm.open();
    // Main items in portal mode: Resume(0), Restart(1), LevelSelect(2), PortalDest(3), ModeSelect(4), Options(5), Record(6), Quit(7).
    sm.on_key(MenuKey::Down);
    sm.on_key(MenuKey::Down);
    sm.on_key(MenuKey::Down);
    sm.on_key(MenuKey::Confirm);
    check(sm.screen() == StartMenu::Screen::PortalDestSelect, "row 3 opens PortalDestSelect in portal mode");
    // Cursor starts synced to skschl (index 1); move to skmall (index 2) and confirm.
    sm.on_key(MenuKey::Down);
    MenuAction act = sm.on_key(MenuKey::Confirm);
    check(act.kind == MenuActionKind::SetPortalDest && act.level == "skmall", "confirming portal dest emits SetPortalDest");
    check(!sm.is_open(), "picking portal dest closes pause menu");
  }

  // Ghost Model Swap (Translucent <-> Regular Tony Hawk) in BootModeMenu and StartMenu.
  {
    const auto modes = thps::build_mode_list({"ghosts", "paint"});
    thps::BootModeMenu bm;
    bm.configure(modes, {"skware", "skschl"}, "skware", "ghosts", {}, false);
    check(bm.selected_mode_id() == "ghosts", "boot menu selects ghosts");
    check(!bm.selected_ghost_regular_model(), "ghost model defaults to translucent");
    check(contains_substr(bm.render_lines(), "GHOST MODEL: < TRANSLUCENT >"), "boot menu shows translucent ghost model");
    bm.on_key(MenuKey::CycleAltNext);
    check(bm.selected_ghost_regular_model(), "CycleAltNext swaps to regular Tony Hawk model");
    check(contains_substr(bm.render_lines(), "GHOST MODEL: < TONY HAWK >"), "boot menu shows Tony Hawk ghost model");
    thps::BootAction ba = bm.on_key(MenuKey::Confirm);
    check(ba.kind == thps::BootActionKind::Start && ba.ghost_regular_model, "BootAction carries ghost_regular_model");

    StartMenu sm;
    sm.configure({"skware", "skschl"}, "skware", modes, "ghosts", true);
    sm.set_ghost_regular_model(false);
    sm.open();
    // Main items in ghosts mode: Resume(0), Restart(1), LevelSelect(2), GhostModel(3), ModeSelect(4)...
    sm.on_key(MenuKey::Down);
    sm.on_key(MenuKey::Down);
    sm.on_key(MenuKey::Down);
    check(contains_substr(sm.render_lines(false, 0.0), "> GHOST MODEL: < TRANSLUCENT >"), "pause menu highlights ghost model row");
    MenuAction a1 = sm.on_key(MenuKey::Confirm);
    check(a1.kind == MenuActionKind::ToggleGhostModel, "Confirm on GhostModel emits ToggleGhostModel");
    MenuAction a2 = sm.on_key(MenuKey::Right);
    check(a2.kind == MenuActionKind::ToggleGhostModel, "Right on GhostModel emits ToggleGhostModel");
    sm.set_ghost_regular_model(true);
    check(contains_substr(sm.render_lines(false, 0.0), "> GHOST MODEL: < TONY HAWK >"), "pause menu reflects Tony Hawk model");
  }

  // Powerwash Level Locks (50% clean unlocks next) + "Break Lock" confirmation in BootModeMenu & StartMenu.
  {
    thps::PowerwashLockProgress locks;
    locks.init({"skware", "skschl", "skmall"});
    check(locks.is_unlocked(0), "Powerwash level 0 (skware) starts unlocked");
    check(!locks.is_unlocked(1) && !locks.is_unlocked(2), "Powerwash levels 1+ start locked");

    std::string unlocked_name;
    check(!locks.report_clean_percent("skware", 49, &unlocked_name), "49% clean does not unlock next level yet");
    check(!locks.is_unlocked(1), "skschl still locked at 49%");
    check(locks.report_clean_percent("skware", 50, &unlocked_name), "50% clean unlocks next level!");
    check(unlocked_name == "skschl" && locks.is_unlocked(1) && !locks.is_unlocked(2),
          "50% on skware unlocks skschl while skmall stays locked");

    const auto modes = thps::build_mode_list({"paint", "powerwash"});
    thps::BootModeMenu bm;
    bm.configure(modes, {"skware", "skschl", "skmall"}, "skware", "powerwash");
    bm.set_powerwash_locks(&locks);
    bm.on_key(MenuKey::Right);  // skschl (unlocked)
    check(contains_substr(bm.render_lines(), "[UNLOCKED]"), "BootModeMenu marks unlocked Powerwash level");
    bm.on_key(MenuKey::Right);  // skmall (locked)
    check(contains_substr(bm.render_lines(), "[LOCKED]"), "BootModeMenu marks locked Powerwash level");

    // Confirm on locked level opens Break Lock prompt instead of starting immediately.
    thps::BootAction a_lock = bm.on_key(MenuKey::Confirm);
    check(a_lock.kind == thps::BootActionKind::None && bm.is_break_lock_prompt(),
          "Confirm on locked BootModeMenu level opens Break Lock confirm");
    check(contains_substr(bm.render_lines(), "YES - BREAK LOCK & PLAY"), "Break Lock prompt renders YES option");
    // Cancel returns cleanly.
    bm.on_key(MenuKey::Down);  // NO
    thps::BootAction a_no = bm.on_key(MenuKey::Confirm);
    check(a_no.kind == thps::BootActionKind::None && !bm.is_break_lock_prompt(), "NO cancels Break Lock prompt");
    // Open again and confirm YES -> breaks lock and enters!
    bm.on_key(MenuKey::Confirm);
    thps::BootAction a_yes = bm.on_key(MenuKey::Confirm);
    check(a_yes.kind == thps::BootActionKind::Start && a_yes.level == "skmall" && a_yes.broke_lock,
          "YES on Break Lock starts locked level with broke_lock=true");

    // Pause StartMenu Level Select shows [LOCKED] and opens BreakLockConfirm screen.
    StartMenu sm;
    sm.configure({"skware", "skschl", "skmall"}, "skware", modes, "powerwash", true);
    sm.set_powerwash_locks(&locks);
    sm.open();
    sm.on_key(MenuKey::Down);  // Restart
    sm.on_key(MenuKey::Down);  // Level Select
    sm.on_key(MenuKey::Confirm);
    check(sm.screen() == StartMenu::Screen::LevelSelect, "entered LevelSelect in Powerwash");
    check(contains_substr(sm.render_lines(false, 0.0), "SKMALL  [LOCKED]"), "LevelSelect shows [LOCKED] on skmall");
    sm.on_key(MenuKey::Down);  // skschl
    sm.on_key(MenuKey::Down);  // skmall (locked)
    MenuAction ma_lock = sm.on_key(MenuKey::Confirm);
    check(ma_lock.kind == MenuActionKind::None && sm.screen() == StartMenu::Screen::BreakLockConfirm,
          "Confirm on locked level in StartMenu opens BreakLockConfirm");
    check(contains_substr(sm.render_lines(false, 0.0), "YES - BREAK LOCK & ENTER"),
          "StartMenu BreakLockConfirm shows YES option");
    MenuAction ma_yes = sm.on_key(MenuKey::Confirm);
    check(ma_yes.kind == MenuActionKind::SwitchLevel && ma_yes.level == "skmall" && ma_yes.broke_lock,
          "Confirming YES emits SwitchLevel with broke_lock=true");
  }

  // 11) Warehouse + ("warehouse+") appears as a distinct level from regular Warehouse ("skware") and displays "WAREHOUSE +"
  {
    const auto modes = thps::build_mode_list({"paint"});
    thps::BootModeMenu bm;
    bm.configure(modes, {"skschl", "skware", "warehouse+"}, "warehouse+");
    check(bm.selected_level() == "warehouse+", "BootModeMenu selects warehouse+ distinctly from skware");
    check(contains_substr(bm.render_lines(), "LEVEL: < WAREHOUSE + >"), "BootModeMenu displays WAREHOUSE +");
    bm.on_key(MenuKey::Left);
    check(bm.selected_level() == "skware", "Left from warehouse+ selects classic skware");

    StartMenu sm;
    sm.configure({"skschl", "skware", "warehouse+"}, "warehouse+", modes, "none", true);
    sm.open();
    check(contains_substr(sm.render_lines(false, 0.0), "LEVEL: WAREHOUSE +"), "StartMenu header displays WAREHOUSE +");
    sm.on_key(MenuKey::Down);  // Restart
    sm.on_key(MenuKey::Down);  // Level Select
    sm.on_key(MenuKey::Confirm);
    check(sm.level_cursor() == 2, "LevelSelect pre-selects warehouse+");
    check(contains_substr(sm.render_lines(false, 0.0), "> WAREHOUSE +  [CURRENT]"), "LevelSelect highlights WAREHOUSE +");
  }

  if (failures > 0) {
    std::fprintf(stderr, "start_menu_headless: %d failure(s)\n", failures);
    return 1;
  }
  std::puts("start_menu_headless OK");
  return 0;
}
