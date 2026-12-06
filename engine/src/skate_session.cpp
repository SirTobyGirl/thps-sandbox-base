#include "skate_session.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace thps {

namespace {
void append_faces(std::vector<phys::Face>& faces, std::span<const ThpsColFace> cf) {
  for (const ThpsColFace& c : cf) {
    phys::Face f;
    for (int k = 0; k < 4; ++k)
      for (int a = 0; a < 3; ++a) f.v[k][a] = c.v[k][a];
    f.triangle = c.triangle != 0;
    for (int a = 0; a < 3; ++a) f.n[a] = c.normal[a];
    f.flags = c.flags;
    f.flags2 = c.flags2;
    f.tag = c.tag;
    faces.push_back(f);
  }
}
std::vector<uint32_t> sorted_hidden(const Scene& scene) {
  std::vector<uint32_t> h(scene.hidden_models().begin(), scene.hidden_models().end());
  std::sort(h.begin(), h.end());
  h.erase(std::unique(h.begin(), h.end()), h.end());
  return h;
}
}  // namespace

bool build_collision_world(const Package& pkg, const Scene& scene, const std::vector<std::string>& geometry, phys::CollisionWorld* out,
                           std::string* err) {
  std::vector<const char*> g;
  for (const auto& s : geometry) g.push_back(s.c_str());
  ThpsCollision* col = nullptr;
  if (thps_collision_load(pkg.raw(), g.data(), g.size(), &col) != THPS_OK) {
    if (err) *err = "collision mesh: " + last_ffi_error();
    return false;
  }
  size_t nf = 0;
  const ThpsColFace* cf = thps_collision_faces(col, &nf);
  std::vector<phys::Face> faces;
  faces.reserve(nf + scene.prop_collision().size());
  append_faces(faces, std::span<const ThpsColFace>(cf, nf));
  append_faces(faces, scene.prop_collision());  // .TRG props (approximate transform, ADR-021)
  out->set_faces(std::move(faces));
  out->set_hidden(sorted_hidden(scene));
  thps_collision_free(col);
  return true;
}

SkateSession::~SkateSession() {
  thps_collision_free(col_);
  thps_phys_free(phys_);
}

