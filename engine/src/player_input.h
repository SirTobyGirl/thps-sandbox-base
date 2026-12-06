// Multi-controller input routing for 1-player and 2-player split screen (no SDL/GL; unit-tested headless).
// - Pressing any button on a second (unassigned) gamepad automatically activates 2-player split screen
//   and assigns that gamepad to Player 2 (right half).
// - Supports changing which detected pad drives Left (P1) or Right (P2), swapping sides, or passing the
//   controller to Player 2 while Player 1 uses keyboard & mouse.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace thps {

enum class InputKind {
  None,
  Keyboard,
  Pad,
  KeyboardAndPad,
};

struct PlayerBinding {
  InputKind kind = InputKind::None;
  uint32_t pad_id = 0;

  bool uses_keyboard() const { return kind == InputKind::Keyboard || kind == InputKind::KeyboardAndPad; }
  bool uses_pad(uint32_t id) const { return (kind == InputKind::Pad || kind == InputKind::KeyboardAndPad) && pad_id == id; }
  bool has_pad() const { return kind == InputKind::Pad || kind == InputKind::KeyboardAndPad; }
  bool operator==(const PlayerBinding& o) const { return kind == o.kind && (!has_pad() || pad_id == o.pad_id); }
  bool operator!=(const PlayerBinding& o) const { return !(*this == o); }
};

struct PadInfo {
  uint32_t id = 0;
  std::string name;
};

class PlayerInputRouter {
 public:
  PlayerInputRouter() {
    bindings_[0] = {InputKind::Keyboard, 0};
    bindings_[1] = {InputKind::None, 0};
  }

  bool split_screen() const { return split_screen_; }
  const PlayerBinding& binding(int player) const { return bindings_[player == 1 ? 1 : 0]; }
  const std::vector<PadInfo>& pads() const { return pads_; }

  void on_pad_added(uint32_t id, std::string name) {
    for (auto& p : pads_) {
      if (p.id == id) {
        p.name = std::move(name);
        return;
      }
    }
    pads_.push_back({id, std::move(name)});
    if (!split_screen_) {
      if (bindings_[0].kind == InputKind::Keyboard) {
        bindings_[0] = {InputKind::KeyboardAndPad, id};
      }
    } else if (bindings_[1].kind == InputKind::None && !bindings_[0].uses_pad(id)) {
      bindings_[1] = {InputKind::Pad, id};
    }
  }

  void on_pad_removed(uint32_t id) {
    pads_.erase(std::remove_if(pads_.begin(), pads_.end(), [id](const PadInfo& p) { return p.id == id; }), pads_.end());

    if (bindings_[0].uses_pad(id)) {
      if (bindings_[0].kind == InputKind::KeyboardAndPad) {
        bindings_[0] = {InputKind::Keyboard, 0};
      } else {
        uint32_t alt = first_unassigned_pad(id);
        if (alt != 0) {
          bindings_[0] = {InputKind::Pad, alt};
        } else if (!bindings_[1].uses_keyboard()) {
          bindings_[0] = {InputKind::Keyboard, 0};
        } else if (bindings_[1].kind == InputKind::KeyboardAndPad) {
          bindings_[1] = {InputKind::Pad, bindings_[1].pad_id};
          bindings_[0] = {InputKind::Keyboard, 0};
        } else {
          bindings_[0] = {InputKind::None, 0};
        }
      }
    }
    if (bindings_[1].uses_pad(id)) {
      uint32_t alt = first_unassigned_pad(id);
      if (alt != 0) bindings_[1] = {InputKind::Pad, alt};
      else bindings_[1] = {InputKind::None, 0};
    }
    if (!split_screen_ && bindings_[0].kind == InputKind::Keyboard && !pads_.empty()) {
      bindings_[0] = {InputKind::KeyboardAndPad, pads_[0].id};
    }
  }

  // Called whenever any button is pressed on `pad_id`.
  // Returns true if this press triggered 2-player split screen (or newly claimed P2).
  bool on_pad_button_pressed(uint32_t pad_id) {
    if (!has_pad_id(pad_id)) return false;
    if (bindings_[0].uses_pad(pad_id)) return false;  // P1's own controller

    if (!split_screen_) {
      split_screen_ = true;
      bindings_[1] = {InputKind::Pad, pad_id};
      return true;
    }
    if (bindings_[1].kind == InputKind::None) {
      bindings_[1] = {InputKind::Pad, pad_id};
      return true;
    }
    return false;
  }

  // Toggles 2-player split screen manually from the Options menu.
  void set_split_screen(bool on) {
    if (split_screen_ == on) return;
    split_screen_ = on;
    if (split_screen_) {
      if (bindings_[1].kind == InputKind::None) {
        uint32_t free_pad = first_unassigned_pad(0);
        if (free_pad != 0) {
          bindings_[1] = {InputKind::Pad, free_pad};
        } else if (bindings_[0].kind == InputKind::KeyboardAndPad) {
          // Single controller available: pass it to P2 while P1 stays on Keyboard + Mouse!
          const uint32_t p = bindings_[0].pad_id;
          bindings_[0] = {InputKind::Keyboard, 0};
          bindings_[1] = {InputKind::Pad, p};
        } else if (bindings_[0].kind == InputKind::Pad) {
          bindings_[1] = {InputKind::Keyboard, 0};
        }
      }
    } else {
      // Back to 1P: let P1 use both keyboard and their (or first) pad if available.
      if (bindings_[0].kind == InputKind::Keyboard && !pads_.empty()) {
        bindings_[0] = {InputKind::KeyboardAndPad, pads_[0].id};
      }
      bindings_[1] = {InputKind::None, 0};
    }
  }

