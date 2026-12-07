// THPS sandbox viewer: loads a user-built .thpkg, builds the scene through the Rust C ABI and renders it with SDL3 + OpenGL ES 3.0.
//
//   thps_viewer <game.thpkg> [--level warehouse] [--skate [--skater 0..10] [--tables other.thpkg]] [--list-levels]
//               [--geometry a.psx].. [--library b.psx].. [--trg level_t.trg] [--restart name] [--overlay] [--fog] [--spawn]
//               [--screenshot out.png [--ticks N] [--hold up,jump,...]] [--width W] [--height H] [--cam x y z yaw_deg pitch_deg]
//               [--frames N] [--mute] [--no-help] [--text-hud] [--timer] [--wav out.wav] [--dump-frames DIR]
//               [--list-pads] [--list-experiments] [--experiment NAME]..
//
// Free-fly (no --skate): WASD move, Q/E down/up, Shift fast, Ctrl slow, mouse look, wheel speed, Esc quit.
// --skate: the skater is simulated at the original 30 Hz on the real collision mesh and rails. Arrows / WASD steer, Space or Enter ollie,
// Z grind, X flip, C grab, Q/E spin, R respawn, Tab camera, H hides the help, Esc quits. A gamepad adds to the keyboard.
// With --screenshot the run is headless: --ticks N simulates N ticks (--hold up,left,right,down,flip,grab,grind,jump scripts the input),
// then the chase camera is rendered to a PNG.
//
// Experiments (src/experiments/experiment_hook.h) are the extension point for forks: they are initialised after the level is loaded and
// called from the fixed-step loop and the frame loop below.
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "audio/audio_out.h"
#include "audio/mixer.h"
#include "camera.h"
#include "character.h"
#include "experiments/experiment_hook.h"
#include "gamepad.h"
#include "gl_context.h"
#include "hud_draw.h"
#include "player_input.h"
#include "png.h"
#include "renderer.h"
#include "scene.h"
#include "skate_session.h"
#include "start_menu.h"
#include "video_recorder.h"
#include "video_replay.h"

namespace phys = thps::phys;
namespace exper = thps::experiments;

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kFovY = 60.0f * kPi / 180.0f;
constexpr float kNear = 8.0f;      // model units (about 3 inches)
constexpr float kFar = 400000.0f;  // fog-free extended view distance
constexpr float kTick = 1.0f / 30.0f;

struct Options {
  std::string package;
  std::vector<std::string> geometry, library, experiments;
  std::string screenshot, trg, restart, level = "warehouse", tables, hold, wav, dump_dir, record, portal_dest;
  int width = 1280, height = 720;  // 16:9 widescreen
  bool has_cam = false;
  float cam[5] = {0, 0, 0, 0, 0};
  int frames = -1, ticks = 0, skater = 0;
  bool level_given = false;  // --level was passed (otherwise a missing default falls back to the first level)
  bool mute = false, text_hud = false, timer = false, overlay = false, fog = false, spawn = false, skate = false, fxdemo = false, no_help = false;
  bool list_pads = false, list_levels = false, list_experiments = false, record_auto = false;
  bool mode_given = false, no_experiments = false, mode_select = false, ghost_regular_model = false;
};

bool parse(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto need = [&](int n) { return i + n < argc; };
    if (a == "--level" && need(1)) { o->level = argv[++i]; o->level_given = true; }
    else if (a == "--portal-dest" && need(1)) o->portal_dest = argv[++i];
    else if (a == "--ghost-model" && need(1)) {
      std::string m = argv[++i];
      for (char& ch : m) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      o->ghost_regular_model = (m == "regular" || m == "tony" || m == "hawk" || m == "solid");
    }
    else if (a == "--geometry" && need(1)) o->geometry.push_back(argv[++i]);
    else if (a == "--library" && need(1)) o->library.push_back(argv[++i]);
    else if (a == "--trg" && need(1)) o->trg = argv[++i];
    else if (a == "--restart" && need(1)) o->restart = argv[++i];
    else if (a == "--screenshot" && need(1)) o->screenshot = argv[++i];
    else if (a == "--width" && need(1)) o->width = std::atoi(argv[++i]);
    else if (a == "--height" && need(1)) o->height = std::atoi(argv[++i]);
    else if (a == "--frames" && need(1)) o->frames = std::atoi(argv[++i]);
    else if (a == "--ticks" && need(1)) o->ticks = std::atoi(argv[++i]);
    else if (a == "--skater" && need(1)) o->skater = std::atoi(argv[++i]);
    else if (a == "--tables" && need(1)) o->tables = argv[++i];
    else if (a == "--hold" && need(1)) o->hold = argv[++i];
    else if (a == "--wav" && need(1)) o->wav = argv[++i];
    else if (a == "--dump-frames" && need(1)) o->dump_dir = argv[++i];
    else if (a == "--record") {
      o->record_auto = true;
      if (need(1) && std::string(argv[i + 1]).rfind("--", 0) != 0) o->record = argv[++i];
    }
    else if (a == "--experiment" && need(1)) {
      std::string ev = argv[++i];
      std::string low = ev;
      for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      o->mode_given = true;
      if (low == "none" || low == "classic") {
        o->no_experiments = true;
        o->experiments.clear();
      } else {
        o->no_experiments = false;
        o->experiments.push_back(std::move(ev));
      }
    }
    else if (a == "--classic") { o->mode_given = true; o->no_experiments = true; o->experiments.clear(); }
    else if (a == "--mode-select") o->mode_select = true;
    else if (a == "--overlay") o->overlay = true;
    else if (a == "--fog") o->fog = true;
    else if (a == "--spawn") o->spawn = true;
    else if (a == "--skate") o->skate = true;
    else if (a == "--fx-demo") o->skate = o->fxdemo = true;
    else if (a == "--mute") o->mute = true;
    else if (a == "--no-help") o->no_help = true;
    else if (a == "--text-hud") o->text_hud = true;
    else if (a == "--timer") o->timer = true;
    else if (a == "--list-pads") o->list_pads = true;
    else if (a == "--list-levels") o->list_levels = true;
    else if (a == "--list-experiments") o->list_experiments = true;
    else if (a == "--cam" && need(5)) {
      for (float& c : o->cam) c = static_cast<float>(std::atof(argv[++i]));
      o->has_cam = true;
    } else if (a.rfind("--", 0) != 0 && o->package.empty()) o->package = a;
    else return false;
  }
  if (o->width <= 0 || o->height <= 0) return false;
  if (o->package.empty() && o->list_levels) return false;  // --list-levels needs a package
  return true;
}

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

bool is_portal_mode(const Options& opt) {
  if (opt.no_experiments) return false;
  for (const std::string& e : opt.experiments) {
    if (lower(e) == "portal") return true;
  }
  return false;
}

void draw_loading_screen(thps::GlWindow& win, thps::Renderer* existing_r, const std::vector<std::string>& lines) {
  if (!win.window) return;
  thps::Renderer tmp;
  thps::Renderer* r = existing_r;
  if (!r) {
    std::string rerr;
    if (!tmp.init(&rerr)) return;
    r = &tmp;
  }
  r->set_overlay_text(lines, 3, 2);
  int w = 0, h = 0;
  SDL_GetWindowSizeInPixels(win.window, &w, &h);
  if (w > 0 && h > 0) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glClearColor(0.03f, 0.05f, 0.11f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    r->draw_panel_only(2);
  }
  SDL_GL_SwapWindow(win.window);
  SDL_PumpEvents();
  if (!existing_r) tmp.release();
}

bool ends_with(const std::string& s, const char* suf) {
  const size_t n = std::strlen(suf);
  return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

bool is_disc_image_path(const std::string& p) {
  const std::string l = lower(p);
  return ends_with(l, ".bin") || ends_with(l, ".cue") || ends_with(l, ".img") || ends_with(l, ".iso");
}

std::string default_package_dir() {
  if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
    return (std::filesystem::path(xdg) / "thps-sandbox").string();
  }
  if (const char* home = std::getenv("HOME"); home && *home) {
    return (std::filesystem::path(home) / ".local" / "share" / "thps-sandbox").string();
  }
  if (const char* prof = std::getenv("USERPROFILE"); prof && *prof) {
    return (std::filesystem::path(prof) / ".local" / "share" / "thps-sandbox").string();
  }
  return "packages";
}

// If `opt->package` points to a user's disc image (.bin/.cue/.img/.iso), builds the .thpkg automatically via thps_pack_disc.
bool ensure_package_built(Options* opt, std::string* err) {
  if (opt->package.empty() || !is_disc_image_path(opt->package)) return true;
  const std::string out_dir = default_package_dir();
  std::printf("disc: packing '%s' into '%s'...\n", opt->package.c_str(), out_dir.c_str());
  std::fflush(stdout);
  char out_pkg[4096] = {};
  if (thps_pack_disc(opt->package.c_str(), out_dir.c_str(), out_pkg, sizeof out_pkg) != THPS_OK) {
    if (err) *err = "failed to pack disc '" + opt->package + "': " + thps::last_ffi_error();
    return false;
  }
  std::printf("disc: built %s\n", out_pkg);
  std::fflush(stdout);
  opt->package = out_pkg;
  return true;
}

bool is_warehouse_plus_level(const std::string& raw) {
  const std::string l = lower(raw);
  return l == "warehouse+" || l == "warehouse +" || l == "warehouse_plus" || l == "skware+";
}

std::string level_asset_stem(const std::string& raw) {
  const std::string l = lower(raw);
  if (l == "warehouse" || is_warehouse_plus_level(l)) return "skware";
  return l;
}

std::string canonical_level_id(const std::string& raw) {
  const std::string l = lower(raw);
  if (is_warehouse_plus_level(l)) return "warehouse+";
  if (l == "warehouse") return "skware";
  return l;
}

