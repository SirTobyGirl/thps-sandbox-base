#include "start_menu.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <utility>

namespace thps {
namespace {

std::string to_upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

std::string to_lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string format_time(double seconds) {
  const int total = std::max(0, static_cast<int>(seconds));
  char buf[24];
  std::snprintf(buf, sizeof buf, "%d:%02d", total / 60, total % 60);
  return buf;
}

std::string mode_description(const std::string& id) {
  if (id == "figure8") return "PLANET FIGURE-8 GRAVITY";
  if (id == "ghosts") return "30S LOOPING CLONES";
  if (id == "paint") return "POUR FLUID PAINT";
  if (id == "portal") return "BLUE / ORANGE PORTALS";
  if (id == "powerwash") return "CLEAN DIRTY RAMPS";
  if (id == "tonyverse") return "MIRRORED GRAVITY FLIP";
  return "EXPERIMENT MODE";
}

std::string pad_right(const std::string& s, size_t width) {
  if (s.size() >= width) return s;
  return s + std::string(width - s.size(), ' ');
}

}  // namespace

std::vector<ModeEntry> build_mode_list(const std::vector<std::string>& registered_experiments) {
  std::vector<ModeEntry> modes;
  modes.push_back({"none", "CLASSIC", "FREE SKATE"});

  std::vector<std::string> sorted = registered_experiments;
  std::sort(sorted.begin(), sorted.end());
  sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
  for (const std::string& raw : sorted) {
    const std::string id = to_lower(raw);
    if (id.empty() || id == "none") continue;
    modes.push_back({id, to_upper(id), mode_description(id)});
  }
  return modes;
}

void BootModeMenu::configure(std::vector<ModeEntry> modes, std::vector<std::string> levels,
                             std::string initial_level, std::string initial_mode,
                             std::string initial_portal_dest, bool initial_ghost_regular) {
  modes_ = std::move(modes);
  if (modes_.empty()) modes_.push_back({"none", "CLASSIC", "FREE SKATE"});
  levels_ = std::move(levels);
  fallback_level_ = std::move(initial_level);
  ghost_regular_model_ = initial_ghost_regular;

  mode_cursor_ = 0;
  const std::string want_mode = to_lower(initial_mode);
  for (size_t i = 0; i < modes_.size(); ++i) {
    if (modes_[i].id == want_mode) {
      mode_cursor_ = i;
      break;
    }
  }

  level_cursor_ = 0;
  const std::string want_lvl = to_lower(fallback_level_);
  const std::string alias_lvl = (want_lvl == "warehouse") ? "skware" : want_lvl;
  for (size_t i = 0; i < levels_.size(); ++i) {
    const std::string l = to_lower(levels_[i]);
    if (l == want_lvl || l == alias_lvl) {
      level_cursor_ = i;
      break;
    }
  }

  portal_dest_cursor_ = levels_.size() > 1 ? (level_cursor_ + 1) % levels_.size() : 0;
  if (!initial_portal_dest.empty()) {
    const std::string want_dest = to_lower(initial_portal_dest);
    const std::string alias_dest = (want_dest == "warehouse") ? "skware" : want_dest;
    for (size_t i = 0; i < levels_.size(); ++i) {
      const std::string l = to_lower(levels_[i]);
      if (l == want_dest || l == alias_dest) {
        portal_dest_cursor_ = i;
        break;
      }
    }
  }
  ensure_distinct_portal_dest(1);
}

void BootModeMenu::ensure_distinct_portal_dest(int dir) {
  if (levels_.size() <= 1) {
    portal_dest_cursor_ = 0;
    return;
  }
  portal_dest_cursor_ %= levels_.size();
  if (portal_dest_cursor_ == level_cursor_) {
    portal_dest_cursor_ = (portal_dest_cursor_ + (dir >= 0 ? 1 : levels_.size() - 1)) % levels_.size();
  }
}

std::string BootModeMenu::selected_mode_id() const {
  if (modes_.empty()) return "none";
  return modes_[mode_cursor_ % modes_.size()].id;
}

std::string BootModeMenu::selected_level() const {
  if (!levels_.empty()) return levels_[level_cursor_ % levels_.size()];
  return fallback_level_;
}

std::string BootModeMenu::selected_portal_dest() const {
  if (levels_.size() > 1) return levels_[portal_dest_cursor_ % levels_.size()];
  return {};
}

BootAction BootModeMenu::on_key(MenuKey key) {
  const size_t n_modes = modes_.size();
  if (n_modes == 0) return {};
  if (mode_cursor_ >= n_modes) mode_cursor_ = 0;

  switch (key) {
    case MenuKey::Up:
      mode_cursor_ = (mode_cursor_ + n_modes - 1) % n_modes;
      return {};
    case MenuKey::Down:
      mode_cursor_ = (mode_cursor_ + 1) % n_modes;
      return {};
    case MenuKey::Left:
      if (!levels_.empty()) {
        level_cursor_ = (level_cursor_ + levels_.size() - 1) % levels_.size();
        ensure_distinct_portal_dest(1);
      }
      return {};
    case MenuKey::Right:
      if (!levels_.empty()) {
        level_cursor_ = (level_cursor_ + 1) % levels_.size();
        ensure_distinct_portal_dest(1);
      }
      return {};
    case MenuKey::CycleAltPrev:
      if (selected_mode_id() == "ghosts") {
        ghost_regular_model_ = !ghost_regular_model_;
      } else if (levels_.size() > 1) {
        portal_dest_cursor_ = (portal_dest_cursor_ + levels_.size() - 1) % levels_.size();
        ensure_distinct_portal_dest(-1);
      }
      return {};
    case MenuKey::CycleAltNext:
      if (selected_mode_id() == "ghosts") {
        ghost_regular_model_ = !ghost_regular_model_;
      } else if (levels_.size() > 1) {
        portal_dest_cursor_ = (portal_dest_cursor_ + 1) % levels_.size();
        ensure_distinct_portal_dest(1);
      }
      return {};
    case MenuKey::Confirm:
    case MenuKey::Toggle:
      return {BootActionKind::Start, selected_mode_id(), selected_level(), selected_portal_dest(), ghost_regular_model_};
    case MenuKey::Back:
      return {BootActionKind::Quit, {}, {}, {}, false};
  }
  return {};
}

std::vector<std::string> BootModeMenu::render_lines() const {
  std::vector<std::string> out;
  out.push_back("=== THPS SANDBOX ===");
  out.push_back("SELECT GAME MODE");
  out.push_back("");

  size_t label_w = 10;
  for (const auto& m : modes_) label_w = std::max(label_w, m.label.size());

  for (size_t i = 0; i < modes_.size(); ++i) {
    const std::string pfx = (i == mode_cursor_) ? "> " : "  ";
    out.push_back(pfx + pad_right(modes_[i].label, label_w) + "  - " + modes_[i].desc);
  }

  out.push_back("");
  const std::string lvl = selected_level();
  if (!levels_.empty()) {
    out.push_back("LEVEL: < " + to_upper(lvl) + " >  (" + std::to_string(level_cursor_ + 1) + "/" +
                  std::to_string(levels_.size()) + ")");
  } else if (!lvl.empty()) {
    out.push_back("LEVEL: " + to_upper(lvl));
  }
  const bool portal_selected = (selected_mode_id() == "portal");
  if (portal_selected && levels_.size() > 1) {
    out.push_back("PORTAL LINK: < " + to_upper(selected_portal_dest()) + " >  (Q/E OR L1/R1)");
  }
  if (selected_mode_id() == "ghosts") {
    out.push_back(std::string("GHOST MODEL: < ") + (ghost_regular_model_ ? "TONY HAWK" : "TRANSLUCENT") +
                  " >  (Q/E OR L1/R1)");
  }
  out.push_back("");
  if (levels_.size() > 1) {
    out.push_back("UP/DOWN MODE   LEFT/RIGHT LEVEL");
  } else {
    out.push_back("UP/DOWN MODE");
  }
  out.push_back("ENTER / A PLAY   ESC / B QUIT");
  return out;
}

// ---- StartMenu ----

void StartMenu::configure(std::vector<std::string> levels, std::string current_level, bool has_restart) {
  configure(std::move(levels), std::move(current_level), {}, {}, has_restart);
}

void StartMenu::configure(std::vector<std::string> levels, std::string current_level,
                          std::vector<ModeEntry> modes, std::string current_mode, bool has_restart) {
  levels_ = std::move(levels);
  current_level_ = std::move(current_level);
  modes_ = std::move(modes);
  current_mode_ = to_lower(std::move(current_mode));
  has_restart_ = has_restart;
  main_cursor_ = 0;
  sync_level_cursor();
  sync_portal_dest_cursor();
  sync_mode_cursor();
}

void StartMenu::set_current_level(std::string level) {
  current_level_ = std::move(level);
  sync_level_cursor();
}

void StartMenu::set_portal_dest(std::string level) {
  portal_dest_ = std::move(level);
  sync_portal_dest_cursor();
}

void StartMenu::open() {
  open_ = true;
  screen_ = Screen::Main;
  main_cursor_ = 0;
  sync_level_cursor();
  sync_portal_dest_cursor();
  sync_mode_cursor();
}

void StartMenu::close() {
  open_ = false;
  screen_ = Screen::Main;
  status_.clear();
}

std::vector<StartMenu::MainItem> StartMenu::main_items() const {
  std::vector<MainItem> items;
  items.push_back(MainItem::Resume);
  if (has_restart_) items.push_back(MainItem::Restart);
  if (!levels_.empty()) items.push_back(MainItem::LevelSelect);
  if (current_mode_ == "portal" && levels_.size() > 1) items.push_back(MainItem::PortalDest);
  if (current_mode_ == "ghosts") items.push_back(MainItem::GhostModel);
  if (!modes_.empty()) items.push_back(MainItem::ModeSelect);
  if (has_restart_) items.push_back(MainItem::Options);  // 2P split screen & controller routing in skate mode
  items.push_back(MainItem::Record);
  if (has_restart_) items.push_back(MainItem::VideoReplay);
  items.push_back(MainItem::Quit);
  return items;
}

void StartMenu::sync_level_cursor() {
  level_cursor_ = 0;
  const std::string want = to_lower(current_level_);
  const std::string alias = (want == "warehouse") ? "skware" : want;
  for (size_t i = 0; i < levels_.size(); ++i) {
    const std::string l = to_lower(levels_[i]);
    if (l == want || l == alias) {
      level_cursor_ = i;
      return;
    }
  }
}

void StartMenu::sync_portal_dest_cursor() {
  portal_dest_cursor_ = 0;
  const std::string want = to_lower(portal_dest_);
  const std::string alias = (want == "warehouse") ? "skware" : want;
  for (size_t i = 0; i < levels_.size(); ++i) {
    const std::string l = to_lower(levels_[i]);
    if (l == want || l == alias) {
      portal_dest_cursor_ = i;
      return;
    }
  }
}

void StartMenu::sync_mode_cursor() {
  mode_cursor_ = 0;
  for (size_t i = 0; i < modes_.size(); ++i) {
    if (modes_[i].id == current_mode_) {
      mode_cursor_ = i;
      return;
    }
  }
}

std::string StartMenu::current_mode_label() const {
  for (const auto& m : modes_) {
    if (m.id == current_mode_) return m.label;
  }
  return current_mode_.empty() ? "CUSTOM" : to_upper(current_mode_);
}

MenuAction StartMenu::on_key(MenuKey key) {
  if (key == MenuKey::Toggle) {
    if (open_) {
      close();
      return {MenuActionKind::Resume, {}, {}};
    }
    open();
    return {};
  }

  if (!open_) return {};

  if (screen_ == Screen::Main) {
    const auto items = main_items();
    const size_t n = items.size();
    if (n == 0) return {};
    if (main_cursor_ >= n) main_cursor_ = 0;

    switch (key) {
      case MenuKey::Up:
        main_cursor_ = (main_cursor_ + n - 1) % n;
        return {};
      case MenuKey::Down:
        main_cursor_ = (main_cursor_ + 1) % n;
        return {};
      case MenuKey::Back:
        close();
        return {MenuActionKind::Resume, {}, {}};
      case MenuKey::Confirm:
        switch (items[main_cursor_]) {
          case MainItem::Resume:
            close();
            return {MenuActionKind::Resume, {}, {}};
          case MainItem::Restart:
            close();
            return {MenuActionKind::Restart, {}, {}};
          case MainItem::LevelSelect:
            screen_ = Screen::LevelSelect;
            sync_level_cursor();
            return {};
          case MainItem::PortalDest:
            screen_ = Screen::PortalDestSelect;
            sync_portal_dest_cursor();
            return {};
          case MainItem::GhostModel:
            return {MenuActionKind::ToggleGhostModel, {}, {}};
          case MainItem::ModeSelect:
            screen_ = Screen::ModeSelect;
            sync_mode_cursor();
            return {};
          case MainItem::Options:
            screen_ = Screen::Options;
            options_cursor_ = 0;
            return {};
          case MainItem::Record:
            return {MenuActionKind::ToggleRecord, {}, {}};
          case MainItem::VideoReplay:
            close();
            return {MenuActionKind::VideoReplay, {}, {}};
          case MainItem::Quit:
            close();
            return {MenuActionKind::Quit, {}, {}};
        }
        return {};
      case MenuKey::Left:
      case MenuKey::Right:
        if (items[main_cursor_] == MainItem::GhostModel) {
          return {MenuActionKind::ToggleGhostModel, {}, {}};
        }
        return {};
      case MenuKey::CycleAltPrev:
      case MenuKey::CycleAltNext:
      case MenuKey::Toggle:
        return {};
    }
  } else if (screen_ == Screen::LevelSelect) {
    const size_t n = levels_.size() + 1;
    if (level_cursor_ >= n) level_cursor_ = 0;

    switch (key) {
      case MenuKey::Up:
        level_cursor_ = (level_cursor_ + n - 1) % n;
        return {};
      case MenuKey::Down:
        level_cursor_ = (level_cursor_ + 1) % n;
        return {};
      case MenuKey::Back:
        screen_ = Screen::Main;
        return {};
      case MenuKey::Confirm:
        if (level_cursor_ < levels_.size()) {
          const std::string chosen = levels_[level_cursor_];
          close();
          return {MenuActionKind::SwitchLevel, chosen, {}};
        }
        screen_ = Screen::Main;
        return {};
      case MenuKey::Left:
      case MenuKey::Right:
      case MenuKey::CycleAltPrev:
      case MenuKey::CycleAltNext:
      case MenuKey::Toggle:
        return {};
    }
  } else if (screen_ == Screen::PortalDestSelect) {
    const size_t n = levels_.size() + 1;
    if (portal_dest_cursor_ >= n) portal_dest_cursor_ = 0;

    switch (key) {
      case MenuKey::Up:
        portal_dest_cursor_ = (portal_dest_cursor_ + n - 1) % n;
        return {};
      case MenuKey::Down:
        portal_dest_cursor_ = (portal_dest_cursor_ + 1) % n;
        return {};
      case MenuKey::Back:
        screen_ = Screen::Main;
        return {};
      case MenuKey::Confirm:
        if (portal_dest_cursor_ < levels_.size()) {
          const std::string chosen = levels_[portal_dest_cursor_];
          const std::string cur_l = to_lower(current_level_);
          const std::string cur_alias = (cur_l == "warehouse") ? "skware" : cur_l;
          const std::string ch_l = to_lower(chosen);
          if (ch_l == cur_l || ch_l == cur_alias) {
            status_ = "pick a different level";
            return {};
          }
          close();
          return {MenuActionKind::SetPortalDest, chosen, {}};
        }
        screen_ = Screen::Main;
        return {};
      case MenuKey::Left:
      case MenuKey::Right:
      case MenuKey::CycleAltPrev:
      case MenuKey::CycleAltNext:
      case MenuKey::Toggle:
        return {};
    }
  } else if (screen_ == Screen::ModeSelect) {
    // ModeSelect submenu: `modes_.size()` entries followed by BACK.
    const size_t n = modes_.size() + 1;
    if (mode_cursor_ >= n) mode_cursor_ = 0;

    switch (key) {
      case MenuKey::Up:
        mode_cursor_ = (mode_cursor_ + n - 1) % n;
        return {};
      case MenuKey::Down:
        mode_cursor_ = (mode_cursor_ + 1) % n;
        return {};
      case MenuKey::Back:
        screen_ = Screen::Main;
        return {};
      case MenuKey::Confirm:
        if (mode_cursor_ < modes_.size()) {
          const std::string chosen = modes_[mode_cursor_].id;
          close();
          return {MenuActionKind::SwitchMode, {}, chosen, 1};
        }
        screen_ = Screen::Main;
        return {};
      case MenuKey::Left:
      case MenuKey::Right:
      case MenuKey::CycleAltPrev:
      case MenuKey::CycleAltNext:
      case MenuKey::Toggle:
        return {};
    }
  } else {
    // Options submenu:
    // 0: SPLIT SCREEN (ON/OFF)
    // 1: LEFT (P1) INPUT
    // 2: RIGHT (P2) INPUT
    // 3: SWAP SIDES (P1 <-> P2)
    // 4: PASS PAD TO P2 (KB / PAD)
    // 5: SOUND (ON/OFF)
    // 6: NEW MOVESET (ON/OFF)
    // 7: BACK
    constexpr size_t kOptCount = 8;
    if (options_cursor_ >= kOptCount) options_cursor_ = 0;
    switch (key) {
      case MenuKey::Up:
        options_cursor_ = (options_cursor_ + kOptCount - 1) % kOptCount;
        return {};
      case MenuKey::Down:
        options_cursor_ = (options_cursor_ + 1) % kOptCount;
        return {};
      case MenuKey::Back:
        screen_ = Screen::Main;
        return {};
      case MenuKey::Left:
      case MenuKey::Right: {
        const int dir = (key == MenuKey::Right) ? 1 : -1;
        if (options_cursor_ == 0) return {MenuActionKind::OptionToggleSplit, {}, {}, dir};
        if (options_cursor_ == 1) return {MenuActionKind::OptionCycleP1, {}, {}, dir};
        if (options_cursor_ == 2) return {MenuActionKind::OptionCycleP2, {}, {}, dir};
        if (options_cursor_ == 5) return {MenuActionKind::OptionToggleSound, {}, {}, dir};
        if (options_cursor_ == 6) return {MenuActionKind::OptionToggleMoveset, {}, {}, dir};
        return {};
      }
      case MenuKey::Confirm:
        switch (options_cursor_) {
          case 0: return {MenuActionKind::OptionToggleSplit, {}, {}, 1};
          case 1: return {MenuActionKind::OptionCycleP1, {}, {}, 1};
          case 2: return {MenuActionKind::OptionCycleP2, {}, {}, 1};
          case 3: return {MenuActionKind::OptionSwapSides, {}, {}, 1};
          case 4: return {MenuActionKind::OptionPassPadToP2, {}, {}, 1};
          case 5: return {MenuActionKind::OptionToggleSound, {}, {}, 1};
          case 6: return {MenuActionKind::OptionToggleMoveset, {}, {}, 1};
          default:
            screen_ = Screen::Main;
            return {};
        }
      case MenuKey::CycleAltPrev:
      case MenuKey::CycleAltNext:
      case MenuKey::Toggle:
        return {};
    }
  }
  return {};
}

std::vector<std::string> StartMenu::render_lines(bool recording, double rec_seconds, const OptionsView* opts) const {
  if (!open_) return {};
  std::vector<std::string> out;

  if (screen_ == Screen::Main) {
    out.push_back("=== START MENU ===");
    if (!current_level_.empty()) {
      std::string hdr = "LEVEL: " + to_upper(current_level_);
      if (!modes_.empty()) hdr += "  |  MODE: " + current_mode_label();
      out.push_back(std::move(hdr));
    }
    out.push_back("");

    const auto items = main_items();
    for (size_t i = 0; i < items.size(); ++i) {
      const std::string pfx = (i == main_cursor_) ? "> " : "  ";
      switch (items[i]) {
        case MainItem::Resume:
          out.push_back(pfx + "RESUME");
          break;
        case MainItem::Restart:
          out.push_back(pfx + "RESTART LEVEL");
          break;
        case MainItem::LevelSelect:
          out.push_back(pfx + "LEVEL SELECT (" + std::to_string(levels_.size()) + ")");
          break;
        case MainItem::PortalDest:
          out.push_back(pfx + "PORTAL LINK (" + (portal_dest_.empty() ? "NONE" : to_upper(portal_dest_)) + ")");
          break;
        case MainItem::GhostModel:
          out.push_back(pfx + std::string("GHOST MODEL: < ") + (ghost_regular_model_ ? "TONY HAWK" : "TRANSLUCENT") + " >");
          break;
        case MainItem::ModeSelect:
          out.push_back(pfx + "GAME MODE (" + current_mode_label() + ")");
          break;
        case MainItem::Options:
          out.push_back(pfx + "OPTIONS (SOUND / MOVESET / 2P)");
          break;
        case MainItem::Record:
          if (recording) {
            out.push_back(pfx + "STOP RECORDING (" + format_time(rec_seconds) + ")");
          } else {
            out.push_back(pfx + "RECORD GAMEPLAY (F9)");
          }
          break;
        case MainItem::VideoReplay:
          out.push_back(pfx + "VIDEO REPLAY");
          break;
        case MainItem::Quit:
          out.push_back(pfx + "QUIT");
          break;
      }
    }

    if (!status_.empty()) {
      out.push_back("");
      out.push_back(to_upper(status_));
    }
    out.push_back("");
    out.push_back("UP/DOWN MOVE   ENTER SELECT   ESC RESUME");
    return out;
  }

  if (screen_ == Screen::LevelSelect) {
    out.push_back("=== LEVEL SELECT ===");
    out.push_back("");

    const size_t total = levels_.size();
    const size_t window = std::min(total, kMaxVisibleLevels);
    size_t first = 0;
    if (total > window) {
      const size_t focus = std::min(level_cursor_, total - 1);
      if (focus >= window / 2) {
        first = std::min(focus - window / 2, total - window);
      }
    }
    const size_t last = first + window;

    if (first > 0) out.push_back("  ^ MORE ^");
    for (size_t i = first; i < last; ++i) {
      const std::string pfx = (i == level_cursor_) ? "> " : "  ";
      std::string row = pfx + to_upper(levels_[i]);
      if (levels_[i] == current_level_) row += "  [CURRENT]";
      out.push_back(std::move(row));
    }
    if (last < total) out.push_back("  v MORE v");

    out.push_back("");
    out.push_back(std::string(level_cursor_ == total ? "> " : "  ") + "BACK");
    out.push_back("");
    out.push_back("UP/DOWN MOVE   ENTER LOAD   ESC BACK");
    return out;
  }

  if (screen_ == Screen::PortalDestSelect) {
    out.push_back("=== PORTAL LINK DESTINATION ===");
    out.push_back("PRELOADS LEVEL FOR SEAMLESS PORTAL");
    out.push_back("");

    const size_t total = levels_.size();
    const size_t window = std::min(total, kMaxVisibleLevels);
    size_t first = 0;
    if (total > window) {
      const size_t focus = std::min(portal_dest_cursor_, total - 1);
      if (focus >= window / 2) {
        first = std::min(focus - window / 2, total - window);
      }
    }
    const size_t last = first + window;
    const std::string cur_l = to_lower(current_level_);
    const std::string cur_alias = (cur_l == "warehouse") ? "skware" : cur_l;
    const std::string dst_l = to_lower(portal_dest_);
    const std::string dst_alias = (dst_l == "warehouse") ? "skware" : dst_l;

    if (first > 0) out.push_back("  ^ MORE ^");
    for (size_t i = first; i < last; ++i) {
      const std::string pfx = (i == portal_dest_cursor_) ? "> " : "  ";
      const std::string l = to_lower(levels_[i]);
      std::string row = pfx + to_upper(levels_[i]);
      if (l == cur_l || l == cur_alias) row += "  [HERE]";
      else if (l == dst_l || l == dst_alias) row += "  [LINKED]";
      out.push_back(std::move(row));
    }
    if (last < total) out.push_back("  v MORE v");

    out.push_back("");
    out.push_back(std::string(portal_dest_cursor_ == total ? "> " : "  ") + "BACK");
    if (!status_.empty()) {
      out.push_back("");
      out.push_back(to_upper(status_));
    }
    out.push_back("");
    out.push_back("UP/DOWN MOVE   ENTER LINK   ESC BACK");
    return out;
  }

  if (screen_ == Screen::ModeSelect) {
    out.push_back("=== GAME MODE ===");
    out.push_back("");
    size_t label_w = 10;
    for (const auto& m : modes_) label_w = std::max(label_w, m.label.size());

    for (size_t i = 0; i < modes_.size(); ++i) {
      const std::string pfx = (i == mode_cursor_) ? "> " : "  ";
      std::string row = pfx + pad_right(modes_[i].label, label_w) + "  - " + modes_[i].desc;
      if (modes_[i].id == current_mode_) row += "  [CURRENT]";
      out.push_back(std::move(row));
    }
    out.push_back("");
    out.push_back(std::string(mode_cursor_ == modes_.size() ? "> " : "  ") + "BACK");
    out.push_back("");
    out.push_back("UP/DOWN MOVE   ENTER SWITCH   ESC BACK");
    return out;
  }

  // Options submenu (sound, moveset, 2P split screen & controller routing)
  const OptionsView def;
  const OptionsView& ov = opts ? *opts : def;
  out.push_back("=== OPTIONS ===");
  out.push_back("DETECTED PADS: " + std::to_string(ov.detected_pads) + "  (PRESS ANY BTN ON PAD 2 FOR 2P)");
  out.push_back("");

  auto row = [&](size_t idx, const std::string& text) {
    out.push_back(std::string(options_cursor_ == idx ? "> " : "  ") + text);
  };
  row(0, std::string("SPLIT SCREEN:  < ") + (ov.split_screen ? "ON (2P)" : "OFF (1P)") + " >");
  row(1, "LEFT  (P1):    < " + to_upper(ov.left_label) + " >");
  row(2, "RIGHT (P2):    < " + to_upper(ov.right_label) + " >");
  row(3, "SWAP SIDES (P1 <-> P2)");
  row(4, "PASS PAD TO P2 (P1 KB+MOUSE / P2 PAD)");
  row(5, std::string("SOUND:         < ") + (ov.sound_enabled ? "ON" : "OFF") + " >");
  row(6, std::string("NEW MOVESET:   < ") + (ov.new_moveset ? "ON (MANUAL/REVERT/WALK)" : "OFF (CLASSIC)") + " >");
  out.push_back("");
  row(7, "BACK");

  if (!status_.empty()) {
    out.push_back("");
    out.push_back(to_upper(status_));
  }
  out.push_back("");
  out.push_back("UP/DOWN MOVE   LEFT/RIGHT/ENTER CHANGE   ESC BACK");
  return out;
}

}  // namespace thps