bool SkateSession::init(const Package& pkg, const Scene& scene, const std::vector<std::string>& geometry, const std::string& skater_psx,
                        int skater, std::string* err, const Package* tables_pkg) {
  if (thps_phys_load((tables_pkg ? tables_pkg : &pkg)->raw(), skater_psx.c_str(), &phys_) != THPS_OK) {
    if (err) *err = "physics tables: " + last_ffi_error();
    return false;
  }
  std::vector<const char*> g;
  for (const auto& s : geometry) g.push_back(s.c_str());
  if (thps_collision_load(pkg.raw(), g.data(), g.size(), &col_) != THPS_OK) {
    if (err) *err = "collision mesh: " + last_ffi_error();
    return false;
  }
  size_t nf = 0;
  const ThpsColFace* cf = thps_collision_faces(col_, &nf);
  std::vector<phys::Face> faces;
  faces.reserve(nf + scene.prop_collision().size());
  append_faces(faces, std::span<const ThpsColFace>(cf, nf));
  append_faces(faces, scene.prop_collision());  // .TRG props (approximate transform, ADR-021)
  world_.set_faces(std::move(faces));
  world_.set_hidden(sorted_hidden(scene));
  hidden_start_ = sorted_hidden(scene);
  trigger_vis_.assign(scene.trigger_vis().begin(), scene.trigger_vis().end());
  kills_.assign(scene.trigger_kills().begin(), scene.trigger_kills().end());
  gap_polys_.assign(scene.gap_polys().begin(), scene.gap_polys().end());
  trigger_spawns_.assign(scene.trigger_spawns().begin(), scene.trigger_spawns().end());
  trigger_props_.assign(scene.trigger_props().begin(), scene.trigger_props().end());
  {
    size_t ng = 0;
    const ThpsGapDef* gd = thps_phys_gaps(phys_, &ng);
    gap_defs_.assign(gd, gd + ng);
  }
  auto add_region = [&](uint32_t hash) {
    for (const auto& r : regions_) if (r.checksum == hash) return;
    phys::TriggerRegion r;
    r.checksum = hash;
    regions_.push_back(r);
  };
  for (const ThpsTriggerVis& t : trigger_vis_) add_region(t.trigger_hash);
  for (const ThpsTriggerKill& k : kills_) add_region(k.trigger_hash);
  for (const ThpsGapPoly& g : gap_polys_) add_region(g.trigger_hash);
  for (const ThpsTriggerSpawn& t : trigger_spawns_) add_region(t.trigger_hash);
  for (const ThpsTriggerProp& t : trigger_props_) add_region(t.trigger_hash);

  // Objects can be hidden, shown and moved at run time; the start-hidden ones are hidden now.
  objects_.init(scene);
  // Bouncy props (type 402 with SET_BOUNCY_TYPE): never solid for the skater, they tumble when swept or killed.
  for (const ThpsProp& tp : scene.props()) {
    if (tp.bouncy == 0 || tp.model_index < 0) continue;
    Bouncy b;
    b.node = tp.node;
    b.rest_pos[0] = tp.pos[0]; b.rest_pos[1] = -tp.pos[1]; b.rest_pos[2] = tp.pos[2];
    for (int a = 0; a < 3; ++a) b.rest_angles[a] = tp.angles[a];
    float bmin[3] = {}, bmax[3] = {};
    if (!objects_.local_box(tp.node, b.rest_pos, b.rest_angles, bmin, bmax)) continue;
    b.p.type = tp.bouncy;
    b.p.pos = {static_cast<int32_t>(std::lround(b.rest_pos[0])) * 4096, static_cast<int32_t>(std::lround(b.rest_pos[1])) * 4096,
               static_cast<int32_t>(std::lround(b.rest_pos[2])) * 4096};
    for (int a = 0; a < 3; ++a) b.p.angles[a] = b.p.target[a] = b.rest_angles[a];
    for (int a = 0; a < 3; ++a) {
      b.p.box_min[a] = static_cast<int32_t>(std::floor(bmin[a]));
      b.p.box_max[a] = static_cast<int32_t>(std::ceil(bmax[a]));
    }
    b.p.width = b.p.box_max.x - b.p.box_min.x;
    b.p.height = b.p.box_max.y - b.p.box_min.y;
    b.p.depth = b.p.box_max.z - b.p.box_min.z;
    b.start = b.p;
    bouncy_tags_.push_back(0xFFFF0000u | tp.node);
    bouncy_.push_back(b);
  }
  // Props a trigger region creates later start hidden and non-solid (their collision faces carry the tag 0xFFFF0000 | node).
  pending_prop_nodes_.clear();
  for (const ThpsProp& tp : scene.props()) {
    if (!tp.pending || tp.model_index < 0) continue;
    pending_prop_nodes_.push_back(tp.node);
    objects_.hide(1, tp.node, true);
    hidden_start_.push_back(0xFFFF0000u | tp.node);
  }
  std::sort(bouncy_tags_.begin(), bouncy_tags_.end());
  for (uint32_t t : bouncy_tags_) hidden_start_.push_back(t);
  std::sort(hidden_start_.begin(), hidden_start_.end());
  world_.set_hidden(hidden_start_);

  // Rails (Y-up floats from the FFI back to PS1 Q20.12; all values are whole units).
  const auto pts = scene.rail_points();
  for (const ThpsRail& r : scene.rails()) {
    phys::RailChain c;
    c.start_node = static_cast<int32_t>(rails_.nodes.size());
    c.surface = static_cast<uint8_t>(r.surface);
    for (uint32_t k = 0; k < r.point_count; ++k) {
      const ThpsVec3& p = pts[r.first_point + k];
      phys::RailNode nd;
      nd.pos = {static_cast<int32_t>(p.x) * 4096, -static_cast<int32_t>(p.y) * 4096, static_cast<int32_t>(p.z) * 4096};
      nd.next = k + 1 < r.point_count ? static_cast<int32_t>(rails_.nodes.size()) + 1 : -1;
      rails_.nodes.push_back(nd);
    }
    rails_.chains.push_back(c);
  }
  rails_.finish();

  scene_pickups_.assign(scene.pickups().begin(), scene.pickups().end());
  size_t n = 0;
  const ThpsSkaterStat* st = thps_phys_skaters(phys_, &n);
  if (skater < 0 || static_cast<size_t>(skater) >= n) {
    if (err) *err = "skater index out of range";
    return false;
  }
  for (int i = 0; i < 5; ++i) skater_.cfg.stats[i] = base_stats_[i] = st[skater].base_stats[i];
  skater_.cfg.goofy = st[skater].regular_stance == 0;
  {
    size_t nt = 0;
    const ThpsTrick* tt = thps_phys_tricks(phys_, &nt);
    skater_.cfg.tricks.clear();
    for (size_t i = 0; i < nt; ++i) {
      phys::Trick t;
      t.flags = tt[i].flags; t.anim_id = tt[i].anim_id; t.anim_speed = tt[i].anim_speed; t.hold_frame = tt[i].hold_frame;
      t.safe_end_window = tt[i].safe_end_window; t.bail_min_frame = tt[i].bail_min_frame; t.base_score = tt[i].base_score;
      t.flip_count = tt[i].flip_count; t.flip_speed = tt[i].flip_speed; t.auto_tap_spin = tt[i].auto_tap_spin;
      t.name = reinterpret_cast<const char*>(tt[i].name);
      skater_.cfg.tricks.push_back(std::move(t));
    }
    skater_.cfg.combo_id = st[skater].combo_id;
    skater_.cfg.style = st[skater].base_stats[4];
    {
      size_t na = 0;
      const ThpsTrick* alt = thps_phys_style_alt(phys_, &na);
      skater_.cfg.style_alt.clear();
      for (size_t i = 0; i < na; ++i) {
        phys::Trick t;
        t.flags = alt[i].flags; t.anim_id = alt[i].anim_id; t.anim_speed = alt[i].anim_speed; t.hold_frame = alt[i].hold_frame;
        t.safe_end_window = alt[i].safe_end_window; t.bail_min_frame = alt[i].bail_min_frame; t.base_score = alt[i].base_score;
        t.flip_count = alt[i].flip_count; t.flip_speed = alt[i].flip_speed; t.auto_tap_spin = alt[i].auto_tap_spin;
        t.name = reinterpret_cast<const char*>(alt[i].name);
        skater_.cfg.style_alt.push_back(std::move(t));
      }
    }
    skater_.apply_style();
    size_t ng = 0;
    const uint16_t* gs = thps_phys_grind_scores(phys_, &ng);
    for (size_t i = 0; i < ng && i < 10; ++i) skater_.cfg.grind_scores[i] = gs[i];
    const uint8_t* gn = thps_phys_grind_names(phys_, &ng);
    grind_names_.clear();
    for (size_t i = 0; i < ng; ++i) grind_names_.emplace_back(reinterpret_cast<const char*>(gn + i * 32));
  }
  const uint8_t* af = thps_phys_anim_frames(phys_, &n);
  skater_.cfg.anim_frames.assign(af, af + n);
  int32_t truck[3] = {5, 3, 1};
  thps_phys_truck_turn(phys_, truck);
  skater_.cfg.truck_bonus = truck[0];
  skater_.cfg.auto_kick = true;
  skater_.cfg.extended_moveset = true;
  skater_.apply_stats();

  const ThpsLevelInfo& li = scene.level();
  if (!li.has_start) {
    if (err) *err = "level has no start position";
    return false;
  }
  start_pos_ = {static_cast<int32_t>(li.start_pos[0]) * 4096, -static_cast<int32_t>(li.start_pos[1]) * 4096,
                static_cast<int32_t>(li.start_pos[2]) * 4096};
  // The level reports the facing after AdjustStartFacing; spawn() applies it to the raw yaw, so undo it.
  start_yaw_ = (static_cast<int32_t>(li.start_yaw) + 0x800) & 0xFFF;
  water_level_ = 0x7fffffff;
  for (const ThpsEmitter& e : scene.emitters())
    if (e.kind == THPS_EMITTER_WATER_LEVEL) water_level_ = -static_cast<int32_t>(e.pos[1]) * 4096;  // INFERRED: the script node sits at the surface
  respawn();
  return true;
}