// Levels in a package by file-name convention: THPS 2-4 use `<level>_g.psx` (geometry), `_l.psx` (textures), `_o.psx` (objects) and `_t.trg`;
// THPS 1 uses `<level>.psx` with `_l`/`_o`. Whenever Warehouse (`skware`) is present, `warehouse+` (Warehouse +) is offered alongside it.
std::vector<std::string> list_levels(const thps::Package& pkg) {
  std::vector<std::string> out;
  std::set<std::string> have;
  const auto names = pkg.asset_names();
  for (const auto& n : names) have.insert(lower(n));
  for (const auto& n : names) {
    const std::string l = lower(n);
    if (l.find('/') != std::string::npos || !ends_with(l, ".psx") || pkg.asset_type(l) != "PSX4") continue;
    const std::string stem = l.substr(0, l.size() - 4);
    if (ends_with(stem, "_g") && stem.size() > 2) out.push_back(stem.substr(0, stem.size() - 2));
    else if (have.count(stem + "_l.psx") && have.count(stem + "_t.trg")) out.push_back(stem);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  auto it = std::find(out.begin(), out.end(), "skware");
  if (it != out.end()) out.insert(it + 1, "warehouse+");
  return out;
}

// Resolves geometry / library / trg assets for a named level in `pkg`.
bool resolve_level_assets(const thps::Package& pkg, const std::string& raw_name, std::vector<std::string>* geometry,
                          std::vector<std::string>* library, std::string* trg, std::string* canonical, std::string* err) {
  const std::string canon = canonical_level_id(raw_name);
  const std::string asset = level_asset_stem(raw_name);
  auto is_psx = [&](const std::string& n) { return pkg.asset_type(n) == "PSX4"; };
  geometry->clear();
  library->clear();
  trg->clear();
  if (is_psx(asset + "_g.psx")) geometry->push_back(asset + "_g.psx");
  else if (is_psx(asset + ".psx")) geometry->push_back(asset + ".psx");
  else {
    if (err) *err = "no level '" + raw_name + "' in this package";
    return false;
  }
  for (const char* suf : {"_l.psx", "_o.psx"})
    if (is_psx(asset + suf)) library->push_back(asset + suf);
  if (pkg.asset_type(asset + "_t.trg") == "TRG2") *trg = asset + "_t.trg";
  if (canonical) *canonical = canon;
  return true;
}

// Picks a distinct playable destination level for Portal mode's spawn level-link portal.
std::string pick_portal_dest(const thps::Package& pkg, const std::string& current_level, const std::string& requested) {
  const std::string cur = canonical_level_id(current_level);
  auto playable = [&](const std::string& l) {
    const std::string a = level_asset_stem(l);
    return pkg.asset_type(a + "_t.trg") == "TRG2" && (pkg.asset_type(a + "_g.psx") == "PSX4" || pkg.asset_type(a + ".psx") == "PSX4");
  };
  if (!requested.empty()) {
    const std::string req = canonical_level_id(requested);
    if (req != cur && playable(req)) return req;
  }
  for (const std::string& l : list_levels(pkg)) {
    if (l != cur && playable(l)) return l;
  }
  return {};
}

// Fills geometry / library / trg from the level name when they were not given explicitly.
bool resolve_level(const thps::Package& pkg, Options* o, std::string* err) {
  if (!o->geometry.empty()) return true;
  std::string canon = canonical_level_id(o->level);
  std::string asset = level_asset_stem(o->level);
  auto is_psx = [&](const std::string& n) { return pkg.asset_type(n) == "PSX4"; };
  if (!o->level_given && !is_psx(asset + "_g.psx") && !is_psx(asset + ".psx")) {
    // The default (Warehouse) is not in this package: take the first level that has a decodable .TRG.
    const auto all = list_levels(pkg);
    for (const auto& l : all) {
      const std::string a = level_asset_stem(l);
      if (pkg.asset_type(a + "_t.trg") == "TRG2") { canon = l; asset = a; break; }
    }
    if (asset == "skware" && !all.empty()) { canon = all.front(); asset = level_asset_stem(canon); }  // viewing only
    if (asset == "skware") { *err = "no levels in this package"; return false; }
    std::printf("note: no Warehouse in this package, opening level '%s' (pick another with --level)\n", canon.c_str());
    o->level = canon;
  }
  if (is_psx(asset + "_g.psx")) o->geometry = {asset + "_g.psx"};
  else if (is_psx(asset + ".psx")) o->geometry = {asset + ".psx"};
  else {
    *err = "no level '" + o->level + "' in this package (try --list-levels)";
    return false;
  }
  if (o->library.empty()) {
    for (const char* suf : {"_l.psx", "_o.psx"})
      if (is_psx(asset + suf)) o->library.push_back(asset + suf);
  }
  if (o->trg.empty() && pkg.asset_type(asset + "_t.trg") == "TRG2") o->trg = asset + "_t.trg";
  o->level = canon;
  return true;
}

struct Look {
  float clear[3] = {0.02f, 0.03f, 0.06f};
  thps::RenderSettings settings;
};

// Sky and fog from the level's environment commands: sky is 0x00RRGGBB (0xFFFFFFFF = no clear: keep the viewer's own dark blue), fade colour
// is 0x00BBGGRR with bit 31 = fade-to-colour off.
Look look_from(const ThpsLevelInfo& li, const Options& opt) {
  Look k;
  k.settings.overlay = opt.overlay;
  if (!li.has_start) return k;
  if (li.sky_color != 0xFFFFFFFFu) {
    k.clear[0] = static_cast<float>((li.sky_color >> 16) & 0xFF) / 255.0f;
    k.clear[1] = static_cast<float>((li.sky_color >> 8) & 0xFF) / 255.0f;
    k.clear[2] = static_cast<float>(li.sky_color & 0xFF) / 255.0f;
  }
  k.settings.fog = opt.fog;
  k.settings.fog_near = static_cast<float>(li.fog_near);
  k.settings.fog_far = static_cast<float>(li.fog_far);
  if ((li.fade_color & 0x80000000u) == 0) {
    k.settings.fog_rgb[0] = static_cast<float>(li.fade_color & 0xFF) / 255.0f;
    k.settings.fog_rgb[1] = static_cast<float>((li.fade_color >> 8) & 0xFF) / 255.0f;
    k.settings.fog_rgb[2] = static_cast<float>((li.fade_color >> 16) & 0xFF) / 255.0f;
  }
  return k;
}

void render_frame(thps::Renderer& r, const thps::FlyCamera& cam, const thps::CamView* game, int w, int h, const Look& look,
                  float time_sec = 0.0f) {
  glViewport(0, 0, w, h);
  glClearColor(look.clear[0], look.clear[1], look.clear[2], 1.0f);
  glClearDepthf(1.0f);
  glDepthMask(GL_TRUE);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  const float aspect = static_cast<float>(w) / static_cast<float>(h);
  thps::RenderSettings st = look.settings;
  st.time_sec = time_sec;
  if (game) {
    st.cam_pos = game->pos;
    st.cam_right = game->right;
    st.cam_up = game->up;
    r.draw(thps::perspective(game->vfov, aspect, kNear, kFar) * game->view(), st);
  } else {
    const thps::Vec3 fwd = cam.forward();
    const thps::Vec3 right = cam.right();
    st.cam_pos = cam.pos;
    st.cam_right = right;
    st.cam_up = thps::normalize(thps::cross(fwd, right));
    r.draw(thps::perspective(kFovY, aspect, kNear, kFar) * cam.view(), st);
  }
}

// Fatal problems are printed and also shown in a message box: the viewer is often started from a launcher without a terminal.
void report(const char* fmt, ...) {
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  std::fputs(msg, stderr);
  if (SDL_Init(SDL_INIT_VIDEO)) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "THPS sandbox", msg, nullptr);
}

// Manages every connected SDL gamepad simultaneously (for 1P and 2P split screen) and keeps PlayerInputRouter in sync.
struct MultiPadReader {
  struct Entry {
    SDL_JoystickID id = 0;
    SDL_Gamepad* pad = nullptr;
  };
  std::vector<Entry> pads;
  thps::PlayerInputRouter* router = nullptr;

  ~MultiPadReader() { close_all(); }

  void close_all() {
    for (auto& e : pads) {
      if (e.pad) SDL_CloseGamepad(e.pad);
    }
    pads.clear();
  }

  void open_id(SDL_JoystickID jid) {
    for (const auto& e : pads) {
      if (e.id == jid) return;
    }
    SDL_Gamepad* p = SDL_OpenGamepad(jid);
    if (!p) return;
    const char* raw_name = SDL_GetGamepadName(p);
    const std::string name = raw_name ? raw_name : "Gamepad";
    pads.push_back({jid, p});
    std::printf("gamepad %zu: %s (id %u)\n", pads.size(), name.c_str(), static_cast<unsigned>(jid));
    if (router) router->on_pad_added(static_cast<uint32_t>(jid), name);
  }

  void open_all() {
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    if (ids) {
      for (int i = 0; i < n; ++i) open_id(ids[i]);
      SDL_free(ids);
    }
  }

  void on_event(const SDL_Event& e) {
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
      open_id(e.gdevice.which);
    } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
      const SDL_JoystickID jid = e.gdevice.which;
      for (auto it = pads.begin(); it != pads.end(); ++it) {
        if (it->id == jid) {
          if (it->pad) SDL_CloseGamepad(it->pad);
          pads.erase(it);
          std::printf("gamepad: disconnected (id %u)\n", static_cast<unsigned>(jid));
          if (router) router->on_pad_removed(static_cast<uint32_t>(jid));
          break;
        }
      }
    }
  }

  bool snapshot(uint32_t pad_id, thps::PadSnapshot* s) const {
    SDL_Gamepad* pad = nullptr;
    for (const auto& e : pads) {
      if (static_cast<uint32_t>(e.id) == pad_id) {
        pad = e.pad;
        break;
      }
    }
    if (!pad) return false;
    auto b = [&](SDL_GamepadButton k) { return SDL_GetGamepadButton(pad, k); };
    s->dpad_up = b(SDL_GAMEPAD_BUTTON_DPAD_UP); s->dpad_down = b(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    s->dpad_left = b(SDL_GAMEPAD_BUTTON_DPAD_LEFT); s->dpad_right = b(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    s->south = b(SDL_GAMEPAD_BUTTON_SOUTH); s->west = b(SDL_GAMEPAD_BUTTON_WEST);
    s->east = b(SDL_GAMEPAD_BUTTON_EAST); s->north = b(SDL_GAMEPAD_BUTTON_NORTH);
    s->l1 = b(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER); s->r1 = b(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    s->l3 = b(SDL_GAMEPAD_BUTTON_LEFT_STICK); s->r3 = b(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    s->left_x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    s->left_y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    s->l2 = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    s->r2 = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    return true;
  }

  bool right_stick(uint32_t pad_id, int16_t* rx, int16_t* ry) const {
    for (const auto& e : pads) {
      if (static_cast<uint32_t>(e.id) == pad_id && e.pad) {
        if (rx) *rx = SDL_GetGamepadAxis(e.pad, SDL_GAMEPAD_AXIS_RIGHTX);
        if (ry) *ry = SDL_GetGamepadAxis(e.pad, SDL_GAMEPAD_AXIS_RIGHTY);
        return true;
      }
    }
    return false;
  }
};

// 16-bit stereo 44.1 kHz WAV.
bool write_wav(const std::string& path, const std::vector<int16_t>& pcm) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const uint32_t bytes = static_cast<uint32_t>(pcm.size() * 2), rate = 44100, byte_rate = rate * 4, riff = 36 + bytes, fmt = 16;
  const uint16_t pcm_tag = 1, ch = 2, align = 4, bits = 16;
  std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f); std::fwrite(&fmt, 4, 1, f);
  std::fwrite(&pcm_tag, 2, 1, f); std::fwrite(&ch, 2, 1, f); std::fwrite(&rate, 4, 1, f); std::fwrite(&byte_rate, 4, 1, f);
  std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f);
  std::fwrite(pcm.data(), 2, pcm.size(), f);
  std::fclose(f);
  return true;
}

// Interactive boot Game Mode Selector shown before loading the level when no --experiment was specified.
// Returns true to proceed with `*opt` updated, or false if the user quit.
bool run_boot_mode_select(thps::GlWindow& win, Options* opt, thps::PowerwashLockProgress* pw_locks) {
  std::string err;
  auto pkg = thps::Package::open(opt->package, &err);
  if (!pkg) return true;  // let run() report the package error normally

  std::vector<std::string> levels;
  for (const auto& l : list_levels(*pkg)) {
    if (!opt->skate || pkg->asset_type(level_asset_stem(l) + "_t.trg") == "TRG2") levels.push_back(l);
  }
  if (pw_locks) pw_locks->init(levels);
  const auto modes = thps::build_mode_list(exper::Host::registered_names());
  std::string init_mode = "none";
  if (!opt->no_experiments && opt->experiments.size() == 1) init_mode = lower(opt->experiments[0]);

  thps::BootModeMenu menu;
  menu.configure(modes, std::move(levels), opt->level, init_mode, opt->portal_dest, opt->ghost_regular_model);
  menu.set_powerwash_locks(pw_locks);

  thps::Renderer r;
  if (!r.init(&err)) return true;

  SDL_SetWindowRelativeMouseMode(win.window, false);
  SDL_GL_SetSwapInterval(1);
  SDL_SetWindowTitle(win.window, "THPS sandbox - Select Game Mode");

  MultiPadReader padr;
  padr.open_all();
  std::vector<std::string> last_lines;
  bool chosen = false;
  bool done = false;

  auto dispatch = [&](thps::MenuKey mk) {
    const thps::BootAction act = menu.on_key(mk);
    if (act.kind == thps::BootActionKind::Start) {
      opt->experiments.clear();
      opt->mode_given = true;
      if (act.mode_id == "none") {
        opt->no_experiments = true;
      } else {
        opt->no_experiments = false;
        opt->experiments.push_back(act.mode_id);
      }
      if (!act.level.empty()) {
        opt->level = act.level;
        opt->level_given = true;
        if (act.broke_lock && pw_locks) pw_locks->break_lock_name(act.level);
      }
      if (!act.portal_dest.empty()) {
        opt->portal_dest = act.portal_dest;
      }
      opt->ghost_regular_model = act.ghost_regular_model;
      chosen = true;
      done = true;
    } else if (act.kind == thps::BootActionKind::Quit) {
      chosen = false;
      done = true;
    }
  };

  while (!done) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      padr.on_event(e);
      if (e.type == SDL_EVENT_QUIT) {
        chosen = false;
        done = true;
      } else if (e.type == SDL_EVENT_KEY_DOWN) {
        if (e.key.key == SDLK_UP || e.key.key == SDLK_W) dispatch(thps::MenuKey::Up);
        else if (e.key.key == SDLK_DOWN || e.key.key == SDLK_S) dispatch(thps::MenuKey::Down);
        else if (e.key.key == SDLK_LEFT || e.key.key == SDLK_A) dispatch(thps::MenuKey::Left);
        else if (e.key.key == SDLK_RIGHT || e.key.key == SDLK_D) dispatch(thps::MenuKey::Right);
        else if (e.key.key == SDLK_Q) dispatch(thps::MenuKey::CycleAltPrev);
        else if (e.key.key == SDLK_E) dispatch(thps::MenuKey::CycleAltNext);
        else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE) dispatch(thps::MenuKey::Confirm);
        else if (e.key.key == SDLK_ESCAPE) dispatch(thps::MenuKey::Back);
      } else if (e.type == SDL_EVENT_FINGER_DOWN) {
        // Basic touch navigation on Android boot screen: top/bottom thirds step modes, middle third starts.
        if (e.tfinger.y < 0.28f) dispatch(thps::MenuKey::Up);
        else if (e.tfinger.y > 0.72f) dispatch(thps::MenuKey::Down);
        else if (e.tfinger.x < 0.22f) dispatch(thps::MenuKey::Left);
        else if (e.tfinger.x > 0.78f) dispatch(thps::MenuKey::Right);
        else dispatch(thps::MenuKey::Confirm);
      } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP) dispatch(thps::MenuKey::Up);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN) dispatch(thps::MenuKey::Down);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) dispatch(thps::MenuKey::Left);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) dispatch(thps::MenuKey::Right);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) dispatch(thps::MenuKey::CycleAltPrev);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) dispatch(thps::MenuKey::CycleAltNext);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH || e.gbutton.button == SDL_GAMEPAD_BUTTON_START) dispatch(thps::MenuKey::Confirm);
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) dispatch(thps::MenuKey::Back);
      }
    }

    auto lines = menu.render_lines();
    if (lines != last_lines) {
      r.set_overlay_text(lines, 3, 2);
      last_lines = std::move(lines);
    }

    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win.window, &w, &h);
    if (w > 0 && h > 0) {
      glViewport(0, 0, w, h);
      glClearColor(0.03f, 0.05f, 0.10f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      r.draw_overlays_only();
    }
    SDL_GL_SwapWindow(win.window);
  }

  r.release();
  return chosen;
}