  void toggle_split_screen() { set_split_screen(!split_screen_); }

  // One-click preset: enables split screen with Left (P1) on Keyboard+Mouse and Right (P2) on the first detected pad.
  bool pass_pad_to_p2() {
    if (pads_.empty()) return false;
    split_screen_ = true;
    const uint32_t target_pad = bindings_[0].has_pad() ? bindings_[0].pad_id : pads_[0].id;
    bindings_[0] = {InputKind::Keyboard, 0};
    bindings_[1] = {InputKind::Pad, target_pad};
    return true;
  }

  // Swaps Left (P1) and Right (P2) input devices cleanly.
  void swap_sides() {
    if (!split_screen_) return;
    std::swap(bindings_[0], bindings_[1]);
  }

  // Cycles the input binding for `player` (0 = Left/P1, 1 = Right/P2) in direction `dir` (+1 / -1),
  // resolving any conflict with the other player automatically.
  void cycle_binding(int player, int dir) {
    const int p = (player == 1) ? 1 : 0;
    const int other = 1 - p;
    std::vector<PlayerBinding> choices;
    choices.push_back({InputKind::Keyboard, 0});
    for (const auto& pad : pads_) {
      choices.push_back({InputKind::Pad, pad.id});
    }
    if (p == 0 && !pads_.empty()) {
      for (const auto& pad : pads_) {
        choices.push_back({InputKind::KeyboardAndPad, pad.id});
      }
    }
    if (p == 1) {
      choices.push_back({InputKind::None, 0});
    }
    if (choices.empty()) return;

    size_t cur = 0;
    for (size_t i = 0; i < choices.size(); ++i) {
      if (choices[i] == bindings_[p]) {
        cur = i;
        break;
      }
    }
    const size_t n = choices.size();
    const size_t next_idx = (dir >= 0) ? ((cur + 1) % n) : ((cur + n - 1) % n);
    const PlayerBinding prev = bindings_[p];
    const PlayerBinding chosen = choices[next_idx];
    bindings_[p] = chosen;

    if (!split_screen_) return;

    // Resolve device conflicts between Left (P1) and Right (P2).
    if (chosen.has_pad() && bindings_[other].uses_pad(chosen.pad_id)) {
      if (bindings_[other].kind == InputKind::KeyboardAndPad) {
        bindings_[other] = {InputKind::Keyboard, 0};
      } else if (prev.kind != InputKind::None && !(chosen.uses_keyboard() && prev.uses_keyboard()) &&
                 !(chosen.has_pad() && prev.uses_pad(chosen.pad_id))) {
        bindings_[other] = prev;
      } else {
        uint32_t free_pad = first_unassigned_pad(chosen.pad_id);
        if (free_pad != 0) bindings_[other] = {InputKind::Pad, free_pad};
        else if (!chosen.uses_keyboard()) bindings_[other] = {InputKind::Keyboard, 0};
        else bindings_[other] = {InputKind::None, 0};
      }
    }
    if (chosen.uses_keyboard() && bindings_[other].uses_keyboard()) {
      if (bindings_[other].kind == InputKind::KeyboardAndPad) {
        bindings_[other] = {InputKind::Pad, bindings_[other].pad_id};
      } else {
        uint32_t free_pad = first_unassigned_pad(chosen.has_pad() ? chosen.pad_id : 0);
        if (free_pad != 0) bindings_[other] = {InputKind::Pad, free_pad};
        else if (prev.has_pad() && !chosen.uses_pad(prev.pad_id)) bindings_[other] = {InputKind::Pad, prev.pad_id};
        else bindings_[other] = {InputKind::None, 0};
      }
    }
  }

  // Returns which player owns `pad_id` (0 = P1, 1 = P2 when split_screen, -1 = unassigned).
  int owner_of_pad(uint32_t pad_id) const {
    if (bindings_[0].uses_pad(pad_id)) return 0;
    if (split_screen_ && bindings_[1].uses_pad(pad_id)) return 1;
    return -1;
  }

  // Returns which player owns keyboard+mouse (0 = P1, 1 = P2 when split_screen, -1 = none).
  int owner_of_keyboard() const {
    if (bindings_[0].uses_keyboard()) return 0;
    if (split_screen_ && bindings_[1].uses_keyboard()) return 1;
    return -1;
  }

  std::string label_for(int player) const {
    const PlayerBinding& b = binding(player);
    switch (b.kind) {
      case InputKind::None: return "NONE";
      case InputKind::Keyboard: return "KB + MOUSE";
      case InputKind::Pad: return pad_label(b.pad_id);
      case InputKind::KeyboardAndPad: return "KB + " + pad_label(b.pad_id);
    }
    return "NONE";
  }

  std::string pad_label(uint32_t id) const {
    for (size_t i = 0; i < pads_.size(); ++i) {
      if (pads_[i].id == id) {
        std::string s = "PAD " + std::to_string(i + 1);
        if (!pads_[i].name.empty()) {
          std::string short_n = pads_[i].name.substr(0, 14);
          for (char& c : short_n) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
          s += " (" + short_n + ")";
        }
        return s;
      }
    }
    return "PAD ?";
  }

 private:
  bool has_pad_id(uint32_t id) const {
    for (const auto& p : pads_) if (p.id == id) return true;
    return false;
  }

  uint32_t first_unassigned_pad(uint32_t exclude_id) const {
    for (const auto& p : pads_) {
      if (p.id == exclude_id) continue;
      if (!bindings_[0].uses_pad(p.id) && !bindings_[1].uses_pad(p.id)) return p.id;
    }
    return 0;
  }

  bool split_screen_ = false;
  PlayerBinding bindings_[2];
  std::vector<PadInfo> pads_;
};

}  // namespace thps
