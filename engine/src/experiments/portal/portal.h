// Dual-portal proof of concept (experimental, ADR-085): two independent portal pairs, an orb that places the player's
// pair on walls, the exact rigid transform through a linked pair, and the swept traversal test. Pure logic: no GL, no
// SDL, no FFI. Geometry is Y-up float64 in whole world units (the renderer's space); the physics side is PS1 space
// (Q20.12, +Y down) and the conversion happens in the helpers below. Clean-room: written from the task description.
//
//   Set 1, level links:   Purple <-> Gold    (menu driven, freestanding, one portal in each scene)
//   Set 2, player portals: Blue  <-> Orange  (orb fired, wall only, in-level and cross-level)
//
// A portal is an upright oval: `normal` is its horizontal facing (the side you enter from), `center` its middle,
// `half_w` x `half_h` its size. A traveller crosses from the front side to the back side and leaves the partner through
// *its* front side: M = T_B * R180(Y) * T_A^-1, which for upright portals is a yaw rotation plus a translation.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "physics/collision.h"
#include "physics/fixed.h"
#include "physics/skater.h"

namespace thps::phys {

struct P3 {
  double x = 0, y = 0, z = 0;
};
inline P3 operator+(P3 a, P3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline P3 operator-(P3 a, P3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline P3 operator*(P3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(P3 a, P3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double len(P3 a);
P3 unit(P3 a);

// Physics (Q20.12, +Y down) <-> portal space (whole units, +Y up).
P3 to_p3(Vec3i q12);
Vec3i from_p3(P3 p);
P3 normal_to_p3(Vec3s n);  // Q4.12 face normal
P3 normal_to_p3(Vec3i n);  // the widened normal of a Hit

// Colours. Blue / Orange are P1's pair (orb fired); Cyan / Magenta are P2's independent pair (orb fired);
// Purple / Green / Gold are the three level-link slots of a level (slot 0 = Purple, 1 = Green, 2 = Gold).
enum class PortalId : int { Blue = 0, Orange = 1, Purple = 2, Green = 3, Gold = 4, Cyan = 5, Magenta = 6 };
constexpr int kLinkSlots = 3;
constexpr size_t kPlayerPortals = 4;  // [0]=Blue, [1]=Orange (P1), [2]=Cyan, [3]=Magenta (P2)
inline bool is_player_portal(PortalId id) {
  return id == PortalId::Blue || id == PortalId::Orange || id == PortalId::Cyan || id == PortalId::Magenta;
}
inline int player_portal_index(PortalId id) {
  switch (id) {
    case PortalId::Blue: return 0;
    case PortalId::Orange: return 1;
    case PortalId::Cyan: return 2;
    case PortalId::Magenta: return 3;
    default: return 0;
  }
}
inline PortalId slot_color(int slot) { return static_cast<PortalId>(2 + slot); }
inline PortalId player_partner(PortalId id) {
  switch (id) {
    case PortalId::Blue: return PortalId::Orange;
    case PortalId::Orange: return PortalId::Blue;
    case PortalId::Cyan: return PortalId::Magenta;
    case PortalId::Magenta: return PortalId::Cyan;
    default: return PortalId::Blue;
  }
}
const char* portal_name(PortalId id);
void portal_rgb(PortalId id, float rgb[3]);  // glow colour

constexpr double kPortalHalfW = 105.0, kPortalHalfH = 145.0;  // the oval, whole units (ADR-093: a third larger than the first version)
// Forgiveness: a skater who only just misses still goes through. The crossing test and the hole cut in the wall are this much larger than the
// drawn oval, so a skater inside the glow, or a little outside it, is never stopped by the rim.
constexpr double kPortalForgive = 1.3;
constexpr double kPortalRefLift = 56.0;  // the point of a skater tested against the oval: roughly his chest above the board
constexpr double kPortalWallOffset = 1.5;                   // flush to the wall, a little in front
constexpr int kPortalCooldownTicks = 10;                    // no re-entry for a third of a second
constexpr double kExitEpsilon = 6.0;                        // out of the exit plane along its normal

struct Portal {
  PortalId id = PortalId::Blue;
  int uid = -1;      // index in PortalSet::portals, stable
  int partner = -1;  // uid of the portal on the other side (Blue <-> Orange always; level links by the world graph)
  int slot = -1;     // level-link slot 0..2, -1 for the player's pair
  bool live = false;
  bool on_wall = false;  // placed on a wall by an orb (it opens the wall's collision); false: freestanding
  int scene_id = -1;
  P3 center, normal{0, 0, 1};
  double half_w = kPortalHalfW, half_h = kPortalHalfH;
  std::string label;  // level-link destination shown above the rim ("-> HANGAR")
  P3 tangent() const { return {normal.z, 0, -normal.x}; }  // horizontal, across the oval
  // Plane through the centre facing along `normal`: >0 in front.
  double side(P3 p) const { return dot(p - center, normal); }
  // Is the point on the plane (projected) inside the oval, scaled by `grow`?
  bool inside_oval(P3 p, double grow = 1.0) const;
};

// The rigid map between a linked pair: yaw rotation (cos, sin) about the vertical plus the two centres.
struct Xf {
  double c = 1, s = 0;
  P3 from, to;
  P3 vec(P3 v) const { return {c * v.x - s * v.z, v.y, s * v.x + c * v.z}; }
  P3 point(P3 p) const { return to + vec(p - from); }
  Xf inverse() const { return {c, -s, to, from}; }
};
// A leaves through B: R maps A's facing onto the reverse of B's facing, the centres map onto each other.
Xf make_xf(const Portal& a, const Portal& b);

// Fixed-point application (Q20.12, +Y down; the yaw is applied in the XZ plane, the rotation sense is unchanged by the Y flip).
Vec3i xf_point(const Xf& x, Vec3i p);
Vec3i xf_vec(const Xf& x, Vec3i v);
Vec3s xf_normal(const Xf& x, Vec3s n);
Mat3 xf_mat3(const Xf& x, const Mat3& m);
// Moves a skater through the pair: position, history, velocity, orientation basis and normals; leaves state and tricks alone.
void xf_skater(SkaterState& s, const Xf& x);

// The orb: fast, no gravity, one swept ray per tick.
constexpr double kOrbSpeed = 220.0;  // units per tick
constexpr int kOrbMaxTicks = 40;
struct Orb {
  bool live = false;
  PortalId color = PortalId::Orange;
  int scene_id = -1;
  P3 pos, dir{0, 0, 1};
  int age = 0;
};

struct PortalEvent {
  enum Kind { Placed, Fizzled, Crossed, Linked } kind = Placed;
  PortalId id = PortalId::Blue;
  P3 where;  // hit point (sparks) or the crossing point
  const char* why = "";
};

struct Crossing {
  int entry = -1, exit = -1;  // portal uids
  PortalId entry_id = PortalId::Blue, exit_id = PortalId::Orange;
  Portal exit_portal;  // a copy, for the exit epsilon
  Xf xf;
  P3 at;  // where the swept segment met the entry plane
  bool cross_scene = false;
};

// Maps `p` through the crossing and keeps it kExitEpsilon in front of the exit plane.
P3 crossing_point(const Crossing& c, P3 p);

class PortalSet {
 public:
  PortalSet();
  std::vector<Portal> portals;        // [0..3] Blue/Orange (P1) & Cyan/Magenta (P2), then level-link portals
  PortalId queue = PortalId::Orange;  // the next orb's colour; flips only on a placement
  Orb orb;
  int tick_no = 0;
  int cooldown_until = -1;     // P1 crossing cooldown
  int cooldown_until_p2 = -1;  // P2 independent crossing cooldown
  std::vector<PortalEvent> events;  // drained by the caller

  // Player portals (Blue/Orange for P1, Cyan/Magenta for P2).
  const Portal& get(PortalId id) const { return portals[static_cast<size_t>(player_portal_index(id))]; }
  Portal& get(PortalId id) { return portals[static_cast<size_t>(player_portal_index(id))]; }
  bool linked(PortalId id) const { return linked(get(id)); }
  bool linked(const Portal& p) const { return p.live && p.partner >= 0 && portals[static_cast<size_t>(p.partner)].live; }
  const Portal* partner_of(const Portal& p) const { return p.partner >= 0 ? &portals[static_cast<size_t>(p.partner)] : nullptr; }
  // The level-link portal of (scene, slot), or null.
  const Portal* link_portal(int scene_id, int slot) const;
  Portal* link_portal(int scene_id, int slot);

  // A freestanding portal standing on the floor under (x, z) when there is one, else with its centre at `y`.
  void place_free(PortalId id, int scene_id, P3 where, P3 facing, const CollisionWorld* world);
  // The level-link portal of (scene, slot): created or moved, freestanding. Its partner is set by `connect`.
  Portal& place_link(int scene_id, int slot, P3 where, P3 facing, const CollisionWorld* world, const std::string& label);
  void connect(int uid_a, int uid_b) { portals[static_cast<size_t>(uid_a)].partner = uid_b; portals[static_cast<size_t>(uid_b)].partner = uid_a; }
  void disconnect(int uid) {
    Portal& p = portals[static_cast<size_t>(uid)];
    if (p.partner >= 0 && portals[static_cast<size_t>(p.partner)].partner == uid) portals[static_cast<size_t>(p.partner)].partner = -1;
    p.partner = -1;
  }
  void remove_scene(int scene_id);  // every portal of that scene goes (a scene leaving the pool)
  void remove_link(int scene_id, int slot);

  // Fires the queued colour from `from` along `dir` (horizontal unit). Returns false while an orb is unresolved (it is resolved by the
  // next `step_orb`, so one per tick at most).
  bool fire(int scene_id, P3 from, P3 dir);
  // Fires an explicit player portal colour (`PortalId::Blue` or `PortalId::Orange`) directly.
  bool fire_color(PortalId color, int scene_id, P3 from, P3 dir);
  // The shot, resolved at once like a hitscan (ADR-093: the orb used to fly for up to 40 ticks and a second shot was refused meanwhile):
  // queues `Placed` / `Fizzled` events and flips the queue on a placement. `step_orb_once` is one 220-unit leg of it.
  void step_orb(int scene_id, const CollisionWorld& world);
  void step_orb_once(int scene_id, const CollisionWorld& world);
  // Places `id` on the wall hit at `hit` (Y-up) with face normal `n`; false and `why` when the spot is not valid.
  bool place_on_wall(PortalId id, int scene_id, P3 hit, P3 n, const CollisionWorld& world, const char** why);

  // The swept test `prev -> cur` (Y-up reference point of the traveller) against every live, linked portal of `scene_id`,
  // front to back, within the oval, with per-player re-entry cooldown (player_idx: 0 = P1, 1 = P2).
  bool find_crossing(int scene_id, P3 prev, P3 cur, Crossing* out) { return find_crossing_for(0, scene_id, prev, cur, out); }
  bool find_crossing_for(int player_idx, int scene_id, P3 prev, P3 cur, Crossing* out);
  void commit_crossing() { commit_crossing_for(0); }
  void commit_crossing_for(int player_idx) {
    if (player_idx == 1) cooldown_until_p2 = tick_no + kPortalCooldownTicks;
    else cooldown_until = tick_no + kPortalCooldownTicks;
  }
  void next_tick() { ++tick_no; }

  // Collision cut-outs of the wall portals of `scene_id` that are linked (the skater can leave through the wall).
  std::vector<Aperture> apertures(int scene_id) const;
};

}  // namespace thps::phys