void SkateSession::reset_triggers() {
  world_.set_hidden(hidden_start_);
  for (auto& r : regions_) r.contact = r.latched = false;
  objects_.reset();
  for (uint32_t t : hidden_start_) objects_.hide(0, t, true);
  for (uint32_t n : pending_prop_nodes_) objects_.hide(1, n, true);
  shards_.clear();
  shattered_.clear();
  glass_pending_ = false;
  gaps_ = phys::GapState{};
  gap_awards_seen_ = 0;
  for (auto& l : gap_label_) l.clear();
  for (Bouncy& b : bouncy_) { b.p = b.start; b.done = false; }
}

void SkateSession::sweep_triggers(phys::Vec3i old_pos, phys::Vec3i pos) {
  if (regions_.empty() || pos == old_pos) return;
  const int64_t dx = (pos.x - old_pos.x) >> 12, dy = (pos.y - old_pos.y) >> 12, dz = (pos.z - old_pos.z) >> 12;
  int32_t len = static_cast<int32_t>(std::sqrt(static_cast<double>(dx * dx + dy * dy + dz * dz)));
  if (len == 0) len = 1;
  const phys::Vec3i unit{static_cast<int32_t>((dx << 12) / len), static_cast<int32_t>((dy << 12) / len), static_cast<int32_t>((dz << 12) / len)};
  const phys::Vec3i start = old_pos - unit * 16;
  std::vector<uint32_t> tags;
  world_.trigger_hits(start, pos, &tags);
  phys::trigger_begin_sweep(regions_);
  for (uint32_t tag : tags)
    for (auto& r : regions_) {
      if (r.checksum != tag || !phys::trigger_hit(r)) continue;
      for (const ThpsTriggerVis& t : trigger_vis_)
        if (t.trigger_hash == tag) {
          world_.hide(t.target_hash, t.vis == 0);
          objects_.hide(0, t.target_hash, t.vis == 0);
        }
      run_trigger_commands(tag, skater_.s.vel);
      spawn_trigger_pickups(tag);
    }
  phys::trigger_end_sweep(regions_);
}

// A trigger region whose pulse chain reaches pickups creates them when it fires (ADR-079): once per run.
void SkateSession::spawn_trigger_pickups(uint32_t tag) {
  for (const ThpsTriggerSpawn& t : trigger_spawns_) {
    if (t.trigger_hash != tag || std::find(spawned_nodes_.begin(), spawned_nodes_.end(), t.node) != spawned_nodes_.end()) continue;
    spawned_nodes_.push_back(t.node);
    const int32_t spin = t.pickup_type == 16 ? 150 : (t.pickup_type >= 21 && t.pickup_type <= 23 ? 200 : 100);
    pickups_.push_back(phys::make_pickup(static_cast<int32_t>(t.pickup_type),
                                         {static_cast<int32_t>(t.pos[0]) * 4096, -static_cast<int32_t>(t.pos[1]) * 4096, static_cast<int32_t>(t.pos[2]) * 4096}, spin, skater_.rng));
  }
  for (const ThpsTriggerProp& t : trigger_props_) {  // props: shown and solid again
    if (t.trigger_hash != tag || std::find(spawned_prop_nodes_.begin(), spawned_prop_nodes_.end(), t.node) != spawned_prop_nodes_.end()) continue;
    spawned_prop_nodes_.push_back(t.node);
    objects_.hide(1, t.node, false);
    world_.hide(0xFFFF0000u | t.node, false);
  }
}

// The kill and gap commands of a trigger region that fired this tick (props spec 3.1, 3.2, 5.2).
void SkateSession::run_trigger_commands(uint32_t tag, phys::Vec3i skater_vel) {
  auto& rng = skater_.rng;
  for (const ThpsTriggerKill& k : kills_) {
    if (k.trigger_hash != tag) continue;
    if (k.target_node == 0xFFFFFFFFu) {  // glass pane
      if (std::find(shattered_.begin(), shattered_.end(), k.target_hash) != shattered_.end()) continue;
      static const int32_t kGlassRgb[3] = {160, 200, 255};  // INFERRED: the face colour is not read from the level
      const size_t before = shards_.size();
      phys::shatter_object(world_, k.target_hash, shards_, kGlassRgb, rng);
      shattered_.push_back(k.target_hash);
      if (shards_.size() > before) {
        objects_.hide(0, k.target_hash, true);
        glass_pending_ = true;
      }
    } else {  // a dynamic prop: SEND_KILL_LOUDLY bounces it
      for (Bouncy& b : bouncy_) {
        if (b.node != k.target_node || b.done) continue;
        b.p.draws_hit_variant = level_id_ == 0;
        phys::trigger_bounce(b.p, skater_vel, rng);
      }
    }
  }
  for (const ThpsGapPoly& g : gap_polys_) {
    if (g.trigger_hash != tag) continue;
    gaps_.poly_hit(tag, g.target_hash, static_cast<int16_t>(g.gap_id), skater_.s.bailing, [&](int16_t id) {
      for (const ThpsGapDef& d : gap_defs_) if (d.id == id) return true;
      return false;
    });
  }
  process_gap_awards();
}

