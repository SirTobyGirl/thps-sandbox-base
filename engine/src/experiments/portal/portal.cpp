// Dual-portal proof of concept (ADR-085): see portal.h.
#include "experiments/portal/portal.h"

#include <algorithm>
#include <cmath>

namespace thps::phys {

double len(P3 a) { return std::sqrt(dot(a, a)); }
P3 unit(P3 a) {
  const double l = len(a);
  return l > 1e-12 ? a * (1.0 / l) : P3{0, 0, 1};
}

P3 to_p3(Vec3i q) { return {q.x / 4096.0, -q.y / 4096.0, q.z / 4096.0}; }
Vec3i from_p3(P3 p) {
  return {static_cast<int32_t>(std::lround(p.x * 4096.0)), static_cast<int32_t>(std::lround(-p.y * 4096.0)), static_cast<int32_t>(std::lround(p.z * 4096.0))};
}
P3 normal_to_p3(Vec3s n) { return {n.x / 4096.0, -n.y / 4096.0, n.z / 4096.0}; }
P3 normal_to_p3(Vec3i n) { return {n.x / 4096.0, -n.y / 4096.0, n.z / 4096.0}; }

const char* portal_name(PortalId id) {
  switch (id) {
    case PortalId::Blue: return "BLUE";
    case PortalId::Orange: return "ORANGE";
    case PortalId::Purple: return "PURPLE";
    case PortalId::Green: return "GREEN";
    case PortalId::Gold: return "GOLD";
    case PortalId::Cyan: return "CYAN";
    case PortalId::Magenta: return "MAGENTA";
  }
  return "?";
}

void portal_rgb(PortalId id, float rgb[3]) {
  static const float c[7][3] = {
      {0.15f, 0.55f, 1.0f},   // Blue (P1)
      {1.0f, 0.55f, 0.1f},    // Orange (P1)
      {0.7f, 0.2f, 0.95f},    // Purple (Level Link)
      {0.2f, 0.9f, 0.35f},    // Green (Level Link)
      {1.0f, 0.82f, 0.15f},   // Gold (Level Link)
      {0.08f, 0.92f, 0.88f},  // Cyan (P2)
      {0.98f, 0.22f, 0.72f},  // Magenta (P2)
  };
  const int idx = std::clamp(static_cast<int>(id), 0, 6);
  for (int i = 0; i < 3; ++i) rgb[i] = c[idx][i];
}

bool Portal::inside_oval(P3 p, double grow) const {
  const P3 d = p - center;
  const double u = dot(d, tangent()) / (half_w * grow), v = d.y / (half_h * grow);
  return u * u + v * v <= 1.0;
}

Xf make_xf(const Portal& a, const Portal& b) {
  const double ax = a.normal.x, az = a.normal.z, bx = -b.normal.x, bz = -b.normal.z;
  const double la = std::sqrt(ax * ax + az * az), lb = std::sqrt(bx * bx + bz * bz);
  Xf x;
  if (la > 1e-9 && lb > 1e-9) {
    x.c = (ax * bx + az * bz) / (la * lb);
    x.s = (ax * bz - az * bx) / (la * lb);
  }
  x.from = a.center;
  x.to = b.center;
  return x;
}

P3 crossing_point(const Crossing& c, P3 p) {
  P3 q = c.xf.point(p);
  const double s = c.exit_portal.side(q);
  if (s < kExitEpsilon) q = q + c.exit_portal.normal * (kExitEpsilon - s);
  return q;
}

Vec3i xf_point(const Xf& x, Vec3i p) { return from_p3(x.point(to_p3(p))); }

Vec3i xf_vec(const Xf& x, Vec3i v) {
  return {static_cast<int32_t>(std::lround(x.c * v.x - x.s * v.z)), v.y, static_cast<int32_t>(std::lround(x.s * v.x + x.c * v.z))};
}

Vec3s xf_normal(const Xf& x, Vec3s n) {
  const Vec3i r = xf_vec(x, widen(n));
  return {static_cast<int16_t>(r.x), static_cast<int16_t>(r.y), static_cast<int16_t>(r.z)};
}

Mat3 xf_mat3(const Xf& x, const Mat3& m) {
  Mat3 r = m;
  for (int c = 0; c < 3; ++c) r.set_col(c, xf_vec(x, m.col(c)));
  return r;
}

void xf_skater(SkaterState& s, const Xf& x) {
  s.pos = xf_point(x, s.pos);
  s.old_pos = s.prev_old_pos = s.pos;  // no motion history across the gate
  s.safe_pos = xf_point(x, s.safe_pos);
  s.vel = xf_vec(x, s.vel);
  s.prev_vel = xf_vec(x, s.prev_vel);
  s.acc = xf_vec(x, s.acc);
  s.front = xf_vec(x, s.front);
  s.right = xf_vec(x, s.right);
  s.up = xf_vec(x, s.up);
  s.rot_mat = xf_mat3(x, s.rot_mat);
  s.old_rot_mat = xf_mat3(x, s.old_rot_mat);
  s.target_normal = xf_normal(x, s.target_normal);
  s.smoothed_normal = xf_normal(x, s.smoothed_normal);
  s.poly_normal = xf_normal(x, s.poly_normal);
  s.wall_normal = xf_normal(x, s.wall_normal);
  s.turn_lock_vec = xf_vec(x, s.turn_lock_vec);
  s.fall_line = xf_vec(x, s.fall_line);
}

PortalSet::PortalSet() {
  portals.resize(kPlayerPortals);
  const PortalId ids[kPlayerPortals] = {PortalId::Blue, PortalId::Orange, PortalId::Cyan, PortalId::Magenta};
  const int partners[kPlayerPortals] = {1, 0, 3, 2};
  for (size_t i = 0; i < kPlayerPortals; ++i) {
    portals[i].id = ids[i];
    portals[i].uid = static_cast<int>(i);
    portals[i].partner = partners[i];
  }
}

const Portal* PortalSet::link_portal(int scene_id, int slot) const {
  for (size_t i = kPlayerPortals; i < portals.size(); ++i)
    if (portals[i].scene_id == scene_id && portals[i].slot == slot) return &portals[i];
  return nullptr;
}
Portal* PortalSet::link_portal(int scene_id, int slot) {
  for (size_t i = kPlayerPortals; i < portals.size(); ++i)
    if (portals[i].scene_id == scene_id && portals[i].slot == slot) return &portals[i];
  return nullptr;
}

void PortalSet::remove_scene(int scene_id) {
  for (Portal& p : portals)
    if (p.scene_id == scene_id) {
      p.live = false;
      if (p.slot >= 0) {  // a level-link portal: unhook its partner and free the slot for reuse
        disconnect(p.uid);
        p.scene_id = -1;
        p.slot = -1;
      }
    }
}

void PortalSet::remove_link(int scene_id, int slot) {
  Portal* p = link_portal(scene_id, slot);
  if (!p) return;
  disconnect(p->uid);
  p->live = false;
  p->scene_id = -1;
  p->slot = -1;
}

static void stand_on_floor(Portal& p, P3 where, const CollisionWorld* world) {
  p.center = where;
  p.center.y = where.y + p.half_h + 1.0;
  if (world) {
    const P3 from{where.x, where.y + 60.0, where.z};
    Hit h;
    if (world->line(from_p3(from), from_p3(from - P3{0, 400, 0}), Query::Bullet, &h) && normal_to_p3(h.normal).y > 0.7)
      p.center.y = to_p3(h.point).y + p.half_h + 1.0;
  }
}

void PortalSet::place_free(PortalId id, int scene_id, P3 where, P3 facing, const CollisionWorld* world) {
  Portal& p = get(id);
  const int uid = p.uid, partner = p.partner;
  p = Portal{};
  p.id = id;
  p.uid = uid;
  p.partner = partner;
  p.live = true;
  p.scene_id = scene_id;
  p.normal = unit({facing.x, 0, facing.z});
  stand_on_floor(p, where, world);
  events.push_back({PortalEvent::Linked, id, p.center, "placed"});
}

Portal& PortalSet::place_link(int scene_id, int slot, P3 where, P3 facing, const CollisionWorld* world, const std::string& label) {
  Portal* p = link_portal(scene_id, slot);
  if (!p) {
    for (size_t i = kPlayerPortals; i < portals.size() && !p; ++i)
      if (portals[i].slot < 0) p = &portals[i];  // a freed slot
    if (!p) {
      portals.emplace_back();
      p = &portals.back();
      p->uid = static_cast<int>(portals.size()) - 1;
    }
  }
  const int uid = p->uid, partner = p->partner;
  *p = Portal{};
  p->uid = uid;
  p->partner = partner;
  p->id = slot_color(slot);
  p->slot = slot;
  p->live = true;
  p->scene_id = scene_id;
  p->normal = unit({facing.x, 0, facing.z});
  p->label = label;
  stand_on_floor(*p, where, world);
  return *p;
}

bool PortalSet::fire(int scene_id, P3 from, P3 dir) {
  return fire_color(queue, scene_id, from, dir);
}

bool PortalSet::fire_color(PortalId color, int scene_id, P3 from, P3 dir) {
  if (orb.live) return false;
  orb = Orb{};
  orb.live = true;
  orb.color = color;
  orb.scene_id = scene_id;
  orb.pos = from;
  orb.dir = unit({dir.x, dir.y, dir.z});
  return true;
}

bool PortalSet::place_on_wall(PortalId id, int scene_id, P3 hit, P3 n, const CollisionWorld& world, const char** why) {
  auto fail = [&](const char* w) { if (why) *why = w; return false; };
  if (std::fabs(n.y) > 0.25) return fail("floor or ceiling");
  n = unit({n.x, 0, n.z});
  Portal cand;
  cand.id = id;
  cand.uid = get(id).uid;
  cand.partner = get(id).partner;
  cand.live = true;
  cand.on_wall = true;
  cand.scene_id = scene_id;
  cand.normal = n;
  // Upright and resting on the floor when the floor is near enough, otherwise centred on the hit.
  double cy = hit.y;
  {
    const P3 o = hit + n * 16.0 + P3{0, 4, 0};
    Hit h;
    if (world.line(from_p3(o), from_p3(o - P3{0, 600, 0}), Query::Bullet, &h) && normal_to_p3(h.normal).y > 0.7) {
      const double floor_y = to_p3(h.point).y;
      if (hit.y - floor_y < 2.5 * cand.half_h) cy = floor_y + cand.half_h + 1.0;
    }
  }
  cand.center = {hit.x + n.x * kPortalWallOffset, cy, hit.z + n.z * kPortalWallOffset};
  // Four-point tangent-plane flatness check: left, right, top and bottom of the oval must meet the same plane. When the shot is near an
  // edge or a corner the portal is nudged along the wall (right / up) until it fits, up to 0.6 of its size (ADR-093), instead of fizzling.
  const P3 t = cand.tangent();
  const double probe_out = 24.0;
  const double want = probe_out + kPortalWallOffset;
  const char* flat_why = "";
  auto flat_at = [&](P3 centre) {
    const P3 offs[4] = {t * (0.8 * cand.half_w), t * (-0.8 * cand.half_w), P3{0, 0.8 * cand.half_h, 0}, P3{0, -0.8 * cand.half_h, 0}};
    for (const P3& o : offs) {
      const P3 from = centre + o + n * probe_out;
      Hit h;
      if (!world.line(from_p3(from), from_p3(from - n * (probe_out + 12.0)), Query::Bullet, &h)) { flat_why = "no wall under the oval"; return false; }
      const P3 fn = normal_to_p3(h.normal);
      if (dot(fn, n) < 0.97) { flat_why = "not flat"; return false; }
      const double dist = dot(from - to_p3(h.point), n);
      if (std::fabs(dist - want) > 3.5) { flat_why = "not flat"; return false; }
    }
    return true;
  };
  if (!flat_at(cand.center)) {
    const char* first_why = flat_why;
    bool fitted = false;
    const P3 base = cand.center;
    for (double r : {0.12, 0.24, 0.36, 0.48, 0.6}) {
      const double dt = r * cand.half_w, dy = r * cand.half_h;
      const P3 shifts[8] = {t * dt, t * -dt, P3{0, dy, 0}, P3{0, -dy, 0}, t * dt + P3{0, dy, 0}, t * dt - P3{0, dy, 0}, t * -dt + P3{0, dy, 0}, t * -dt - P3{0, dy, 0}};
      for (const P3& d : shifts)
        if (flat_at(base + d)) { cand.center = base + d; fitted = true; break; }
      if (fitted) break;
    }
    if (!fitted) return fail(first_why);
  }
  for (const Portal& q : portals) {
    if (!q.live || q.uid == cand.uid || q.scene_id != scene_id || !q.on_wall) continue;
    if (dot(q.normal, n) < 0.9) continue;
    const P3 d = q.center - cand.center;
    if (std::fabs(dot(d, t)) < 2.0 * cand.half_w && std::fabs(d.y) < 2.0 * cand.half_h) return fail("overlaps the other portal");
  }
  get(id) = cand;
  return true;
}

void PortalSet::step_orb(int scene_id, const CollisionWorld& world) {
  for (int leg = 0; leg <= kOrbMaxTicks && orb.live; ++leg) step_orb_once(scene_id, world);
}
void PortalSet::step_orb_once(int scene_id, const CollisionWorld& world) {
  if (!orb.live) return;
  if (orb.scene_id != scene_id) { orb.live = false; return; }
  const P3 end = orb.pos + orb.dir * kOrbSpeed;
  Hit h;
  if (world.line(from_p3(orb.pos), from_p3(end), Query::Bullet, &h)) {
    const P3 at = to_p3(h.point);
    const P3 n = normal_to_p3(h.normal);
    orb.live = false;
    const char* why = "";
    if (h.flags2 & 0x0020) {  // a vert ramp face
      events.push_back({PortalEvent::Fizzled, orb.color, at, "vert ramp"});
    } else if (place_on_wall(orb.color, scene_id, at, n, world, &why)) {
      events.push_back({PortalEvent::Placed, orb.color, at, ""});
      queue = player_partner(orb.color);
    } else {
      events.push_back({PortalEvent::Fizzled, orb.color, at, why});
    }
    return;
  }
  orb.pos = end;
  if (++orb.age >= kOrbMaxTicks) {
    orb.live = false;
    events.push_back({PortalEvent::Fizzled, orb.color, orb.pos, "range"});
  }
}

bool PortalSet::find_crossing_for(int player_idx, int scene_id, P3 prev, P3 cur, Crossing* out) {
  bool found = false;
  double best_t = 2.0;
  const int cd = (player_idx == 1) ? cooldown_until_p2 : cooldown_until;
  if (tick_no >= cd) {
    for (const Portal& p : portals) {
      if (!p.live || p.scene_id != scene_id || !linked(p)) continue;
      const double d0 = p.side(prev), d1 = p.side(cur);
      if (!(d0 >= 0.0 && d1 < 0.0)) continue;  // front to back only
      const double t = d0 / (d0 - d1);
      const P3 at = prev + (cur - prev) * t;
      if (!p.inside_oval(at, kPortalForgive)) continue;
      if (t >= best_t) continue;
      best_t = t;
      const Portal& q = portals[static_cast<size_t>(p.partner)];
      out->entry = p.uid;
      out->exit = q.uid;
      out->entry_id = p.id;
      out->exit_id = q.id;
      out->exit_portal = q;
      out->xf = make_xf(p, q);
      out->at = at;
      out->cross_scene = p.scene_id != q.scene_id;
      found = true;
    }
  }
  return found;
}

std::vector<Aperture> PortalSet::apertures(int scene_id) const {
  std::vector<Aperture> v;
  for (const Portal& p : portals) {
    if (!p.live || !p.on_wall || p.scene_id != scene_id || !linked(p)) continue;
    v.push_back({p.center.x, p.center.y, p.center.z, p.normal.x, p.normal.z, p.half_w * kPortalForgive, p.half_h * kPortalForgive});
  }
  return v;
}

}  // namespace thps::phys