constexpr int kDefaultVolumePct = 50;  // 50% master volume attenuation across all in-game audio

struct GameSettings {
  bool sound_enabled = true;
  bool new_moveset = true;
  bool ghost_regular_model = false;
  thps::PowerwashLockProgress powerwash_locks;
};

// Loads the chosen level and runs it until the player leaves or switches level/mode (or renders the headless --screenshot run).
// When the player picks another level or game mode from the Start menu, `*next_level` or `*next_mode` is set and 0 is returned.
int run(thps::GlWindow& win, Options opt, thps::PlayerInputRouter* input_router, GameSettings* game_settings,
        std::string* next_level, std::string* next_mode) {
  GameSettings local_settings;
  GameSettings& settings = game_settings ? *game_settings : local_settings;
  if (next_level) next_level->clear();
  if (next_mode) next_mode->clear();
  const bool shot = !opt.screenshot.empty();
  const bool portal_mode = is_portal_mode(opt) && opt.skate;
  if (portal_mode && !shot) {
    draw_loading_screen(win, nullptr,
                        {"=== PORTAL MODE ===", "", "PLEASE WAIT...", "", "LOADING " + upper(opt.level) + " (1/2)",
                         "PRELOADING LEVELS FOR SEAMLESS PORTALS"});
  }
  std::string err;
  auto pkg = thps::Package::open(opt.package, &err);
  if (!pkg) { report("%s\n", err.c_str()); return 1; }
  if (!resolve_level(*pkg, &opt, &err)) { report("%s\n", err.c_str()); return 1; }
  std::unique_ptr<thps::Scene> scene = opt.trg.empty() ? thps::Scene::load(*pkg, opt.geometry, opt.library, &err)
                                                       : thps::Scene::load_level(*pkg, opt.trg, opt.restart, opt.geometry, opt.library, &err);
  if (!scene) { report("%s\n", err.c_str()); return 1; }
  const ThpsSceneInfo& si = scene->info();
  const ThpsLevelInfo& li = scene->level();
  std::printf("scene: %u vertices, %u batches, %u textures, %u objects drawn, %u unresolved faces\n", si.vertex_count, si.batch_count, si.texture_count,
              si.objects_drawn, si.unresolved_faces);
  if (!opt.trg.empty()) {
    std::printf("level: %u props drawn (%u unresolved, %u hidden), %zu rails (%zu points), %zu pickups, %zu glows, %zu emitters\n", li.props_drawn,
                li.props_unresolved, li.props_hidden, scene->rails().size(), scene->rail_points().size(), scene->pickups().size(), scene->glows().size(),
                scene->emitters().size());
    if (li.has_start)
      std::printf("spawn: (%.0f %.0f %.0f) facing yaw %u | fog %u..%u shift %d | sky 0x%08X fade 0x%08X | sort bias %d/%d\n", li.start_pos[0], li.start_pos[1],
                  li.start_pos[2], li.start_yaw, li.fog_near, li.fog_far, li.fog_shift, li.sky_color, li.fade_color, li.sort_bias_1, li.sort_bias_2);
    else
      std::printf("spawn: none (no restart node resolved)\n");
  }
  Look look = look_from(li, opt);
  std::printf("bounds: (%.0f %.0f %.0f) .. (%.0f %.0f %.0f)\n", si.bounds_min[0], si.bounds_min[1], si.bounds_min[2], si.bounds_max[0], si.bounds_max[1],
              si.bounds_max[2]);

  thps::Renderer renderer;
  thps::Renderer* rp = &renderer;
  if (!rp->init(&err) || !rp->upload(*scene, &err)) { report("renderer: %s\n", err.c_str()); return 1; }
  if (is_warehouse_plus_level(opt.level)) {
    if (!rp->enable_warehouse_plus(*scene, &err)) { report("warehouse+: %s\n", err.c_str()); return 1; }
  }

  const thps::Vec3 bmin{si.bounds_min[0], si.bounds_min[1], si.bounds_min[2]};
  const thps::Vec3 bmax{si.bounds_max[0], si.bounds_max[1], si.bounds_max[2]};
  const thps::Vec3 center = (bmin + bmax) * 0.5f;
  const thps::Vec3 extent = bmax - bmin;
  const float diag = std::sqrt(thps::dot(extent, extent));
  thps::FlyCamera cam;
  thps::CamView game_view;
  bool use_game_view = false;
  cam.pos = {center.x, center.y + extent.y * 0.25f, center.z};
  if (opt.spawn && li.has_start) {
    const float fx = li.start_front_xz[0], fz = li.start_front_xz[1];
    cam.pos = {li.start_pos[0] - fx * 450.0f, li.start_pos[1] + 280.0f, li.start_pos[2] - fz * 450.0f};
    cam.yaw = std::atan2(fx, fz);
    cam.pitch = -8.0f * kPi / 180.0f;
  }
  if (opt.has_cam) {
    cam.pos = {opt.cam[0], opt.cam[1], opt.cam[2]};
    cam.yaw = opt.cam[3] * kPi / 180.0f;
    cam.pitch = opt.cam[4] * kPi / 180.0f;
  }

  // ---- the skaters (P1 + lazy P2 for 2-player split screen) ----
  std::unique_ptr<thps::SkateSession> skate;
  std::unique_ptr<thps::SkateSession> skate2;
  std::unique_ptr<thps::Package> tables_pkg;
  std::unique_ptr<thps::HudAssets> hud_assets;
  std::unique_ptr<thps::audio::SfxBank> sfx_bank;
  std::unique_ptr<thps::audio::Mixer> mixer;
  thps::audio::AudioOut audio_out;
  thps::HudCanvas hud_canvas;
  std::vector<std::string> help_lines;
  bool help_shown = !opt.no_help;
  std::unique_ptr<thps::Character> body;
  std::unique_ptr<thps::Character> body2;
  std::string skater_model_file = "hawk.psx";
  const thps::Package* body_pkg_ptr = nullptr;
  uint32_t skater_frame = 0;
  uint32_t skater2_frame = 0;
  bool enemy_mesh_uploaded = false;
  if (opt.skate) {
    if (opt.trg.empty()) { report("--skate needs a level with a .TRG (try --level warehouse)\n"); return 1; }
    if (!opt.tables.empty()) {  // skater tables, sounds and HUD fonts of another package (THPS 1's, for a level of a later game)
      tables_pkg = thps::Package::open(opt.tables, &err);
      if (!tables_pkg) { report("--tables: %s\n", err.c_str()); return 1; }
    }
    const thps::Package& tp = tables_pkg ? *tables_pkg : *pkg;
    skate = std::make_unique<thps::SkateSession>();
    if (!skate->init(*pkg, *scene, opt.geometry, "hawk.psx", opt.skater, &err, tables_pkg.get())) {  // (hawk.psx: only the animation frame counts)
      report("skate: %s\n", err.c_str());
      return 1;
    }
    if (opt.fxdemo) skate->set_fx_demo(true);
    if (opt.timer) skate->set_timer_visible(true);
    skate->set_extended_moveset(settings.new_moveset);
    {  // effects: the tables and banks of the THPS 1 package (loaded even with --mute so Sound can be toggled on in menu)
      std::string aerr;
      sfx_bank = thps::audio::SfxBank::load(tp, tables_pkg ? std::string() : opt.trg, &aerr);
      if (sfx_bank) {
        mixer = std::make_unique<thps::audio::Mixer>(sfx_bank.get(), 12);
        mixer->set_output_scale_pct(kDefaultVolumePct);
        mixer->set_muted(!settings.sound_enabled);
        skate->set_sound(mixer.get(), sfx_bank->level_id);
      } else if (!opt.mute) {
        std::printf("sound: unavailable (%s)\n", aerr.c_str());
      }
    }
    if (!opt.text_hud) {
      hud_assets = std::make_unique<thps::HudAssets>();
      std::string herr;
      if (!hud_assets->load(tp, &herr)) {
        std::printf("hud: bitmap HUD unavailable (%s); using the text panel\n", herr.c_str());
        hud_assets.reset();
      }
    }
    auto make_help_lines = [](bool ext) -> std::vector<std::string> {
      if (ext) {
        return {"ARROWS / WASD  MOVE", "SPACE / ENTER  JUMP / RUN (WALK)", "Z GRIND   X FLIP   C GRAB",
                "UP-DN NOSE MAN  DN-UP MAN  V/SHFT REVERT", "Q / E SPIN   Q+E GET OFF BOARD",
                "R RESTART  TAB CAM  H HELP  ESC MENU",
                "PAD: X JUMP SQ FLIP O GRAB TRI GRIND",
                "PAD: R2 REVERT  L1+R1 OFF BOARD  START MENU"};
      }
      return {"ARROWS / WASD  MOVE", "SPACE / ENTER  JUMP", "Z GRIND   X FLIP   C GRAB", "Q / E  SPIN", "R RESTART  TAB CAMERA",
              "F9 RECORD  H HELP  ESC MENU", "PAD: X JUMP SQ FLIP O GRAB TRI GRIND", "PAD: L1/R1 SPIN   START MENU"};
    };
    help_lines = make_help_lines(settings.new_moveset);
    rp->set_overlay_text(opt.no_help ? std::vector<std::string>{} : help_lines, 2, 0);
    std::printf("skate: skater %d, 30 Hz fixed step\n", opt.skater);

    // The skater's own model: the chosen skater's from the roster of the package that holds the tables, else Tony Hawk's.
    std::string model;
    const auto roster = tp.skater_roster();
    if (opt.skater >= 0 && static_cast<size_t>(opt.skater) < roster.size()) model = roster[static_cast<size_t>(opt.skater)].model;
    if (model.empty()) model = "hawk";
    const std::string file = model + ".psx";
    const thps::Package* bp = pkg.get();
    if (pkg->asset_type(file) != "PSX4" && tables_pkg) bp = tables_pkg.get();
    skater_model_file = file;
    body_pkg_ptr = bp;
    body = thps::Character::load(*bp, file, &err);
    if (body && rp->upload_character(body->mesh(), &err) && body->set_animation(0)) {
      std::printf("skater model: %s\n", file.c_str());
    } else {
      std::printf("skater model: %s unavailable (%s); drawing the marker only\n", file.c_str(), err.c_str());
      body.reset();
    }
  }

  // ---- preloaded peer level for seamless Portal-mode cross-level skating ----
  struct PeerLevel {
    std::string level_name;
    std::vector<std::string> geometry;
    std::unique_ptr<thps::Scene> scene;
    std::unique_ptr<thps::Renderer> renderer;
    std::unique_ptr<thps::SkateSession> session;
    std::unique_ptr<thps::SkateSession> session2;
    Look look;
    bool enemy_uploaded = false;
  } peer;
  std::vector<exper::LevelSlot> level_slots;
  int player_slot[2] = {0, 0};

  auto slot_scene = [&](int s) -> const thps::Scene* { return (s == 1 && peer.scene) ? peer.scene.get() : scene.get(); };
  auto slot_renderer = [&](int s) -> thps::Renderer* { return (s == 1 && peer.renderer) ? peer.renderer.get() : rp; };
  auto slot_session = [&](int s) -> thps::SkateSession* { return (s == 1 && peer.session) ? peer.session.get() : skate.get(); };
  auto slot_session2 = [&](int s) -> thps::SkateSession* { return (s == 1 && peer.session2) ? peer.session2.get() : skate2.get(); };
  auto slot_look = [&](int s) -> const Look& { return (s == 1 && peer.scene) ? peer.look : look; };
  auto slot_name = [&](int s) -> const std::string& { return (s == 1 && !peer.level_name.empty()) ? peer.level_name : opt.level; };

  auto init_p2_in_peer = [&]() {
    if (!peer.scene || !peer.renderer || !peer.session) return;
    if (!peer.session2) {
      std::string err2;
      auto s2 = std::make_unique<thps::SkateSession>();
      if (s2->init(*pkg, *peer.scene, peer.geometry, "hawk.psx", opt.skater, &err2, tables_pkg.get())) {
        if (opt.fxdemo) s2->set_fx_demo(true);
        if (opt.timer) s2->set_timer_visible(true);
        s2->set_extended_moveset(settings.new_moveset);
        if (mixer && sfx_bank) s2->set_sound(mixer.get(), sfx_bank->level_id);
        peer.session2 = std::move(s2);
      }
    }
    if (body2 && !peer.enemy_uploaded) {
      std::string berr;
      if (peer.renderer->upload_enemy_mesh(body2->mesh(), &berr)) peer.enemy_uploaded = true;
    }
  };

  auto refresh_level_slots = [&]() {
    if (peer.scene && peer.renderer && peer.session) {
      level_slots.resize(2);
      level_slots[0] = {0, opt.level, scene.get(), rp, skate.get(), skate2.get()};
      level_slots[1] = {1, peer.level_name, peer.scene.get(), peer.renderer.get(), peer.session.get(), peer.session2.get()};
    } else {
      level_slots.clear();
    }
  };

  // Loads `want_level` into `target_slot` (0 or 1), preloading its scene, collision, and GPU textures into memory.
  auto load_into_slot = [&](int target_slot, const std::string& want_level, bool show_wait, std::string* out_err) -> bool {
    std::vector<std::string> geo, lib;
    std::string trg, canon, lerr;
    if (!resolve_level_assets(*pkg, want_level, &geo, &lib, &trg, &canon, &lerr) || trg.empty()) {
      if (out_err) *out_err = lerr.empty() ? ("level '" + want_level + "' has no .trg") : lerr;
      return false;
    }
    if (show_wait && !shot) {
      draw_loading_screen(win, nullptr,
                          {"=== PORTAL MODE ===", "", "PLEASE WAIT...", "", "PRELOADING " + upper(canon) + " INTO MEMORY",
                           "PREPARING SEAMLESS LEVEL PORTAL"});
    }
    auto new_scene = thps::Scene::load_level(*pkg, trg, "", geo, lib, &lerr);
    if (!new_scene) {
      if (out_err) *out_err = lerr;
      return false;
    }
    auto new_sess = std::make_unique<thps::SkateSession>();
    if (!new_sess->init(*pkg, *new_scene, geo, "hawk.psx", opt.skater, &lerr, tables_pkg.get())) {
      if (out_err) *out_err = lerr;
      return false;
    }
    if (opt.fxdemo) new_sess->set_fx_demo(true);
    if (opt.timer) new_sess->set_timer_visible(true);
    new_sess->set_extended_moveset(settings.new_moveset);
    if (mixer && sfx_bank) new_sess->set_sound(mixer.get(), sfx_bank->level_id);

    auto new_r = std::make_unique<thps::Renderer>();
    if (!new_r->init(&lerr) || !new_r->upload(*new_scene, &lerr)) {
      if (out_err) *out_err = lerr;
      return false;
    }
    if (is_warehouse_plus_level(canon) && !new_r->enable_warehouse_plus(*new_scene, &lerr)) {
      if (out_err) *out_err = lerr;
      return false;
    }
    if (body) new_r->upload_character(body->mesh(), &lerr);
    new_r->set_overlay_text(help_shown ? help_lines : std::vector<std::string>{}, 2, 0);
    const Look new_look = look_from(new_scene->level(), opt);

    if (target_slot == 1) {
      if (peer.renderer) peer.renderer->release();
      peer.level_name = canon;
      peer.geometry = std::move(geo);
      peer.scene = std::move(new_scene);
      peer.renderer = std::move(new_r);
      peer.session = std::move(new_sess);
      peer.session2.reset();
      peer.look = new_look;
      peer.enemy_uploaded = false;
      if (skate2) init_p2_in_peer();
    } else {
      rp->release();
      if (!rp->init(&lerr) || !rp->upload(*new_scene, &lerr)) {
        if (out_err) *out_err = lerr;
        return false;
      }
      if (is_warehouse_plus_level(canon) && !rp->enable_warehouse_plus(*new_scene, &lerr)) {
        if (out_err) *out_err = lerr;
        return false;
      }
      if (body) rp->upload_character(body->mesh(), &lerr);
      rp->set_overlay_text(help_shown ? help_lines : std::vector<std::string>{}, 2, 0);
      new_r->release();
      opt.level = canon;
      opt.geometry = std::move(geo);
      scene = std::move(new_scene);
      skate = std::move(new_sess);
      look = new_look;
      enemy_mesh_uploaded = false;
      if (skate2) {
        auto s2 = std::make_unique<thps::SkateSession>();
        if (s2->init(*pkg, *scene, opt.geometry, "hawk.psx", opt.skater, &lerr, tables_pkg.get())) {
          if (opt.fxdemo) s2->set_fx_demo(true);
          if (opt.timer) s2->set_timer_visible(true);
          s2->set_extended_moveset(settings.new_moveset);
          if (mixer && sfx_bank) s2->set_sound(mixer.get(), sfx_bank->level_id);
          skate2 = std::move(s2);
        }
        if (body2 && rp->upload_enemy_mesh(body2->mesh(), &lerr)) enemy_mesh_uploaded = true;
      }
    }
    refresh_level_slots();
    std::printf("portal: preloaded slot %d level '%s' into memory\n", target_slot, canon.c_str());
    std::fflush(stdout);
    return true;
  };

  if (portal_mode) {
    const std::string dest = pick_portal_dest(*pkg, opt.level, opt.portal_dest);
    if (!dest.empty()) {
      std::string perr;
      if (!load_into_slot(1, dest, true, &perr)) {
        std::printf("portal: peer preload '%s' skipped (%s)\n", dest.c_str(), perr.c_str());
      } else {
        opt.portal_dest = peer.level_name;
      }
    }
  }

  // ---- experiments ----
  exper::Host experiments;
  if (!opt.no_experiments) experiments.create(opt.experiments);
  exper::Context ctx;
  ctx.session = skate.get();
  ctx.session2 = nullptr;
  ctx.character = body.get();
  ctx.character2 = nullptr;
  ctx.active_player = 0;
  ctx.renderer = rp;
  ctx.package = pkg.get();
  ctx.scene = scene.get();
  ctx.level_slots = level_slots.empty() ? nullptr : &level_slots;
  ctx.player_slot = player_slot;
  ctx.level_slots_gen = level_slots.empty() ? 0u : 1u;
  ctx.viewport_w = opt.width;
  ctx.viewport_h = opt.height;

  // Lazily spawns Player 2's Tony Hawk session + skinned mesh when 2-player split screen is activated.
  auto ensure_player2 = [&]() -> bool {
    if (!skate) return false;
    if (!skate2) {
      std::string err2;
      auto s2 = std::make_unique<thps::SkateSession>();
      if (!s2->init(*pkg, *scene, opt.geometry, "hawk.psx", opt.skater, &err2, tables_pkg.get())) {
        std::printf("2p: failed to init player 2 (%s)\n", err2.c_str());
        return false;
      }
      if (opt.fxdemo) s2->set_fx_demo(true);
      if (opt.timer) s2->set_timer_visible(true);
      s2->set_extended_moveset(settings.new_moveset);
      if (mixer && sfx_bank) s2->set_sound(mixer.get(), sfx_bank->level_id);
      // Offset P2 sideways from the start deck so both Tony Hawks spawn side by side cleanly.
      const thps::Vec3 fwd = s2->heading();
      const thps::Vec3 side = thps::normalize(thps::cross({0.0f, 1.0f, 0.0f}, fwd));
      auto& st2 = s2->mutable_skater().s;
      const int32_t ox = static_cast<int32_t>(std::lround(side.x * 65.0f * 4096.0f));
      const int32_t oz = static_cast<int32_t>(std::lround(side.z * 65.0f * 4096.0f));
      st2.pos.x += ox;
      st2.pos.z += oz;
      st2.old_pos = st2.prev_old_pos = st2.pos;
      skate2 = std::move(s2);

      if (body_pkg_ptr && !body2) {
        std::string berr;
        body2 = thps::Character::load(*body_pkg_ptr, skater_model_file, &berr);
        if (body2 && body2->set_animation(0)) {
          if (!enemy_mesh_uploaded && rp->upload_enemy_mesh(body2->mesh(), &berr)) {
            enemy_mesh_uploaded = true;
          }
        } else {
          body2.reset();
        }
      }
      ctx.character2 = body2.get();
      if (peer.scene) {
        init_p2_in_peer();
        refresh_level_slots();
        ++ctx.level_slots_gen;
      }
      std::printf("2p: Player 2 Tony Hawk joined!\n");
      std::fflush(stdout);
    }
    ctx.session2 = slot_session2(player_slot[1]);
    return true;
  };
  if (input_router && input_router->split_screen() && skate && !shot) {
    ensure_player2();
  }

  ctx.ghost_regular_model = settings.ghost_regular_model;
  if (!experiments.init(ctx, &err)) { report("%s\n", err.c_str()); return 1; }
  if (experiments.size() > 0) std::printf("experiments: %zu active\n", experiments.size());

  // ---- per-frame state pushed to the renderer ----
  thps::VideoReplay video_replay;
  std::vector<std::string> last_hud, last_exp;
  auto capture_skater_pose = [](const thps::SkateSession& sess, int slot) -> thps::ReplaySkaterPose {
    thps::ReplaySkaterPose rp_pose;
    const auto& st = sess.skater().s;
    rp_pose.pos = sess.position();
    rp_pose.heading = sess.heading();
    rp_pose.up = {static_cast<float>(st.up.x) / 4096.0f, -static_cast<float>(st.up.y) / 4096.0f, static_cast<float>(st.up.z) / 4096.0f};
    rp_pose.has_body_mat = sess.body_matrix(rp_pose.body_mat);
    rp_pose.anim_id = static_cast<uint32_t>(st.anim_id);
    rp_pose.anim_frame = static_cast<uint32_t>(st.anim_frame >> 16);
    rp_pose.flip_rad = static_cast<float>(st.flip_angle & 4095) * 6.2831853f / 4096.0f;
    rp_pose.grinding = (st.state == phys::kOnRail);
    rp_pose.hide_board = (st.state == phys::kWalking);
    rp_pose.manual_lift = (st.state == phys::kManual);
    rp_pose.level_slot = slot;
    return rp_pose;
  };
  auto capture_replay_frame = [&]() {
    thps::SkateSession* s1 = slot_session(player_slot[0]);
    if (!s1) return;
    thps::ReplayFrame rf;
    rf.p1 = capture_skater_pose(*s1, player_slot[0]);
    rf.game_cam = s1->camera_view();
    rf.fx = s1->fx_lines();
    if (thps::SkateSession* s2 = (ctx.session2 != nullptr) ? slot_session2(player_slot[1]) : nullptr) {
      rf.has_p2 = true;
      rf.p2 = capture_skater_pose(*s2, player_slot[1]);
      if (player_slot[1] == player_slot[0]) {
        const auto f2 = s2->fx_lines();
        rf.fx.insert(rf.fx.end(), f2.begin(), f2.end());
      }
    }
    rf.ghosts = ctx.ghost_snapshots;
    video_replay.record_frame(std::move(rf));
  };
  if (skate && !shot) capture_replay_frame();
  auto animate = [&]() {  // each skater's animation id and frame drive their model
    if (thps::SkateSession* s1 = slot_session(player_slot[0]); s1 && body) {
      const auto& st = s1->skater().s;
      body->set_animation(static_cast<uint32_t>(st.anim_id));
      skater_frame = static_cast<uint32_t>(st.anim_frame >> 16);
    }
    if (thps::SkateSession* s2 = slot_session2(player_slot[1]); s2 && body2 && ctx.session2) {
      const auto& st2 = s2->skater().s;
      body2->set_animation(static_cast<uint32_t>(st2.anim_id));
      skater2_frame = static_cast<uint32_t>(st2.anim_frame >> 16);
    }
  };
  auto skin_skater = [&](thps::Character& ch, uint32_t fr, const thps::SkateSession& sess) {
    thps::Vec3 p = sess.position();
    const auto& st = sess.skater().s;
    const bool hide_board = (st.state == phys::kWalking);
    if (st.state == phys::kManual) {
      p.x += (static_cast<float>(st.up.x) / 4096.0f) * 4.0f;
      p.y += (-static_cast<float>(st.up.y) / 4096.0f) * 4.0f;
      p.z += (static_cast<float>(st.up.z) / 4096.0f) * 4.0f;
    }
    const thps::Vec3 h = sess.heading();
    const float yaw = kPi + std::atan2(h.x, h.z);
    const float flip = static_cast<float>(st.flip_angle & 4095) * 6.2831853f / 4096.0f;
    float bm[9];
    if (sess.body_matrix(bm)) return ch.skin_oriented(fr, p, bm, 1.0f, flip, hide_board);
    return ch.skin(fr, p, yaw, 1.0f, flip, hide_board);
  };
  auto pose_bodies = [&]() {
    const int nslots = peer.scene ? 2 : 1;
    std::vector<ThpsVertex> p1_v, p2_v;
    if (thps::SkateSession* s1 = slot_session(player_slot[0]); s1 && body) {
      p1_v = skin_skater(*body, skater_frame, *s1);
      if (ctx.transform_character) ctx.transform_character(0, p1_v.data(), p1_v.size());
    }
    const bool p2_on = ctx.session2 != nullptr && body2 != nullptr && slot_session2(player_slot[1]) != nullptr;
    if (p2_on) {
      p2_v = skin_skater(*body2, skater2_frame, *slot_session2(player_slot[1]));
      if (ctx.transform_character) ctx.transform_character(1, p2_v.data(), p2_v.size());
    }
    for (int s = 0; s < nslots; ++s) {
      thps::Renderer* sr = slot_renderer(s);
      if (!sr) continue;
      if (!p1_v.empty() && player_slot[0] == s) sr->set_character_vertices(p1_v);
      else sr->clear_character();
      if (p2_on && player_slot[1] == s) sr->set_enemy_instances({p2_v});
      else sr->set_enemy_instances({});
    }
  };
  auto update_hud_for = [&](thps::Renderer* target_rp, const thps::SkateSession& sess, bool force_text) {
    if (hud_assets) {  // retail-style bitmap HUD at 512x240
      hud_canvas.clear();
      thps::draw_hud(hud_canvas, *hud_assets, sess.hud_data(), sess.hud_state());
      target_rp->set_hud_image(hud_canvas.data());
      return;
    }
    auto lines = sess.hud_lines();
    if (force_text || lines != last_hud) { target_rp->set_overlay_text(lines, 2, 1); last_hud = std::move(lines); }
  };
  auto sync_frame = [&](int w, int h) {  // single-player per-frame sync
    thps::SkateSession* s1 = slot_session(player_slot[0]);
    if (!s1) return;
    thps::Renderer* r1 = slot_renderer(player_slot[0]);
    ctx.active_player = 0;
    ctx.session = s1;
    ctx.scene = slot_scene(player_slot[0]);
    ctx.renderer = r1;
    ctx.viewport_w = w;
    ctx.viewport_h = h;
    game_view = s1->camera_view();
    use_game_view = true;
    r1->set_skater(s1->position(), s1->heading(), s1->skater().s.state == phys::kOnRail);
    r1->set_pickups(s1->pickup_positions());
    r1->set_fx(s1->fx_lines());
    if (s1->objects_dirty()) r1->update_level_vertices(s1->object_vertices());
    if (peer.scene) {
      const int other = 1 - player_slot[0];
      if (thps::SkateSession* os = slot_session(other); os && os->objects_dirty()) {
        slot_renderer(other)->update_level_vertices(os->object_vertices());
      }
    }
    pose_bodies();
    update_hud_for(r1, *s1, false);
    ctx.has_camera_override = false;
    ctx.has_clip_plane = false;
    auto exp_lines = experiments.render_overlay(ctx);
    if (ctx.has_camera_override) game_view = ctx.camera_override;
    if (exp_lines != last_exp) {
      r1->set_overlay_text(exp_lines, 2, 3);
      last_exp = std::move(exp_lines);
    } else {
      r1->set_overlay_text(last_exp, 2, 3);
    }
  };
  auto step = [&](phys::Input in1, const phys::Input* in2 = nullptr) {  // one fixed 30 Hz logic tick
    thps::SkateSession* s1 = slot_session(player_slot[0]);
    thps::SkateSession* s2 = (ctx.session2 != nullptr) ? slot_session2(player_slot[1]) : nullptr;
    ctx.session = s1;
    ctx.session2 = s2;
    ctx.scene = slot_scene(player_slot[0]);
    ctx.renderer = slot_renderer(player_slot[0]);
    ctx.input2 = s2 ? in2 : nullptr;
    experiments.fixed_tick(ctx, in1);
    if (s1) s1->tick(in1);
    if (s2) s2->tick(in2 ? *in2 : phys::Input{});
    ++ctx.tick;
    ctx.ghost_snapshots.clear();
    experiments.after_tick(ctx);
    if (ctx.powerwash_clean_pct > 0) {
      std::string newly_unlocked;
      if (settings.powerwash_locks.report_clean_percent(opt.level, ctx.powerwash_clean_pct, &newly_unlocked)) {
        ctx.powerwash_unlock_banner = newly_unlocked;
        std::printf("powerwash: 50%% clean reached on %s -> unlocked %s!\n", opt.level.c_str(), newly_unlocked.c_str());
      }
    }
    ctx.input2 = nullptr;
    // Refresh active pointers in case a seamless cross-level portal jump changed player_slot[0] or [1].
    ctx.session = slot_session(player_slot[0]);
    ctx.session2 = s2 ? slot_session2(player_slot[1]) : nullptr;
    ctx.scene = slot_scene(player_slot[0]);
    ctx.renderer = slot_renderer(player_slot[0]);
    animate();
    if (!shot) capture_replay_frame();
  };

  // ---- headless run: simulate --ticks, render once, write the PNG ----
  if (shot) {
    if (skate) {
      phys::Input in;
      auto has = [&](const char* tok) { return opt.hold.find(tok) != std::string::npos; };
      in.up = has("up");
      in.left = has("left");
      in.right = has("right");
      in.down = has("down");
      in.flip = has("flip");
      in.grab = has("grab");
      in.grind = has("grind");
      std::vector<int16_t> wav;  // --wav: 44100 / 30 = 1470 frames of the mixer per logic tick
      thps::OffscreenTarget dump_target;
      int dump_n = 0;
      if (has("special")) skate->charge_special();
      for (int t = 0; t < opt.ticks; ++t) {
        in.ollie = has("jump") && t % 40 == 0;  // tap every 40 ticks
        step(in);
        if (!opt.dump_dir.empty()) {  // every tick's frame, for demo videos
          if (!dump_target.fbo && !dump_target.create(opt.width, opt.height, &err)) { report("%s\n", err.c_str()); return 1; }
          sync_frame(opt.width, opt.height);
          glBindFramebuffer(GL_FRAMEBUFFER, dump_target.fbo);
          render_frame(*rp, cam, &game_view, opt.width, opt.height, look, static_cast<float>(t) * kTick);
          char name[512];
          std::snprintf(name, sizeof name, "%s/f%04d.png", opt.dump_dir.c_str(), dump_n++);
          thps::write_png(name, dump_target.read_rgba_top_first(), opt.width, opt.height);
        }
        if (!opt.wav.empty() && mixer) {
          const size_t at = wav.size();
          wav.resize(at + 1470 * 2);
          mixer->render(wav.data() + at, 1470);
        }
      }
      if (!opt.wav.empty()) {
        if (!mixer) std::printf("--wav needs sound (not --mute, and a THPS 1 package for the tables)\n");
        else if (write_wav(opt.wav, wav)) std::printf("wrote %s (%.1f s of audio)\n", opt.wav.c_str(), static_cast<double>(wav.size()) / 2 / 44100);
      }
      sync_frame(opt.width, opt.height);
      const thps::SkateSession* active_s = slot_session(player_slot[0]);
      const auto& st = active_s->skater().s;
      std::printf("skater after %d ticks: %s, pos (%d %d %d), speed %d u/t\n", opt.ticks, active_s->state_name(), st.pos.x >> 12, -(st.pos.y >> 12), st.pos.z >> 12,
                  phys::vec_speed(st.vel) >> 12);
    }
    thps::OffscreenTarget target;
    if (!target.create(opt.width, opt.height, &err)) { report("%s\n", err.c_str()); return 1; }
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    thps::Renderer* shot_rp = slot_renderer(player_slot[0]);
    Look shot_look = slot_look(player_slot[0]);
    if (ctx.has_clip_plane) {
      for (int i = 0; i < 4; ++i) shot_look.settings.clip_plane[i] = ctx.clip_plane[i];
    }
    render_frame(*shot_rp, cam, use_game_view ? &game_view : nullptr, opt.width, opt.height, shot_look,
                 static_cast<float>(opt.ticks) * kTick + 1.25f);
    const GLenum gl = glGetError();
    if (gl != GL_NO_ERROR) { report("GL error 0x%x\n", gl); return 1; }
    const std::vector<uint8_t> px = target.read_rgba_top_first();
    int clr[3];
    for (int c = 0; c < 3; ++c) clr[c] = static_cast<int>(std::lround(shot_look.clear[c] * 255.0f));
    size_t drawn = 0;
    for (size_t i = 0; i + 3 < px.size(); i += 4)
      if (std::abs(px[i] - clr[0]) > 2 || std::abs(px[i + 1] - clr[1]) > 2 || std::abs(px[i + 2] - clr[2]) > 2) ++drawn;
    std::printf("coverage: %.3f\n", static_cast<double>(drawn) / static_cast<double>(px.size() / 4));
    if (!thps::write_png(opt.screenshot, px, opt.width, opt.height)) { report("failed to write %s\n", opt.screenshot.c_str()); return 1; }
    std::printf("wrote %s (%dx%d)\n", opt.screenshot.c_str(), opt.width, opt.height);
    target.destroy();
    experiments.shutdown();
    if (peer.renderer) peer.renderer->release();
    rp->release();
    return 0;
  }

  // ---- interactive loop ----
  if (mixer) {
    std::string aerr;
    if (!audio_out.open(mixer.get(), &aerr)) std::printf("sound: no audio device (%s)\n", aerr.c_str());
  }
  SDL_SetWindowRelativeMouseMode(win.window, !skate);
  SDL_GL_SetSwapInterval(1);
  float speed = diag / 10.0f;
  bool running = true;
  int frame = 0;
  Uint64 last = SDL_GetTicksNS();
  const Uint64 loop_start_ns = last;
  float title_accum = 0, sim_accum = 0;
  int title_frames = 0;
  thps::PlayerInputRouter local_router;
  thps::PlayerInputRouter& router = input_router ? *input_router : local_router;
  MultiPadReader padr;
  padr.router = &router;
  padr.open_all();

  thps::StartMenu start_menu;
  {
    std::vector<std::string> menu_levels;
    for (const auto& l : list_levels(*pkg)) {
      if (!opt.skate || pkg->asset_type(level_asset_stem(l) + "_t.trg") == "TRG2") menu_levels.push_back(l);
    }
    std::string cur_mode = "all";
    if (opt.no_experiments) cur_mode = "none";
    else if (opt.experiments.size() == 1) cur_mode = lower(opt.experiments[0]);
    else if (opt.experiments.size() > 1) cur_mode = "custom";
    settings.powerwash_locks.init(menu_levels);
    start_menu.configure(std::move(menu_levels), opt.level, thps::build_mode_list(exper::Host::registered_names()), cur_mode, opt.skate);
    start_menu.set_powerwash_locks(&settings.powerwash_locks);
    if (peer.scene) start_menu.set_portal_dest(peer.level_name);
    start_menu.set_ghost_regular_model(settings.ghost_regular_model);
  }
  std::vector<std::string> last_menu;

  thps::VideoRecorder video_rec;
  Uint64 rec_start_ns = 0;
  uint64_t rec_slot = 0;
  std::string next_rec_path = opt.record;
  bool pending_record_auto = opt.record_auto;

  auto start_recording = [&](int rw, int rh, std::string* out_msg) -> bool {
    if (video_rec.active() || rw < 2 || rh < 2) return false;
    std::string rerr;
    if (!video_rec.start(rw, rh, thps::VideoRecorder::kDefaultFps, audio_out.is_open(), next_rec_path, &rerr)) {
      std::printf("video: failed to start recording (%s)\n", rerr.c_str());
      std::fflush(stdout);
      if (out_msg) *out_msg = rerr;
      return false;
    }
    next_rec_path.clear();  // subsequent toggles get fresh timestamped filenames
    if (audio_out.is_open()) {
      audio_out.set_tap([&](const int16_t* samples, int nframes) { video_rec.push_audio(samples, nframes); });
    }
    rec_start_ns = SDL_GetTicksNS();
    rec_slot = 0;
    std::printf("video: recording -> %s (%dx%d @ %d fps, %s, %s)\n", video_rec.output_path().c_str(), video_rec.width(), video_rec.height(),
                video_rec.fps(), thps::VideoRecorder::backend_name(video_rec.backend()), audio_out.is_open() ? "audio+video" : "video only");
    std::fflush(stdout);
    if (out_msg) *out_msg = "recording " + std::filesystem::path(video_rec.output_path()).filename().string();
    return true;
  };
  auto stop_recording = [&](std::string* out_msg) {
    if (!video_rec.active()) return;
    const std::string saved_path = video_rec.output_path();
    const double dur = video_rec.recorded_seconds();
    audio_out.set_tap(nullptr);
    std::string rerr;
    if (video_rec.stop(&rerr)) {
      std::error_code ec;
      const uintmax_t bytes = std::filesystem::file_size(saved_path, ec);
      std::printf("video: saved %s (%.1fs, %.2f MB)\n", saved_path.c_str(), dur, ec ? 0.0 : static_cast<double>(bytes) / (1024.0 * 1024.0));
      if (out_msg) *out_msg = "saved " + std::filesystem::path(saved_path).filename().string();
    } else {
      std::printf("video: stopped with error (%s)\n", rerr.c_str());
      if (out_msg) *out_msg = "rec error: " + rerr;
    }
    std::fflush(stdout);
  };

  auto skin_replay_pose = [&](thps::Character& ch, const thps::ReplaySkaterPose& rp_pose) {
    ch.set_animation(rp_pose.anim_id);
    thps::Vec3 p = rp_pose.pos;
    if (rp_pose.manual_lift) {
      p.x += rp_pose.up.x * 4.0f;
      p.y += rp_pose.up.y * 4.0f;
      p.z += rp_pose.up.z * 4.0f;
    }
    if (rp_pose.has_body_mat) {
      return ch.skin_oriented(rp_pose.anim_frame, p, rp_pose.body_mat, 1.0f, rp_pose.flip_rad, rp_pose.hide_board);
    }
    const float yaw = kPi + std::atan2(rp_pose.heading.x, rp_pose.heading.z);
    return ch.skin(rp_pose.anim_frame, p, yaw, 1.0f, rp_pose.flip_rad, rp_pose.hide_board);
  };
  auto enter_replay = [&]() -> bool {
    if (!video_replay.enter(thps::ReplayCamMode::Far)) return false;
    // Keep AudioOut running with muted mixer so F9 video recording in Replay stays cleanly A/V-synced.
    audio_out.pause(false);
    if (mixer) mixer->set_muted(true);
    SDL_SetWindowRelativeMouseMode(win.window, video_replay.cam_mode() == thps::ReplayCamMode::FreeCam);
    rp->set_hud_image(nullptr);
    rp->set_overlay_text({}, 2, 0);
    rp->set_overlay_text({}, 2, 1);
    rp->set_overlay_text({}, 2, 2);
    rp->set_overlay_text({}, 2, 3);
    if (peer.renderer) {
      peer.renderer->set_hud_image(nullptr);
      peer.renderer->set_overlay_text({}, 2, 0);
      peer.renderer->set_overlay_text({}, 2, 1);
      peer.renderer->set_overlay_text({}, 2, 2);
      peer.renderer->set_overlay_text({}, 2, 3);
    }
    last_menu.clear();
    return true;
  };
  auto exit_replay = [&]() {
    if (!video_replay.active()) return;
    video_replay.exit();
    ctx.replay_active = false;
    ctx.replay_ghosts = nullptr;
    SDL_SetWindowRelativeMouseMode(win.window, false);
    if (mixer) mixer->set_muted(!settings.sound_enabled);
    audio_out.pause(start_menu.is_open());
    rp->set_overlay_text(help_shown ? help_lines : std::vector<std::string>{}, 2, 0);
    rp->set_overlay_text({}, 2, 1);
    rp->set_overlay_text({}, 2, 2);
    rp->set_overlay_text({}, 2, 3);
    if (peer.renderer) {
      peer.renderer->set_overlay_text(help_shown ? help_lines : std::vector<std::string>{}, 2, 0);
      peer.renderer->set_overlay_text({}, 2, 1);
      peer.renderer->set_overlay_text({}, 2, 2);
      peer.renderer->set_overlay_text({}, 2, 3);
    }
    last_hud.clear();
    last_exp.clear();
    last_menu.clear();
    sim_accum = 0.0f;
    animate();
    pose_bodies();
  };

  auto on_menu_state_changed = [&](bool now_open) {
    if (!video_replay.active()) {
      audio_out.pause(now_open);
      if (!skate) SDL_SetWindowRelativeMouseMode(win.window, !now_open);
    }
    if (!now_open) sim_accum = 0.0f;
  };
  auto dispatch_menu = [&](thps::MenuKey mk) {
    const bool was_open = start_menu.is_open();
    const thps::MenuAction act = start_menu.on_key(mk);
    switch (act.kind) {
      case thps::MenuActionKind::None:
      case thps::MenuActionKind::Resume:
        break;
      case thps::MenuActionKind::Restart:
        if (thps::SkateSession* s1 = slot_session(player_slot[0])) s1->respawn();
        break;
      case thps::MenuActionKind::ToggleRecord: {
        std::string msg;
        if (video_rec.active()) {
          stop_recording(&msg);
          start_menu.set_status(msg);
        } else {
          int rw = 0, rh = 0;
          SDL_GetWindowSizeInPixels(win.window, &rw, &rh);
          if (start_recording(rw, rh, &msg)) {
            start_menu.close();  // jump straight back into skating while recording
          } else {
            start_menu.set_status(msg.empty() ? "cannot start recording" : msg);
          }
        }
        break;
      }
      case thps::MenuActionKind::VideoReplay:
        if (!enter_replay()) {
          start_menu.open();
          start_menu.set_status("no replay recorded yet");
        }
        break;
      case thps::MenuActionKind::SwitchLevel:
        if (act.broke_lock) settings.powerwash_locks.break_lock_name(act.level);
        if (next_level) *next_level = act.level;
        running = false;
        break;
      case thps::MenuActionKind::SetPortalDest: {
        const int cur_s = player_slot[0];
        const int dst_s = 1 - cur_s;
        std::string perr;
        if (load_into_slot(dst_s, act.level, true, &perr)) {
          ctx.level_slots = level_slots.empty() ? nullptr : &level_slots;
          ++ctx.level_slots_gen;
          if (player_slot[1] == dst_s && ctx.session2) {
            // Keep P2 cleanly spawned in the newly loaded destination level.
            ctx.session2 = slot_session2(dst_s);
          }
          start_menu.set_portal_dest(slot_name(dst_s));
          start_menu.set_status("portal linked -> " + slot_name(dst_s));
        } else {
          start_menu.set_status(perr.empty() ? "cannot link level" : perr);
        }
        break;
      }
      case thps::MenuActionKind::ToggleGhostModel:
        settings.ghost_regular_model = !settings.ghost_regular_model;
        ctx.ghost_regular_model = settings.ghost_regular_model;
        start_menu.set_ghost_regular_model(settings.ghost_regular_model);
        start_menu.set_status(settings.ghost_regular_model ? "ghost model: tony hawk" : "ghost model: translucent");
        break;
      case thps::MenuActionKind::SwitchMode:
        if (next_mode) *next_mode = act.mode;
        running = false;
        break;
      case thps::MenuActionKind::OptionToggleSplit:
        router.toggle_split_screen();
        if (router.split_screen()) {
          ensure_player2();
          start_menu.set_status("2p split screen on");
        } else {
          ctx.session2 = nullptr;
          if (enemy_mesh_uploaded) rp->set_enemy_instances({});
          start_menu.set_status("1p full screen");
        }
        break;
      case thps::MenuActionKind::OptionCycleP1:
        router.cycle_binding(0, act.dir);
        start_menu.clear_status();
        break;
      case thps::MenuActionKind::OptionCycleP2:
        router.cycle_binding(1, act.dir);
        start_menu.clear_status();
        break;
      case thps::MenuActionKind::OptionSwapSides:
        if (!router.split_screen()) router.set_split_screen(true);
        ensure_player2();
        router.swap_sides();
        start_menu.set_status("swapped p1 and p2 controls");
        break;
      case thps::MenuActionKind::OptionPassPadToP2:
        if (router.pass_pad_to_p2()) {
          ensure_player2();
          start_menu.set_status("p1: kb+mouse | p2: controller");
        } else {
          start_menu.set_status("no controller detected");
        }
        break;
      case thps::MenuActionKind::OptionToggleSound:
        settings.sound_enabled = !settings.sound_enabled;
        if (mixer) mixer->set_muted(!settings.sound_enabled);
        start_menu.set_status(settings.sound_enabled ? "sound on (50% vol)" : "sound off");
        break;
      case thps::MenuActionKind::OptionToggleMoveset:
        settings.new_moveset = !settings.new_moveset;
        if (skate) skate->set_extended_moveset(settings.new_moveset);
        if (skate2) skate2->set_extended_moveset(settings.new_moveset);
        if (peer.session) peer.session->set_extended_moveset(settings.new_moveset);
        if (peer.session2) peer.session2->set_extended_moveset(settings.new_moveset);
        if (skate) {
          help_lines = settings.new_moveset
                           ? std::vector<std::string>{"ARROWS / WASD  MOVE", "SPACE / ENTER  JUMP / RUN (WALK)", "Z GRIND   X FLIP   C GRAB",
                                                      "UP-DN NOSE MAN  DN-UP MAN  V/SHFT REVERT", "Q / E SPIN   Q+E GET OFF BOARD",
                                                      "R RESTART  TAB CAM  H HELP  ESC MENU",
                                                      "PAD: X JUMP SQ FLIP O GRAB TRI GRIND",
                                                      "PAD: R2 REVERT  L1+R1 OFF BOARD  START MENU"}
                           : std::vector<std::string>{"ARROWS / WASD  MOVE", "SPACE / ENTER  JUMP", "Z GRIND   X FLIP   C GRAB", "Q / E  SPIN",
                                                      "R RESTART  TAB CAMERA", "F9 RECORD  H HELP  ESC MENU",
                                                      "PAD: X JUMP SQ FLIP O GRAB TRI GRIND", "PAD: L1/R1 SPIN   START MENU"};
          if (help_shown) {
            rp->set_overlay_text(help_lines, 2, 0);
            if (peer.renderer) peer.renderer->set_overlay_text(help_lines, 2, 0);
          }
        }
        start_menu.set_status(settings.new_moveset ? "new moveset on" : "classic moveset (new moves off)");
        break;
      case thps::MenuActionKind::Quit:
        running = false;
        break;
    }
    if (running && start_menu.is_open() != was_open) on_menu_state_changed(start_menu.is_open());
  };

  while (running) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      padr.on_event(e);
      if (e.type == SDL_EVENT_QUIT) running = false;
      else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_F9) {
        std::string msg;
        if (video_rec.active()) {
          stop_recording(&msg);
        } else {
          int rw = 0, rh = 0;
          SDL_GetWindowSizeInPixels(win.window, &rw, &rh);
          start_recording(rw, rh, &msg);
        }
        if (start_menu.is_open() && !msg.empty()) start_menu.set_status(msg);
      } else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) {
        if (video_replay.active()) exit_replay();
        else dispatch_menu(start_menu.is_open() ? thps::MenuKey::Back : thps::MenuKey::Toggle);
      } else if (video_replay.active()) {
        if (e.type == SDL_EVENT_KEY_DOWN) {
          if (e.key.key == SDLK_BACKSPACE) {
            exit_replay();
          } else if (e.key.key == SDLK_SPACE || e.key.key == SDLK_P || e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) {
            video_replay.toggle_pause();
          } else if (e.key.key == SDLK_C || e.key.key == SDLK_TAB) {
            video_replay.cycle_cam_mode(1);
            SDL_SetWindowRelativeMouseMode(win.window, video_replay.cam_mode() == thps::ReplayCamMode::FreeCam);
          } else if (e.key.key == SDLK_F) {
            if (video_replay.cam_mode() == thps::ReplayCamMode::FixedFocus) {
              video_replay.drop_fixed_camera_near_player();
            } else {
              video_replay.set_cam_mode(thps::ReplayCamMode::FixedFocus);
              SDL_SetWindowRelativeMouseMode(win.window, false);
            }
          } else if (e.key.key == SDLK_LEFTBRACKET) {
            video_replay.step_speed(-1);
          } else if (e.key.key == SDLK_RIGHTBRACKET) {
            video_replay.step_speed(1);
          } else if (e.key.key == SDLK_HOME) {
            video_replay.jump_start();
          } else if (e.key.key == SDLK_END) {
            video_replay.jump_end();
          }
        } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
          if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST || e.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
            exit_replay();
          } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
            video_replay.toggle_pause();
          } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) {
            video_replay.cycle_cam_mode(1);
            SDL_SetWindowRelativeMouseMode(win.window, video_replay.cam_mode() == thps::ReplayCamMode::FreeCam);
          } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_WEST) {
            if (video_replay.cam_mode() == thps::ReplayCamMode::FixedFocus) {
              video_replay.drop_fixed_camera_near_player();
            } else {
              video_replay.set_cam_mode(thps::ReplayCamMode::FixedFocus);
              SDL_SetWindowRelativeMouseMode(win.window, false);
            }
          } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) {
            video_replay.step_speed(-1);
          } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
            video_replay.step_speed(1);
          } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
            std::string msg;
            if (video_rec.active()) {
              stop_recording(&msg);
            } else {
              int rw = 0, rh = 0;
              SDL_GetWindowSizeInPixels(win.window, &rw, &rh);
              start_recording(rw, rh, &msg);
            }
          }
        } else if (e.type == SDL_EVENT_MOUSE_MOTION && video_replay.cam_mode() == thps::ReplayCamMode::FreeCam) {
          video_replay.free_cam_look(e.motion.xrel * 0.0025f, -e.motion.yrel * 0.0025f);
        } else if (e.type == SDL_EVENT_MOUSE_WHEEL && video_replay.cam_mode() == thps::ReplayCamMode::FreeCam) {
          speed = std::max(diag / 400.0f, speed * (e.wheel.y > 0 ? 1.25f : 0.8f));
        }
      } else if (e.type == SDL_EVENT_FINGER_DOWN && start_menu.is_open()) {
        if (e.tfinger.y < 0.28f) dispatch_menu(thps::MenuKey::Up);
        else if (e.tfinger.y > 0.72f) dispatch_menu(thps::MenuKey::Down);
        else if (e.tfinger.x < 0.22f) dispatch_menu(thps::MenuKey::Left);
        else if (e.tfinger.x > 0.78f) dispatch_menu(thps::MenuKey::Right);
        else dispatch_menu(thps::MenuKey::Confirm);
      } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        const uint32_t pad_id = static_cast<uint32_t>(e.gbutton.which);
        if (skate && !start_menu.is_open() && router.on_pad_button_pressed(pad_id)) {
          ensure_player2();
          std::printf("2p: second controller joined! P1=%s | P2=%s\n", router.label_for(0).c_str(), router.label_for(1).c_str());
          std::fflush(stdout);
        } else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
          dispatch_menu(thps::MenuKey::Toggle);
        } else if (start_menu.is_open()) {
          if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP) dispatch_menu(thps::MenuKey::Up);
          else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN) dispatch_menu(thps::MenuKey::Down);
          else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) dispatch_menu(thps::MenuKey::Left);
          else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) dispatch_menu(thps::MenuKey::Right);
          else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) dispatch_menu(thps::MenuKey::Confirm);
          else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) dispatch_menu(thps::MenuKey::Back);
        } else if (skate) {
          const int owner = router.owner_of_pad(pad_id);
          thps::SkateSession* target = (owner == 1 && ctx.session2) ? slot_session2(player_slot[1]) : slot_session(player_slot[0]);
          if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK && target) target->toggle_camera();
          else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_TOUCHPAD && target) target->respawn();
        }
      } else if (start_menu.is_open()) {
        if (e.type == SDL_EVENT_KEY_DOWN) {
          if (e.key.key == SDLK_UP || e.key.key == SDLK_W) dispatch_menu(thps::MenuKey::Up);
          else if (e.key.key == SDLK_DOWN || e.key.key == SDLK_S) dispatch_menu(thps::MenuKey::Down);
          else if (e.key.key == SDLK_LEFT || e.key.key == SDLK_A) dispatch_menu(thps::MenuKey::Left);
          else if (e.key.key == SDLK_RIGHT || e.key.key == SDLK_D) dispatch_menu(thps::MenuKey::Right);
          else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE) dispatch_menu(thps::MenuKey::Confirm);
          else if (e.key.key == SDLK_BACKSPACE) dispatch_menu(thps::MenuKey::Back);
        }
      } else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_H && skate) {
        help_shown = !help_shown;
        rp->set_overlay_text(help_shown ? help_lines : std::vector<std::string>{}, 2, 0);
        if (peer.renderer) peer.renderer->set_overlay_text(help_shown ? help_lines : std::vector<std::string>{}, 2, 0);
      } else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_R && skate) {
        const int owner = router.owner_of_keyboard();
        if (owner == 1 && ctx.session2) slot_session2(player_slot[1])->respawn();
        else if (thps::SkateSession* s1 = slot_session(player_slot[0])) s1->respawn();
      } else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_TAB && skate) {
        const int owner = router.owner_of_keyboard();
        if (owner == 1 && ctx.session2) slot_session2(player_slot[1])->toggle_camera();
        else if (thps::SkateSession* s1 = slot_session(player_slot[0])) s1->toggle_camera();
      } else if (e.type == SDL_EVENT_MOUSE_MOTION && !skate) cam.look(e.motion.xrel * 0.0025f, -e.motion.yrel * 0.0025f);
      else if (e.type == SDL_EVENT_MOUSE_WHEEL) speed = std::max(diag / 400.0f, speed * (e.wheel.y > 0 ? 1.25f : 0.8f));
    }
    const Uint64 now = SDL_GetTicksNS();
    const Uint64 dt_ns = now - last;
    const float dt = static_cast<float>(dt_ns) * 1e-9f;
    const float elapsed_sec = static_cast<float>(now - loop_start_ns) * 1e-9f;
    last = now;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const SDL_MouseButtonFlags mouse_btns = (SDL_GetWindowFlags(win.window) & SDL_WINDOW_INPUT_FOCUS) ? SDL_GetMouseState(nullptr, nullptr) : 0;
    const bool split_active = skate && router.split_screen() && skate2 && ctx.session2 != nullptr;
    auto sample_input = [&](int player) -> phys::Input {
      phys::Input in;
      const thps::PlayerBinding& bind = router.binding(player);
      if (bind.uses_keyboard()) {
        in.left = keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A];
        in.right = keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D];
        in.up = keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_W];
        in.down = keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_S];
        in.ollie = keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_RETURN] || ((mouse_btns & SDL_BUTTON_LMASK) != 0);
        in.grind = keys[SDL_SCANCODE_Z] || ((mouse_btns & SDL_BUTTON_RMASK) != 0);
        in.flip = keys[SDL_SCANCODE_X] || ((mouse_btns & SDL_BUTTON_MMASK) != 0);
        in.grab = keys[SDL_SCANCODE_C];
        in.hold_spin_l = keys[SDL_SCANCODE_Q];
        in.hold_spin_r = keys[SDL_SCANCODE_E];
        in.revert = keys[SDL_SCANCODE_V] || keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
      }
      if (bind.has_pad()) {
        thps::PadSnapshot ps;
        phys::Input pin;
        if (padr.snapshot(bind.pad_id, &ps) && thps::pad_to_input(ps, &pin)) {
          in.left |= pin.left; in.right |= pin.right; in.up |= pin.up; in.down |= pin.down;
          in.ollie |= pin.ollie; in.flip |= pin.flip; in.grab |= pin.grab; in.grind |= pin.grind;
          in.hold_spin_l |= pin.hold_spin_l; in.hold_spin_r |= pin.hold_spin_r;
          in.revert |= pin.revert;
          in.sp_toggle |= pin.sp_toggle; in.sp_dodge |= pin.sp_dodge;  // L2 / R2 analog triggers (used by Portal etc.)
          if (pin.analog_x != 0) in.analog_x = pin.analog_x;
          if (pin.analog_y != 0) in.analog_y = pin.analog_y;
        }
      }
      return in;
    };
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win.window, &w, &h);
    float replay_scrub = 0.0f;
    if (video_replay.active()) {
      const bool fast_mod = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
      if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_J]) replay_scrub = fast_mod ? -4.0f : -2.0f;
      else if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_L]) replay_scrub = fast_mod ? 4.0f : 2.0f;

      // Sample first connected pad (or P1's bound pad) for analog L2/R2 scrub & Free Cam movement.
      float pad_mx = 0.0f, pad_mz = 0.0f, pad_rx = 0.0f, pad_ry = 0.0f;
      const uint32_t rpad_id = router.binding(0).has_pad() ? router.binding(0).pad_id : (padr.pads.empty() ? 0u : static_cast<uint32_t>(padr.pads[0].id));
      if (rpad_id != 0) {
        thps::PadSnapshot ps;
        if (padr.snapshot(rpad_id, &ps)) {
          if (ps.dpad_left) replay_scrub = -2.0f;
          else if (ps.dpad_right) replay_scrub = 2.0f;
          else if (ps.l2 > thps::kPadTriggerOn) replay_scrub = (ps.l2 > 22000) ? -4.0f : -2.0f;
          else if (ps.r2 > thps::kPadTriggerOn) replay_scrub = (ps.r2 > 22000) ? 4.0f : 2.0f;

          if (std::abs(ps.left_x) > 5000) pad_mx = static_cast<float>(ps.left_x) / 32767.0f;
          if (std::abs(ps.left_y) > 5000) pad_mz = -static_cast<float>(ps.left_y) / 32767.0f;
        }
        int16_t rx = 0, ry = 0;
        if (padr.right_stick(rpad_id, &rx, &ry)) {
          if (std::abs(rx) > 5000) pad_rx = static_cast<float>(rx) / 32767.0f;
          if (std::abs(ry) > 5000) pad_ry = -static_cast<float>(ry) / 32767.0f;
        }
      }
      video_replay.update(dt, replay_scrub);
      if (video_replay.cam_mode() == thps::ReplayCamMode::FreeCam) {
        const float mx = std::clamp(((keys[SDL_SCANCODE_D] ? 1.f : 0.f) - (keys[SDL_SCANCODE_A] ? 1.f : 0.f)) + pad_mx, -1.f, 1.f);
        const float mz = std::clamp(((keys[SDL_SCANCODE_W] ? 1.f : 0.f) - (keys[SDL_SCANCODE_S] ? 1.f : 0.f)) + pad_mz, -1.f, 1.f);
        const float my = (keys[SDL_SCANCODE_E] ? 1.f : 0.f) - (keys[SDL_SCANCODE_Q] ? 1.f : 0.f);
        const float mult = fast_mod ? 3.5f : (keys[SDL_SCANCODE_LCTRL] ? 0.30f : 1.f);
        video_replay.free_cam_move(mx, my, mz, speed * 0.65f * mult, dt);
        if (pad_rx != 0.0f || pad_ry != 0.0f) {
          video_replay.free_cam_look(pad_rx * 2.2f * dt, pad_ry * 1.8f * dt);
        }
      }
    } else if (!start_menu.is_open()) {
      if (skate) {
        sim_accum += dt;
        const phys::Input in1 = sample_input(0);
        const phys::Input in2 = split_active ? sample_input(1) : phys::Input{};
        int steps = 0;
        while (sim_accum >= kTick && steps < 4) {
          step(in1, split_active ? &in2 : nullptr);
          sim_accum -= kTick;
          ++steps;
        }
        if (steps == 4) sim_accum = 0;
        if (w > 0 && h > 0 && !split_active) sync_frame(w, h);
      } else {
        const float mx = (keys[SDL_SCANCODE_D] ? 1.f : 0.f) - (keys[SDL_SCANCODE_A] ? 1.f : 0.f);
        const float mz = (keys[SDL_SCANCODE_W] ? 1.f : 0.f) - (keys[SDL_SCANCODE_S] ? 1.f : 0.f);
        const float my = (keys[SDL_SCANCODE_E] ? 1.f : 0.f) - (keys[SDL_SCANCODE_Q] ? 1.f : 0.f);
        const float mult = keys[SDL_SCANCODE_LSHIFT] ? 4.f : (keys[SDL_SCANCODE_LCTRL] ? 0.25f : 1.f);
        cam.move(mx, my, mz, speed * mult, dt);
      }
    } else if (video_rec.active()) {
      rec_start_ns += dt_ns;  // pause recording clock alongside paused audio so A/V stays synced
    }
    thps::Renderer* active_rp = slot_renderer(player_slot[0]);
    if (peer.scene) {
      start_menu.set_current_level(slot_name(player_slot[0]));
      start_menu.set_portal_dest(slot_name(1 - player_slot[0]));
    }
    thps::OptionsView opt_view;
    opt_view.split_screen = router.split_screen();
    opt_view.left_label = router.label_for(0);
    opt_view.right_label = router.label_for(1);
    opt_view.detected_pads = router.pads().size();
    opt_view.sound_enabled = settings.sound_enabled;
    opt_view.new_moveset = settings.new_moveset;
    auto menu_lines = start_menu.render_lines(video_rec.active(), video_rec.recorded_seconds(), &opt_view);
    if (!split_active) {
      if (menu_lines != last_menu) {
        rp->set_overlay_text(menu_lines, 2, 2);
        if (peer.renderer) peer.renderer->set_overlay_text(menu_lines, 2, 2);
        last_menu = menu_lines;
      }
    }
    if (w > 0 && h > 0) {
      if (pending_record_auto) {
        pending_record_auto = false;
        start_recording(w, h, nullptr);
      }
      if (video_replay.active()) {
        const thps::ReplayFrame& rf = video_replay.current_frame();
        const int rslot = (rf.p1.level_slot == 1 && peer.renderer) ? 1 : 0;
        thps::Renderer* rep_rp = slot_renderer(rslot);
        Look rep_look = slot_look(rslot);
        const thps::CamView rep_cam = video_replay.compute_camera();

        // Pose P1 (and P2 if recorded) for the active replay frame.
        if (body) {
          auto p1_v = skin_replay_pose(*body, rf.p1);
          if (ctx.transform_character) ctx.transform_character(0, p1_v.data(), p1_v.size());
          rep_rp->set_character_vertices(p1_v);
        }
        if (rf.has_p2 && body2 && rf.p2.level_slot == rslot) {
          auto p2_v = skin_replay_pose(*body2, rf.p2);
          if (ctx.transform_character) ctx.transform_character(1, p2_v.data(), p2_v.size());
          rep_rp->set_enemy_instances({p2_v});
        } else {
          rep_rp->set_enemy_instances({});
        }
        rep_rp->set_skater(rf.p1.pos, rf.p1.heading, rf.p1.grinding);
        rep_rp->set_fx(rf.fx);

        // Sync recorded Ghosts (and any post-scene experiment layers) for this exact replay frame & camera.
        ctx.active_player = 0;
        ctx.renderer = rep_rp;
        ctx.scene = slot_scene(rslot);
        ctx.viewport_w = w;
        ctx.viewport_h = h;
        ctx.has_camera_override = false;
        ctx.has_clip_plane = false;
        ctx.replay_active = true;
        ctx.replay_ghosts = &rf.ghosts;
        ctx.replay_cam_pos = rep_cam.pos;
        (void)experiments.render_overlay(ctx);
        ctx.replay_active = false;
        ctx.replay_ghosts = nullptr;
        if (ctx.has_clip_plane) {
          for (int i = 0; i < 4; ++i) rep_look.settings.clip_plane[i] = ctx.clip_plane[i];
        }

        // Hide ALL UI cleanly whenever recording video in Replay Mode!
        const bool hide_ui = video_rec.active();
        rep_rp->set_hud_image(nullptr);
        rep_rp->set_overlay_text(video_replay.status_lines(hide_ui, video_rec.active(), replay_scrub), 2, 0);
        rep_rp->set_overlay_text(video_replay.help_lines(hide_ui), 2, 1);
        rep_rp->set_overlay_text({}, 2, 2);
        rep_rp->set_overlay_text({}, 2, 3);
        render_frame(*rep_rp, cam, &rep_cam, w, h, rep_look, static_cast<float>(video_replay.current_seconds()));
      } else if (split_active) {
        pose_bodies();
        const int nslots = peer.scene ? 2 : 1;
        for (int s = 0; s < nslots; ++s) {
          if (thps::SkateSession* ss = slot_session(s); ss && ss->objects_dirty()) {
            slot_renderer(s)->update_level_vertices(ss->object_vertices());
          }
        }

        const int vw0 = w / 2;
        const int vw1 = w - vw0;
        const int vxs[2] = {0, vw0};
        const int vws[2] = {vw0, vw1};
        thps::SkateSession* sessions[2] = {slot_session(player_slot[0]), slot_session2(player_slot[1])};

        rp->set_overlay_text({}, 2, 2);  // draw full-screen pause menu once after both halves
        if (peer.renderer) peer.renderer->set_overlay_text({}, 2, 2);
        for (int p = 0; p < 2; ++p) {
          thps::SkateSession* sp = sessions[p];
          const int ps_slot = player_slot[p];
          thps::Renderer* sp_rp = slot_renderer(ps_slot);
          const Look& sp_look = slot_look(ps_slot);
          const int vx = vxs[p], vw = vws[p];
          if (vw <= 0 || !sp || !sp_rp) continue;
          ctx.active_player = p;
          ctx.viewport_w = vw;
          ctx.viewport_h = h;
          const thps::CamView gv = sp->camera_view();
          sp_rp->set_skater(sp->position(), sp->heading(), sp->skater().s.state == phys::kOnRail);
          sp_rp->set_pickups(sp->pickup_positions());
          std::vector<thps::FxLine> slot_fx;
          if (player_slot[0] == ps_slot && sessions[0]) {
            const auto f1 = sessions[0]->fx_lines();
            slot_fx.insert(slot_fx.end(), f1.begin(), f1.end());
          }
          if (player_slot[1] == ps_slot && sessions[1]) {
            const auto f2 = sessions[1]->fx_lines();
            slot_fx.insert(slot_fx.end(), f2.begin(), f2.end());
          }
          sp_rp->set_fx(std::move(slot_fx));
          update_hud_for(sp_rp, *sp, true);
          const std::string tag = (p == 0 ? "P1 | " : "P2 | ") + router.label_for(p);
          sp_rp->set_overlay_text({tag}, 2, 0);
          ctx.has_camera_override = false;
          ctx.has_clip_plane = false;
          auto exp_lines = experiments.render_overlay(ctx);
          sp_rp->set_overlay_text(exp_lines, 2, 3);
          const thps::CamView use_gv = ctx.has_camera_override ? ctx.camera_override : gv;
          thps::RenderSettings sp_st = sp_look.settings;
          sp_st.cam_pos = use_gv.pos;
          sp_st.cam_right = use_gv.right;
          sp_st.cam_up = use_gv.up;
          sp_st.time_sec = elapsed_sec;
          if (ctx.has_clip_plane) {
            for (int i = 0; i < 4; ++i) sp_st.clip_plane[i] = ctx.clip_plane[i];
          }

          glEnable(GL_SCISSOR_TEST);
          glScissor(vx, 0, vw, h);
          glViewport(vx, 0, vw, h);
          glClearColor(sp_look.clear[0], sp_look.clear[1], sp_look.clear[2], 1.0f);
          glClearDepthf(1.0f);
          glDepthMask(GL_TRUE);
          glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
          const float aspect = static_cast<float>(vw) / static_cast<float>(h);
          sp_rp->draw(thps::perspective(use_gv.vfov, aspect, kNear, kFar) * use_gv.view(), sp_st);
          glDisable(GL_SCISSOR_TEST);
        }
        ctx.active_player = 0;
        // Crisp 2px center divider line between Left (P1) and Right (P2).
        glEnable(GL_SCISSOR_TEST);
        glScissor(std::max(0, vw0 - 1), 0, 2, h);
        glClearColor(0.05f, 0.07f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);

        if (!menu_lines.empty()) {
          glViewport(0, 0, w, h);
          active_rp->set_overlay_text(menu_lines, 2, 2);
          active_rp->draw_panel_only(2);
          last_menu = menu_lines;
        } else {
          last_menu.clear();
        }
      } else {
        Look cur_look = slot_look(player_slot[0]);
        if (ctx.has_clip_plane) {
          for (int i = 0; i < 4; ++i) cur_look.settings.clip_plane[i] = ctx.clip_plane[i];
        }
        render_frame(*active_rp, cam, use_game_view ? &game_view : nullptr, w, h, cur_look, elapsed_sec);
      }
      if (video_rec.active() && !start_menu.is_open()) {
        const int cap_w = w & ~1;
        const int cap_h = h & ~1;
        if (cap_w != video_rec.width() || cap_h != video_rec.height()) {
          std::printf("video: window resized, finalizing clip\n");
          stop_recording(nullptr);
        } else {
          const double elapsed = static_cast<double>(SDL_GetTicksNS() - rec_start_ns) * 1e-9;
          const uint64_t target_slots = static_cast<uint64_t>(elapsed * static_cast<double>(video_rec.fps())) + 1u;
          if (rec_slot < target_slots) {
            std::vector<uint8_t> frame_buf(static_cast<size_t>(cap_w) * static_cast<size_t>(cap_h) * 4u);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, cap_w, cap_h, GL_RGBA, GL_UNSIGNED_BYTE, frame_buf.data());
            const uint64_t emit = std::min<uint64_t>(4u, target_slots - rec_slot);
            for (uint64_t k = 0; k + 1u < emit; ++k) video_rec.push_frame(frame_buf, true);
            video_rec.push_frame(std::move(frame_buf), true);
            rec_slot = target_slots;
          }
        }
      }
    }
    SDL_GL_SwapWindow(win.window);

    title_accum += dt;
    ++title_frames;
    if (title_accum >= 0.5f) {
      char title[200];
      char rec_tag[32] = "";
      if (video_rec.active()) {
        const int sec = static_cast<int>(video_rec.recorded_seconds());
        std::snprintf(rec_tag, sizeof rec_tag, " | REC %d:%02d", sec / 60, sec % 60);
      }
      if (video_replay.active()) {
        std::snprintf(title, sizeof title, "THPS sandbox - VIDEO REPLAY (%s) | %.1fs / %.1fs | %.0f fps%s",
                      thps::VideoReplay::cam_mode_name(video_replay.cam_mode()), video_replay.current_seconds(),
                      video_replay.duration_seconds(), title_frames / title_accum, rec_tag);
      } else if (split_active) {
        std::snprintf(title, sizeof title, "THPS sandbox - 2P split | %.0f fps | P1 %d | P2 %d%s", title_frames / title_accum,
                      slot_session(player_slot[0])->scoring().total_score, slot_session2(player_slot[1])->scoring().total_score, rec_tag);
      } else if (skate) {
        thps::SkateSession* s1 = slot_session(player_slot[0]);
        std::snprintf(title, sizeof title, "THPS sandbox - skate (%s) | %.0f fps | %s | score %d%s", slot_name(player_slot[0]).c_str(),
                      title_frames / title_accum, s1->state_name(), s1->scoring().total_score, rec_tag);
      } else {
        std::snprintf(title, sizeof title, "THPS sandbox - viewer | %.0f fps | pos %.0f %.0f %.0f%s", title_frames / title_accum, cam.pos.x, cam.pos.y,
                      cam.pos.z, rec_tag);
      }
      SDL_SetWindowTitle(win.window, title);
      title_accum = 0;
      title_frames = 0;
    }
    if (opt.frames >= 0 && ++frame >= opt.frames) running = false;
  }
  stop_recording(nullptr);
  experiments.shutdown();
  if (peer.renderer) peer.renderer->release();
  rp->release();
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  if (!parse(argc, argv, &opt) || (opt.package.empty() && !opt.list_pads && !opt.list_experiments)) {
    report("usage: %s <game.thpkg|disc.bin|disc.cue> [--level NAME | --list-levels] [--skate [--skater N] [--tables thps1.thpkg]] [--geometry a.psx].. [--library b.psx].. "
           "[--trg level_t.trg] [--overlay] [--fog] [--spawn] [--screenshot out.png [--ticks N] [--hold up,jump,..]] [--width W] [--height H] "
           "[--cam x y z yaw pitch] [--frames N] [--mute] [--no-help] [--text-hud] [--timer] [--wav out.wav] [--dump-frames DIR] [--record [OUT]] "
           "[--list-pads] [--list-experiments] [--experiment NAME|none].. [--classic] [--mode-select]\nTip: pass your own .bin/.cue/.img/.iso directly (or use thps-launcher / thps-extract pack) to build a .thpkg.\n",
           argv[0]);
    return 2;
  }
  // Dragging a .bin/.cue/.img/.iso directly onto thps_viewer (with no other flags) builds and boots straight into --skate!
  if (argc == 2 && is_disc_image_path(opt.package)) opt.skate = true;
  if (opt.list_experiments) {
    const auto names = exper::Host::registered_names();
    std::printf("experiments: %zu registered\n", names.size());
    for (const auto& n : names) std::printf("  %s\n", n.c_str());
    return 0;
  }
  std::string err;
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");  // a pad keeps working when the window is not focused
  SDL_InitSubSystem(SDL_INIT_GAMEPAD);                           // optional: without it the game is keyboard-only
  if (opt.list_pads) {
    for (int k = 0; k < 20; ++k) { SDL_PumpEvents(); SDL_Delay(25); }  // give Bluetooth pads a moment to report
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    std::printf("gamepads: %d\n", n);
    for (int k = 0; k < n; ++k) {
      const char* name = SDL_GetGamepadNameForID(ids[k]);
      std::printf("  %d: %s\n", k, name ? name : "?");
    }
    SDL_free(ids);
    return 0;
  }
  if (!ensure_package_built(&opt, &err)) {
    report("%s\n", err.c_str());
    return 1;
  }
  if (opt.list_levels) {
    auto pkg = thps::Package::open(opt.package, &err);
    if (!pkg) { report("%s\n", err.c_str()); return 1; }
    for (const auto& l : list_levels(*pkg)) std::printf("%s\n", l.c_str());
    return 0;
  }
  thps::GlWindow win;
  if (!win.create("THPS sandbox", opt.width, opt.height, !opt.screenshot.empty(), &err)) {
    report("%s\n", err.c_str());
    return 1;
  }
  thps::PlayerInputRouter input_router;
  GameSettings game_settings;
  game_settings.sound_enabled = !opt.mute;
  game_settings.new_moveset = true;
  game_settings.ghost_regular_model = opt.ghost_regular_model;
  if (opt.skate && opt.screenshot.empty() && opt.frames < 0 && (!opt.mode_given || opt.mode_select)) {
    if (!run_boot_mode_select(win, &opt, &game_settings.powerwash_locks)) {
      win.destroy();
      return 0;
    }
    game_settings.ghost_regular_model = opt.ghost_regular_model;
  }
  int code = 0;
  while (true) {
    std::string next_level, next_mode;
    code = run(win, opt, &input_router, &game_settings, &next_level, &next_mode);
    if (code != 0 || (next_level.empty() && next_mode.empty())) break;
    if (!next_level.empty()) {
      opt.level = next_level;
      opt.level_given = true;
      opt.geometry.clear();
      opt.library.clear();
      opt.trg.clear();
      opt.restart.clear();
    }
    if (!next_mode.empty()) {
      opt.experiments.clear();
      opt.mode_given = true;
      if (next_mode == "none") {
        opt.no_experiments = true;
      } else {
        opt.no_experiments = false;
        opt.experiments.push_back(next_mode);
      }
    }
    opt.record_auto = false;
    opt.record.clear();
  }
  win.destroy();
  return code;
}