void SkateSession::process_gap_awards() {
  for (; gap_awards_seen_ < gaps_.awards.size(); ++gap_awards_seen_) {
    const int16_t id = gaps_.awards[gap_awards_seen_].gap_id;
    for (const ThpsGapDef& d : gap_defs_) {
      if (d.id != id) continue;
      scoring_.award(77, -d.score);  // negative: bypasses the repeat depreciation
      if (scoring_.queue_count >= 1 && scoring_.queue_count <= 20) gap_label_[scoring_.queue_count - 1] = reinterpret_cast<const char*>(d.name);
      if (sound_) sound_->gap();
      if (skater_.s.state == phys::kGround && !skater_.s.bailing) scoring_.land(false);
      break;
    }
  }
}

// Bouncy props: swept by the skater, tumbling, bouncing and dying (props spec 3.2). Runs after the skater step.
void SkateSession::tick_props() {
  const auto& s = skater_.s;
  auto& rng = skater_.rng;
  for (Bouncy& b : bouncy_) {
    if (b.done) continue;
    b.p.draws_hit_variant = level_id_ == 0;
    if (s.state == phys::kGround || s.state == phys::kInAir) phys::bouncy_sweep(b.p, s.old_pos, s.pos, s.vel, rng);
    if (b.p.hit_event) {
      if (sound_) sound_->prop_hit(b.p.type, b.p.hit_variant, level_id_);
      b.p.hit_event = false;
    }
  }
  for (Bouncy& b : bouncy_) {
    if (b.done) continue;
    const phys::Vec3i old_pos = b.p.pos;
    const int16_t oa[3] = {b.p.angles[0], b.p.angles[1], b.p.angles[2]};
    phys::bouncy_update(b.p, world_, rng);
    if (b.p.bounce_event) {
      if (sound_) sound_->prop_bounce(b.p.type, b.p.bounce_variant, level_id_);
      b.p.bounce_event = false;
    }
    if (b.p.deleted) {
      b.done = true;
      objects_.hide(1, b.node, true);
    } else if (b.p.pos != old_pos || b.p.angles[0] != oa[0] || b.p.angles[1] != oa[1] || b.p.angles[2] != oa[2]) {
      const float pos[3] = {b.p.pos.x / 4096.0f, b.p.pos.y / 4096.0f, b.p.pos.z / 4096.0f};
      objects_.set_pose(b.node, b.rest_pos, b.rest_angles, pos, b.p.angles);
    }
  }
}

void SkateSession::respawn() {
  reset_triggers();
  skater_.spawn(start_pos_, start_yaw_);
  skater_.rng = phys::Prng{};
  pickups_.clear();
  spawned_nodes_.clear();  // pickups created by trigger regions vanish with the run
  spawned_prop_nodes_.clear();
  particles_.clear();
  if (!sound_) set_sound(nullptr, level_id_);
  sound_->reset();
  hud_ = phys::HudState{};
  hud_queue_ = hud_spins_ = last_holding_score_ = 0;
  letters_ = bonus_ = 0;
  scoring_ = phys::Scoring{};
  was_bailing_ = false;
  if (applied_bonus_ != 0) {
    for (int i = 0; i < 4; ++i) skater_.cfg.stats[i] = base_stats_[i];
    skater_.apply_stats();
    applied_bonus_ = 0;
  }
  tape_ = false;
  for (const ThpsPickup& tp : scene_pickups_) {
    const int32_t spin = tp.pickup_type == 16 ? 150 : (tp.pickup_type >= 21 && tp.pickup_type <= 23 ? 200 : 100);
    pickups_.push_back(phys::make_pickup(static_cast<int32_t>(tp.pickup_type),
                                         {static_cast<int32_t>(tp.pos[0]) * 4096, -static_cast<int32_t>(tp.pos[1]) * 4096, static_cast<int32_t>(tp.pos[2]) * 4096}, spin,
                                         skater_.rng));
  }
  skater_.sim_clock = 0;
  air_ticks_ = 0;
  cam_ticks_ = 0;
  // Camera construction and the original's 10-tick start-up warm-up (rig preset 2, skater moving at 20 u/tick).
  phys::CamSkater cs;
  build_cam_skater(&cs);
  camera_.init(cs);
  cs.vel = skater_.s.front * -20;
  for (int i = 0; i < 10; ++i) camera_.tick(cs, &world_, cam_ticks_++);
  camera_.close_cam_toggle = 0;
  camera_.apply_display_rig();
}

void SkateSession::place_from_replay(phys::Vec3i pos, phys::Vec3i vel, int32_t rx, int32_t ry, int32_t rz) {
  phys::SkaterState& s = skater_.s;
  s.pos = pos;
  s.old_pos = pos;
  s.vel = vel;
  phys::Mat3 m = phys::rot_matrix_yxz(rx, ry, rz);
  for (int r = 0; r < 3; ++r) m.m[r][1] = -m.m[r][1];  // the replay's Y is stored the other way up (as `.REC` frames are read everywhere else)
  s.rot_mat = m;
  s.old_rot_mat = m;
  s.right = {m.m[0][0], m.m[1][0], m.m[2][0]};
  s.up = {m.m[0][1], m.m[1][1], m.m[2][1]};
  s.front = {m.m[0][2], m.m[1][2], m.m[2][2]};
  const phys::Vec3s n{static_cast<int16_t>(s.up.x), static_cast<int16_t>(s.up.y), static_cast<int16_t>(s.up.z)};
  s.smoothed_normal = n;
  s.target_normal = n;
  s.poly_normal = n;
  s.state = phys::kGround;
  s.old_state = phys::kGround;
  air_ticks_ = 0;
  cam_ticks_ = 0;
  phys::CamSkater cs;
  build_cam_skater(&cs);
  camera_.init(cs);
  cs.vel = vel;
  for (int i = 0; i < 10; ++i) camera_.tick(cs, &world_, cam_ticks_++);
  camera_.close_cam_toggle = 0;
  camera_.apply_display_rig();
}

