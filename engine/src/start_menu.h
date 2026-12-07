// Boot Game Mode Selector & in-game Start / Pause menu state machines for thps_viewer
// (no SDL/GL dependency; tested headless).
// - BootModeMenu: shown at startup so the player picks Classic or any registered experiment mode
//   (Ghosts, Paint, Portal, Powerwash, ...) and optionally cycles the starting level.
// - StartMenu: pause overlay (Esc / Start) with Resume, Restart Level, Level Select, Game Mode,
//   Start/Stop Gameplay Recording, and Quit, rendered into Renderer overlay panel 2 (centred).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace thps {

enum class MenuKey {
  Up,
  Down,
  Left,
  Right,
  CycleAltPrev,  // Q / L1: cycle secondary option (e.g. Portal destination level on Boot menu)
  CycleAltNext,  // E / R1: cycle secondary option
  Confirm,
  Back,
  Toggle,
};

struct ModeEntry {
  std::string id;     // "none" for Classic, or experiment name ("ghosts", "paint", "portal", "powerwash", ...)
  std::string label;  // uppercase display label
  std::string desc;   // short uppercase hint
};

// Builds the ordered list of playable game modes: Classic ("none") followed by sorted registered experiments.
std::vector<ModeEntry> build_mode_list(const std::vector<std::string>& registered_experiments);

enum class BootActionKind {
  None,
  Start,
  Quit,
};

// Powerwash mode level progression: level 0 starts unlocked, clearing >= 50% of level i unlocks i + 1,
// and players/testers can confirm "Break Lock" on any locked level to enter immediately.
struct PowerwashLockProgress {
  static constexpr int kUnlockThresholdPct = 50;
  std::vector<std::string> levels;
  std::vector<uint8_t> unlocked;
  std::vector<int> best_clean_pct;

  void init(const std::vector<std::string>& lvls);
  bool is_unlocked(size_t idx) const;
  bool is_unlocked_name(const std::string& level) const;
  int best_pct(size_t idx) const;
  bool report_clean_percent(const std::string& level, int clean_pct, std::string* unlocked_level_out = nullptr);
  void break_lock(size_t idx);
  void break_lock_name(const std::string& level);
};

struct BootAction {
  BootActionKind kind = BootActionKind::None;
  std::string mode_id;
  std::string level;
  std::string portal_dest;  // destination level for Portal mode's spawn level-link portal
  bool ghost_regular_model = false;
  bool broke_lock = false;
};

class BootModeMenu {
 public:
  void configure(std::vector<ModeEntry> modes, std::vector<std::string> levels,
                 std::string initial_level, std::string initial_mode = "none",
                 std::string initial_portal_dest = {}, bool initial_ghost_regular = false);
  void set_powerwash_locks(const PowerwashLockProgress* locks) { pw_locks_ = locks; }

  size_t mode_cursor() const { return mode_cursor_; }
  size_t level_cursor() const { return level_cursor_; }
  size_t portal_dest_cursor() const { return portal_dest_cursor_; }
  bool is_break_lock_prompt() const { return break_lock_prompt_; }
  std::string selected_mode_id() const;
  std::string selected_level() const;
  std::string selected_portal_dest() const;
  bool selected_ghost_regular_model() const { return ghost_regular_model_; }

  BootAction on_key(MenuKey key);
  std::vector<std::string> render_lines() const;

 private:
  void ensure_distinct_portal_dest(int dir = 1);
  bool is_selected_level_locked() const;
  std::vector<ModeEntry> modes_;
  std::vector<std::string> levels_;
  std::string fallback_level_;
  const PowerwashLockProgress* pw_locks_ = nullptr;
  size_t mode_cursor_ = 0;
  size_t level_cursor_ = 0;
  size_t portal_dest_cursor_ = 0;
  bool ghost_regular_model_ = false;
  bool break_lock_prompt_ = false;
  size_t break_lock_cursor_ = 0;
};

enum class MenuActionKind {
  None,
  Resume,
  Restart,
  ToggleRecord,
  VideoReplay,
  SwitchLevel,
  SetPortalDest,
  ToggleGhostModel,
  SwitchMode,
  OptionToggleSplit,
  OptionCycleP1,
  OptionCycleP2,
  OptionSwapSides,
  OptionPassPadToP2,
  OptionToggleSound,
  OptionToggleMoveset,
  Quit,
};

struct MenuAction {
  MenuActionKind kind = MenuActionKind::None;
  std::string level;  // set when kind == SwitchLevel
  std::string mode;   // set when kind == SwitchMode ("none" or experiment name)
  int dir = 1;        // +1 / -1 for OptionCycleP1 / OptionCycleP2
  bool broke_lock = false;
};

struct OptionsView {
  bool split_screen = false;
  std::string left_label = "KB + MOUSE";
  std::string right_label = "NONE";
  size_t detected_pads = 0;
  bool sound_enabled = true;
  bool new_moveset = true;
};

class StartMenu {
 public:
  static constexpr size_t kMaxVisibleLevels = 10;

  enum class Screen { Main, LevelSelect, BreakLockConfirm, PortalDestSelect, ModeSelect, Options };

  void configure(std::vector<std::string> levels, std::string current_level, bool has_restart);
  void configure(std::vector<std::string> levels, std::string current_level,
                 std::vector<ModeEntry> modes, std::string current_mode, bool has_restart);
  void set_current_level(std::string level);
  void set_portal_dest(std::string level);
  void set_powerwash_locks(const PowerwashLockProgress* locks) { pw_locks_ = locks; }
  const std::string& portal_dest() const { return portal_dest_; }
  void set_ghost_regular_model(bool regular) { ghost_regular_model_ = regular; }
  bool ghost_regular_model() const { return ghost_regular_model_; }

  bool is_open() const { return open_; }
  Screen screen() const { return screen_; }
  size_t main_cursor() const { return main_cursor_; }
  size_t level_cursor() const { return level_cursor_; }
  size_t portal_dest_cursor() const { return portal_dest_cursor_; }
  size_t mode_cursor() const { return mode_cursor_; }
  size_t options_cursor() const { return options_cursor_; }
  const std::string& status() const { return status_; }

  void open();
  void close();
  void set_status(std::string msg) { status_ = std::move(msg); }
  void clear_status() { status_.clear(); }

  MenuAction on_key(MenuKey key);

  // Builds the lines to show in Renderer overlay panel 2 (empty when closed).
  std::vector<std::string> render_lines(bool recording, double rec_seconds, const OptionsView* opts = nullptr) const;

 private:
  enum class MainItem { Resume, Restart, LevelSelect, PortalDest, GhostModel, ModeSelect, Options, Record, VideoReplay, Quit };

  std::vector<MainItem> main_items() const;
  void sync_level_cursor();
  void sync_portal_dest_cursor();
  void sync_mode_cursor();
  std::string current_mode_label() const;
  bool is_level_locked(size_t idx) const;

  bool open_ = false;
  Screen screen_ = Screen::Main;
  std::vector<std::string> levels_;
  std::string current_level_;
  std::string portal_dest_;
  std::vector<ModeEntry> modes_;
  std::string current_mode_;
  const PowerwashLockProgress* pw_locks_ = nullptr;
  bool has_restart_ = false;
  bool ghost_regular_model_ = false;
  size_t main_cursor_ = 0;
  size_t level_cursor_ = 0;
  size_t break_lock_level_ = 0;
  size_t break_lock_cursor_ = 0;
  size_t portal_dest_cursor_ = 0;
  size_t mode_cursor_ = 0;
  size_t options_cursor_ = 0;
  std::string status_;
};

}  // namespace thps