void SkateSession::build_cam_skater(phys::CamSkater* out) const {
  const auto& s = skater_.s;
  out->pos = s.pos;
  out->vel = s.vel;
  out->front = s.front;
  out->up = s.up;
  switch (s.state) {
    case phys::kStopped:
    case phys::kManual:
    case phys::kWalking:
      out->state = 0; break;
    default: out->state = s.state; break;
  }
  out->bailing = s.bailing;
  out->in_vert_air = s.state == phys::kOnInvisible || s.state == phys::kInAirVertLock;
  out->doing_trick = false;
  out->air_ticks = air_ticks_;
}

void SkateSession::tick_pickups() {
  auto& s = skater_.s;
  const int hit = phys::line_to_sphere(s.old_pos, s.pos, pickups_);
  if (hit >= 0) {
    phys::Pickup& p = pickups_[hit];
    const int t = p.type;
    const bool bonus = t >= 21 && t <= 23;
    if (!(bonus && s.bailing)) {
      if (t == 5) { letters_ |= 1; hud_.letter_collected(); }
      else if (t == 4) { letters_ |= 2; hud_.letter_collected(); }
      else if (t == 6) { letters_ |= 4; hud_.letter_collected(); }
      else if (t == 15) { letters_ |= 8; hud_.letter_collected(); }
      else if (t == 10) { letters_ |= 16; hud_.letter_collected(); }
      else if (t == 16) { tape_ = true; if (sound_) sound_->pickup_hidden_tape(); }
      else if (bonus) {
        const int v = t == 21 ? 100 : (t == 22 ? 200 : 500);
        bonus_ += v;
        if (sound_) sound_->pickup_bonus(v);
        scoring_.award(76, -v);
        if (s.state == phys::kGround) scoring_.land(false);
      }
      if (t == 5 || t == 4 || t == 6 || t == 15 || t == 10) { if (sound_) sound_->pickup_letter(); }
      phys::pickup_mark_dead(p);
    }
  }
  for (size_t i = 0; i < pickups_.size();) {
    if (phys::pickup_tick(pickups_[i])) pickups_.erase(pickups_.begin() + static_cast<long>(i));
    else ++i;
  }
}

std::vector<Vec3> SkateSession::pickup_positions() const {
  std::vector<Vec3> v;
  for (const auto& p : pickups_)
    if (!(p.body_flags & phys::kBodyDead)) v.push_back({static_cast<float>(p.pos.x) / 4096.0f, -static_cast<float>(p.pos.y) / 4096.0f, static_cast<float>(p.pos.z) / 4096.0f});
  return v;
}

std::string SkateSession::trick_name() const {
  const auto& st = skater_.s;
  const auto& t = skater_.cfg.tricks;
  if (st.state == phys::kOnRail && st.grind_dir >= 2 && st.grind_dir < 11) {
    return static_cast<size_t>(st.grind_dir) < grind_names_.size() ? grind_names_[st.grind_dir] : std::string();
  }
  if (st.state == phys::kWallride) return "WALL RIDE";
  if (st.state == phys::kManual) return st.manual_type == 2 ? "NOSE MANUAL" : "MANUAL";
  if (st.revert_timer > 0) return "REVERT";
  if (st.bailing) return "BAIL";
  if (st.trick_id >= 0 && st.doing_trick && st.trick_id < static_cast<int32_t>(t.size())) return t[st.trick_id].name;
  return {};
}

std::vector<std::string> SkateSession::combo_names() const { return combo_names_impl(false); }

std::vector<std::string> SkateSession::combo_names_impl(bool brackets) const {
  const phys::Scoring& sc = scoring_;
  std::vector<std::string> out;
  for (int i = 0; i < sc.queue_count; ++i) {
    const int slot = sc.queue[i].slot;
    std::string name;
    const auto& t = skater_.cfg.tricks;
    if (slot >= 0 && slot < 64 && slot < static_cast<int>(t.size())) name = t[slot].name;
    else if (slot == 64) name = "WALL RIDE";
    else if (slot == 65) name = "FASTPLANT";
    else if (slot >= 66 && slot <= 73 && static_cast<size_t>(slot - 66) < grind_names_.size()) name = grind_names_[slot - 66];
    else if (slot == 74) name = "SPIN OLLIE";
    else if (slot == 75) name = "NOLLIE";
    else if (slot == 76) name = "BONUS";
    else if (slot == 77) name = gap_label_[i].empty() ? std::string("GAP") : (brackets ? "[" + gap_label_[i] + "]" : gap_label_[i]);
    else if (slot == 78) name = "MANUAL";
    else if (slot == 79) name = "HANDPLANT";
    else if (slot == 80) name = "NOSE MANUAL";
    else if (slot == 81) name = "REVERT";
    if (!name.empty()) out.push_back(std::move(name));
  }
  return out;
}

void SkateSession::charge_special() { scoring_.special_active_timer = 750; }

HudData SkateSession::hud_data() const {
  const phys::Scoring& sc = scoring_;
  HudData d;
  d.total_score = sc.total_score;
  d.queue_count = sc.queue_count;
  d.combo_sum = sc.unmultiplied_sum();
  const int n = sc.queue_count, spins = sc.num_180_spins;
  d.half_mult = spins < 3 ? 2 * n + spins : 2 * n + 2 * spins - 2;
  d.landed_bank = sc.landed_bank;
  d.last_holding_score = last_holding_score_;
  d.special_meter = sc.special_meter;
  d.special_active_timer = sc.special_active_timer;
  d.show_timer = show_timer_;
  d.timer_ticks = skater_.cfg.run_timer - skater_.sim_clock;
  d.letters = letters_;
  d.spins_180 = spins;
  d.trick_names = combo_names_impl(true);  // gap names in [..] draw blue
  if (skater_.s.state == phys::kOnRail || skater_.s.state == phys::kManual) {
    d.balance_active = true;
    d.balance = skater_.s.balance;
  }
  return d;
}

std::vector<std::string> SkateSession::hud_lines() const {
  const phys::Scoring& sc = scoring_;
  std::vector<std::string> v;
  v.push_back("SCORE " + std::to_string(sc.total_score));
  // Combo: the readout shows the unmultiplied sum and the multiplier while a combo runs, the landed total while it holds.
  if (sc.queue_count > 0) {
    const int sum = sc.unmultiplied_sum(), n = sc.queue_count, spins = sc.num_180_spins;
    const int half = spins < 3 ? 2 * n + spins : 2 * n + 2 * spins - 2;
    v.push_back(std::to_string(sum) + " X" + std::to_string(half / 2) + (half % 2 ? ".5" : ""));
  } else if (sc.landed_bank > 0) {
    v.push_back(std::to_string(sc.landed_bank));
  }
  // Special meter: 20 cells for 3000, or the remaining glow time out of 750.
  {
    const bool active = sc.special_active_timer > 0;
    const int cells = active ? sc.special_active_timer * 20 / 750 : sc.special_meter * 20 / 3000;
    std::string bar = active ? "SPECIAL [" : "SPECIAL [";
    for (int i = 0; i < 20; ++i) bar += i < cells ? (active ? '*' : '#') : '-';
    v.push_back(bar + "]");
  }
  // Trick names of the combo, as the retail panel lists them.
  std::string line;
  for (const std::string& name : combo_names()) {
    if (!line.empty()) line += " + ";
    line += name;
  }
  if (!line.empty()) v.push_back(line.substr(0, 60));
  if (skater_.s.state == phys::kWalking) {
    v.push_back(skater_.s.walk_running ? "OFF BOARD: RUNNING" : "OFF BOARD: WALKING");
  }
  if (letters_) {
    std::string l = "SKATE ";
    const char* ch = "SKATE";
    for (int i = 0; i < 5; ++i) l += (letters_ >> i) & 1 ? ch[i] : '-';
    v.push_back(l);
  }
  return v;
}

namespace {
bool is_combo_state(const phys::SkaterState& st) {
  return st.state == phys::kInAir || st.state == phys::kOnInvisible || st.state == phys::kInAirVertLock ||
         st.state == phys::kOnRail || st.state == phys::kWallride || st.state == phys::kHandplant ||
         st.state == phys::kManual || st.revert_timer > 0 || st.revert_window_ticks > 0;
}
}  // namespace

void SkateSession::tick_scoring(phys::State before, bool combo_before) {
  const auto& s = skater_.s;
  // A combo runs from leaving the ground until the next landing, through rails, wallrides, handplants, manuals, and reverts.
  const bool is_air = is_combo_state(s);
  for (const phys::ScoreEvent& e : skater_.events) {
    switch (e.kind) {
      case phys::ScoreEvent::Award: scoring_.award(e.slot, e.value); break;
      case phys::ScoreEvent::Hold: scoring_.hold_bonus(scoring_.repeat_score(e.slot, e.value) / 20); break;
      case phys::ScoreEvent::Spin: scoring_.add_spin(e.value, skater_.s.no_spin_score); break;
      case phys::ScoreEvent::HoldRaw: scoring_.hold_bonus(e.value); break;
    }
  }
  skater_.events.clear();
  if (scoring_.queue_count > hud_queue_ || scoring_.num_180_spins > hud_spins_) hud_.trick_scored();
  hud_queue_ = scoring_.queue_count;
  hud_spins_ = scoring_.num_180_spins;
  if (skater_.s.spin_delta != 0 && !s.bailing) scoring_.add_spin(skater_.s.spin_delta, skater_.s.no_spin_score);
  skater_.cfg.special_active = scoring_.special_active_timer > 0;
  {  // special: +3 on all four stats while the glow lasts
    const int bonus = scoring_.stat_bonus();
    if (bonus != applied_bonus_) {
      for (int i = 0; i < 4; ++i) skater_.cfg.stats[i] = base_stats_[i] + bonus;
      skater_.apply_stats();
      applied_bonus_ = bonus;
    }
  }
  if (s.bailing && !was_bailing_) {
    last_holding_score_ = phys::Scoring::combo_score_of(scoring_.unmultiplied_sum(), scoring_.queue_count, scoring_.num_180_spins);
    hud_.bail(skater_.rng, scoring_.queue_count > 0);
    scoring_.bail();
  }
  was_bailing_ = s.bailing;
  if (!s.bailing) {
    if (!combo_before && is_air) scoring_.takeoff();
    if (combo_before && !is_air && (s.state == phys::kGround || s.state == phys::kStopped || s.state == phys::kWalking)) {
      const bool from_vert = (before == phys::kOnInvisible) || s.revert_from_vert;
      scoring_.land(from_vert);
      skater_.s.revert_from_vert = false;
    }
  }
  scoring_.tick();
  scoring_.roll_total();  // one render frame per logic tick
  hud_queue_ = scoring_.queue_count;
  hud_spins_ = scoring_.num_180_spins;
  hud_.tick();
}

void SkateSession::tick(const phys::Input& in) {
  const phys::State state_before = skater_.s.state;
  const bool combo_before = is_combo_state(skater_.s);
  const bool blood_before = skater_.s.blood_spawned;
  const bool prev_ready = skater_.s.air_trick_ready, prev_bailing = skater_.s.bailing;
  phys::World w{&world_, &rails_};
  skater_.tick(in, w);
  sweep_triggers(skater_.s.old_pos, skater_.s.pos);
  tick_pickups();
  tick_scoring(state_before, combo_before);
  if (skater_.s.state == phys::kGround) gaps_.on_ground();
  if (skater_.s.bailing && !prev_bailing) gaps_.on_bail();
  if (skater_.s.state == phys::kOnRail) { gaps_.on_rail(); process_gap_awards(); }
  tick_particles(blood_before);
  for (auto& sh : shards_) phys::glass_shard_tick(sh, skater_.rng);
  std::erase_if(shards_, [](const phys::GlassShard& sh) { return sh.dead; });
  tick_props();
  {
    phys::SoundFrame f;
    f.s = &skater_.s;
    f.prev_state = state_before;
    f.prev_air_trick_ready = prev_ready;
    f.prev_bailing = prev_bailing;
    f.bail_slam = skater_.s.blood_spawned && !blood_before;
    f.max_speed = skater_.speed_limit(50);
    f.level_id = level_id_;
    f.female = skater_.cfg.combo_id == 0x9000 || skater_.cfg.combo_id == 0xB000;
    f.skater_events = &skater_.sounds;
    sound_->tick(f, skater_.rng);
    if (glass_pending_) sound_->glass(level_id_);
  }
  glass_pending_ = false;
  skater_.sounds.clear();
  const auto st = skater_.s.state;
  air_ticks_ = (st == phys::kInAir || st == phys::kOnInvisible || st == phys::kInAirVertLock) ? air_ticks_ + 1 : 0;
  phys::CamSkater cs;
  build_cam_skater(&cs);
  camera_.tick(cs, &world_, cam_ticks_++);
  camera_.apply_display_rig();
}

// Spec B3.1: the skater spawns first (new particles go to the list heads), then every list moves, and
// the dead are removed at the end of the tick.
void SkateSession::tick_particles(bool blood_before) {
  const auto& s = skater_.s;
  auto& rng = skater_.rng;
  const int32_t heading = phys::heading_brads(s.front);
  if (s.state == phys::kOnRail && s.grind_style == 0) {
    const bool special_anim = (s.anim_id >= 62 && s.anim_id <= 64) &&
                              (skater_.cfg.combo_id == 0x2000 || skater_.cfg.combo_id == 0x5000 || skater_.cfg.combo_id == 0x6000);
    if (!special_anim) particles_.spawn_grind_sparks(rng, s.pos, heading);
  }
  if (s.state == phys::kGround || s.state == phys::kOnInvisible || s.state == phys::kManual) {
    phys::DustParams d;
    d.pos = s.pos; d.vel = s.vel; d.heading = heading; d.terrain = s.terrain_id; d.speed = phys::vec_speed(s.vel);
    particles_.spawn_terrain_dust(rng, d);
  }
  if (blood_enabled_ && s.blood_spawned && !blood_before) {
    // INFERRED hook: the retail head hook table is on the disc; until it is read, the head is ~60 units above the origin.
    const phys::Vec3i hook{s.pos.x, s.pos.y - 60 * 4096, s.pos.z};
    phys::Hit h;
    const bool hit = world_.line({hook.x, hook.y - 163840, hook.z}, {hook.x, hook.y + 3276800, hook.z}, phys::Query::Skater, &h);
    particles_.spawn_blood(rng, hook, s.vel, 0, hit, hit ? h.point.y : 0);
  }
  if (fx_demo_) {
    particles_.spawn_grind_sparks(rng, s.pos, heading);
    phys::DustParams d;
    d.pos = s.pos; d.vel = s.vel; d.heading = heading; d.terrain = 5; d.speed = 0x30000;
    particles_.spawn_terrain_dust(rng, d);
    if ((skater_.logic_tick & 15) == 0) particles_.spawn_blood(rng, {s.pos.x, s.pos.y - 60 * 4096, s.pos.z}, s.vel, 0, true, s.pos.y);
    particles_.spawn_water_ripple(rng, s.pos, s.pos.y - 0x19000 - 4096, static_cast<uint32_t>(skater_.logic_tick & ~3));
  }
  if (water_level_ != 0x7fffffff) particles_.spawn_water_ripple(rng, s.pos, water_level_, static_cast<uint32_t>(skater_.logic_tick));
  particles_.move_all(s.pos);
  particles_.remove_dead();
}

std::vector<FxLine> SkateSession::fx_lines() const {
  auto up = [](phys::Vec3i p) { return Vec3{static_cast<float>(p.x) / 4096.0f, -static_cast<float>(p.y) / 4096.0f, static_cast<float>(p.z) / 4096.0f}; };
  std::vector<FxLine> v;
  for (const auto& g : particles_.sparks()) {
    FxLine l;
    l.a = up(g.world_start);
    l.b = up(g.world_end);
    l.rgb[0] = 128 / 255.0f; l.rgb[1] = static_cast<float>(g.g_nibble << 4) / 255.0f; l.rgb[2] = 0;
    l.width = 0.6f;
    v.push_back(l);
  }
  for (const auto& p : particles_.dust()) {
    FxLine l;
    l.a = up(p.pos);
    l.b = up(p.pos + phys::Vec3i{0, -2 * 4096, 0});
    for (int i = 0; i < 3; ++i) l.rgb[i] = p.rgb[i] / 255.0f;
    l.width = static_cast<float>(p.size) * 0.8f;
    v.push_back(l);
  }
  for (const auto& sh : shards_) {  // glass shards: the triangle's edges, colour brightened (the retail value is quartered)
    for (int e = 0; e < 3; ++e) {
      FxLine l;
      l.a = up(sh.corner[e]);
      l.b = up(sh.corner[(e + 1) % 3]);
      for (int i = 0; i < 3; ++i) l.rgb[i] = std::min(255, sh.rgb[i] * 4) / 255.0f;
      l.width = 0.5f;
      v.push_back(l);
    }
  }
  for (const auto& r : particles_.ripples()) {  // 12-segment ring, faded by the remaining radius
    const int k = r.intensity();
    for (int i = 0; i < 12; ++i) {
      int32_t s0, c0, s1, c1;
      phys::sincos_lookup(r.ring_angle + i * 4096 / 12, &s0, &c0);
      phys::sincos_lookup(r.ring_angle + (i + 1) * 4096 / 12, &s1, &c1);
      FxLine l;
      const float R = static_cast<float>(r.radius);
      const Vec3 c = up(r.center);
      l.a = {c.x + R * s0 / 4096.0f, c.y, c.z + R * c0 / 4096.0f};
      l.b = {c.x + R * s1 / 4096.0f, c.y, c.z + R * c1 / 4096.0f};
      l.rgb[0] = static_cast<float>((221 * k) >> 8) / 255.0f; l.rgb[1] = static_cast<float>((238 * k) >> 8) / 255.0f; l.rgb[2] = static_cast<float>((255 * k) >> 8) / 255.0f;
      l.width = 0.8f;
      v.push_back(l);
    }
  }
  return v;
}

Vec3 SkateSession::position() const {
  const auto& p = skater_.s.pos;
  return {static_cast<float>(p.x) / 4096.0f, -static_cast<float>(p.y) / 4096.0f, static_cast<float>(p.z) / 4096.0f};
}

Vec3 SkateSession::heading() const {
  // The skater travels along -front.
  const auto& f = skater_.s.front;
  Vec3 h{-static_cast<float>(f.x), 0.0f, -static_cast<float>(f.z)};
  const float l = std::sqrt(h.x * h.x + h.z * h.z);
  return l > 1.0f ? Vec3{h.x / l, 0, h.z / l} : Vec3{0, 0, 1};
}

bool SkateSession::body_matrix(float out[9]) const {
  if (!body_matrix_of(skater_.s.up, skater_.s.front, out)) return false;
  const auto& s = skater_.s;
  // Revert: smooth 180-degree visual powerslide spin around the skater's up axis.
  if (s.revert_visual_yaw != 0) {
    const float yaw = static_cast<float>(s.revert_visual_yaw) * (6.28318530718f / 4096.0f);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    for (int r = 0; r < 3; ++r) {
      const float x = out[r * 3 + 0];
      const float z = out[r * 3 + 2];
      out[r * 3 + 0] = x * cy + z * sy;
      out[r * 3 + 2] = -x * sy + z * cy;
    }
  }
  // Visual pitch for Manual (nose up, tail down -> +p), Nose Manual (nose down, tail up -> -p), and Running lean.
  float pitch = 0.0f;
  if (s.state == phys::kManual) {
    const float bal_rad = (static_cast<float>(s.balance) / 4096.0f) * 0.14f;
    pitch = (s.manual_type == 2 ? -0.30f : 0.30f) - bal_rad;
  } else if (s.state == phys::kWalking && s.walk_running && phys::vec_speed({s.vel.x, 0, s.vel.z}) > 0x4000) {
    pitch = -0.16f;
  }
  if (pitch != 0.0f) {
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    for (int r = 0; r < 3; ++r) {
      const float u = out[r * 3 + 1];
      const float z = out[r * 3 + 2];
      out[r * 3 + 1] = u * cp + z * sp;
      out[r * 3 + 2] = -u * sp + z * cp;
    }
  }
  return true;
}

bool SkateSession::body_matrix_of(phys::Vec3i up_q, phys::Vec3i front_q, float out[9]) {
  auto yup = [](phys::Vec3i v) { return Vec3{static_cast<float>(v.x) / 4096.0f, -static_cast<float>(v.y) / 4096.0f, static_cast<float>(v.z) / 4096.0f}; };
  auto cross = [](Vec3 a, Vec3 b) { return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
  auto norm = [](Vec3 a, bool* ok) {
    const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    if (l < 0.3f) { *ok = false; return a; }
    return Vec3{a.x / l, a.y / l, a.z / l};
  };
  bool ok = true;
  const Vec3 up = norm(yup(up_q), &ok);
  Vec3 x = norm(cross(up, yup(front_q)), &ok);  // model x: up x front (flat ground, travelling +z: (-1, 0, 0))
  if (!ok) return false;
  const Vec3 z = cross(x, up);                  // model z = front, made exactly perpendicular
  out[0] = x.x; out[1] = up.x; out[2] = z.x;
  out[3] = x.y; out[4] = up.y; out[5] = z.y;
  out[6] = x.z; out[7] = up.z; out[8] = z.z;
  return true;
}

const char* SkateSession::state_name() const {
  switch (skater_.s.state) {
    case phys::kGround: return skater_.s.revert_timer > 0 ? "REVERT" : "ground";
    case phys::kInAir: return "air";
    case phys::kOnInvisible: return "qp-face";
    case phys::kInAirVertLock: return "air (vert)";
    case phys::kOnRail: return "GRIND";
    case phys::kManual: return skater_.s.manual_type == 2 ? "NOSE MANUAL" : "MANUAL";
    case phys::kWalking: return skater_.s.walk_running ? "RUN" : "WALK";
    case phys::kStopped: return "stopped";
    default: return "other";
  }
}

}  // namespace thps

namespace thps {
Vec3 SkateSession::spawn_position() const {
  return {static_cast<float>(start_pos_.x) / 4096.0f, -static_cast<float>(start_pos_.y) / 4096.0f, static_cast<float>(start_pos_.z) / 4096.0f};
}
Vec3 SkateSession::spawn_heading() const {
  phys::Skater t = skater_;  // the spawn pose from a copy, so the live skater is untouched
  t.spawn(start_pos_, start_yaw_);
  const auto& f = t.s.front;
  Vec3 h{-static_cast<float>(f.x), 0.0f, -static_cast<float>(f.z)};
  const float l = std::sqrt(h.x * h.x + h.z * h.z);
  return l > 1.0f ? Vec3{h.x / l, 0, h.z / l} : Vec3{0, 0, 1};
}
}  // namespace thps

