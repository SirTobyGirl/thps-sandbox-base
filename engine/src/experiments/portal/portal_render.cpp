#include "experiments/portal/portal_render.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

#include "experiments/portal/portal_shaders.h"

namespace thps {

using phys::P3;
using phys::PortalId;

namespace {
Vec3 to_v(P3 p) { return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}; }
P3 to_p(Vec3 v) { return {v.x, v.y, v.z}; }
}  // namespace

bool PortalRenderer::init(std::string* err) {
  program_ = build_program(experiments::portal::kPortalVert, experiments::portal::kPortalFrag, err);
  if (!program_) return false;
  u_mvp_ = glGetUniformLocation(program_, "u_mvp");
  u_center_ = glGetUniformLocation(program_, "u_center");
  u_ax_ = glGetUniformLocation(program_, "u_axis_x");
  u_ay_ = glGetUniformLocation(program_, "u_axis_y");
  u_tex_ = glGetUniformLocation(program_, "u_tex");
  u_vp_origin_ = glGetUniformLocation(program_, "u_viewport_origin");
  u_vp_ = glGetUniformLocation(program_, "u_viewport_size");
  u_color_ = glGetUniformLocation(program_, "u_color");
  u_mode_ = glGetUniformLocation(program_, "u_mode");
  glGenVertexArrays(1, &vao_);  // the quad is generated from gl_VertexID: an empty VAO
  return true;
}

void PortalRenderer::release() {
  for (int d = 0; d < kMaxDepth; ++d) {
    for (Target& t : targets_[d]) {
      if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
      if (t.color) glDeleteTextures(1, &t.color);
      if (t.depth) glDeleteRenderbuffers(1, &t.depth);
      t = Target{};
    }
  }
  for (Label& l : labels_) if (l.tex) glDeleteTextures(1, &l.tex);
  labels_.clear();
  if (program_) glDeleteProgram(program_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  program_ = vao_ = 0;
}

bool PortalRenderer::ensure_target(Target& t, int w, int h) {
  if (t.fbo && t.w == w && t.h == h) return true;
  if (!t.fbo) {
    glGenFramebuffers(1, &t.fbo);
    glGenTextures(1, &t.color);
    glGenRenderbuffers(1, &t.depth);
  }
  t.w = w;
  t.h = h;
  glBindTexture(GL_TEXTURE_2D, t.color);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.color, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
  return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

bool PortalRenderer::targets_complete() const {
  GLint prev = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
  bool ok = true;
  for (int d = 0; d < kMaxDepth; ++d) {
    for (const Target& t : targets_[d]) {
      if (!t.fbo) continue;  // not allocated yet (fewer portals / shallower recursion)
      glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
      ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev));
  return ok;
}

float PortalRenderer::recess_for(const phys::Portal& p, double camera_side) {
  // Right next to the portal the quad sinks back along its normal so the near plane does not cut it open early. A wall portal
  // only has a unit of room before it meets the wall; a freestanding one has more.
  const double t = std::clamp(1.0 - std::fabs(camera_side) / 60.0, 0.0, 1.0);
  return static_cast<float>(t * (p.on_wall ? 1.0 : 6.0));
}

// Is any part of the portal's bounding sphere inside the view frustum? (The oval lies within a sphere of its half height.)
bool PortalRenderer::in_frustum(const phys::Portal& p, const CamView& cam, const Mat4& proj) {
  const double r = std::max(p.half_h, p.half_w);
  const P3 d = p.center - to_p(cam.pos);
  const double z = phys::dot(d, to_p(cam.fwd));
  if (z + r <= 0.0) return false;  // entirely behind the camera
  const double x = phys::dot(d, to_p(cam.right)), y = phys::dot(d, to_p(cam.up));
  const double zc = std::max(z, 1.0);
  const double fx = proj.m[0] > 1e-6f ? 1.0 / proj.m[0] : 1e9, fy = proj.m[5] > 1e-6f ? 1.0 / proj.m[5] : 1e9;  // tan(half fov) x, y
  // the sphere against the four side planes (conservative: pad by the radius over the cosine of the half angle)
  const double padx = r * std::sqrt(1.0 + fx * fx), pady = r * std::sqrt(1.0 + fy * fy);
  return std::fabs(x) <= zc * fx + padx && std::fabs(y) <= zc * fy + pady;
}

void PortalRenderer::draw_oval(const Mat4& mvp, P3 c, P3 ax, P3 ay, const float rgb[3], int mode, GLuint tex, int vp_w, int vp_h) {
  GLint cur_vp[4] = {0, 0, vp_w, vp_h};
  glGetIntegerv(GL_VIEWPORT, cur_vp);
  glUseProgram(program_);
  glUniformMatrix4fv(u_mvp_, 1, GL_FALSE, mvp.m);
  glUniform3f(u_center_, static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z));
  glUniform3f(u_ax_, static_cast<float>(ax.x), static_cast<float>(ax.y), static_cast<float>(ax.z));
  glUniform3f(u_ay_, static_cast<float>(ay.x), static_cast<float>(ay.y), static_cast<float>(ay.z));
  glUniform3f(u_color_, rgb[0], rgb[1], rgb[2]);
  glUniform2f(u_vp_origin_, static_cast<float>(cur_vp[0]), static_cast<float>(cur_vp[1]));
  glUniform2f(u_vp_, static_cast<float>(vp_w), static_cast<float>(vp_h));
  glUniform1i(u_mode_, mode);
  glUniform1i(u_tex_, 0);
  if (tex) {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
  }
  glBindVertexArray(vao_);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
}

GLuint PortalRenderer::label_texture(const std::string& text, int* w, int* h) {
  for (const Label& l : labels_)
    if (l.text == text) { *w = l.w; *h = l.h; return l.tex; }
  Label l;
  l.text = text;
  const int cell = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;  // SDL's built-in 8x8 bitmap font
  l.w = static_cast<int>(text.size()) * cell + 6;
  l.h = cell + 6;
  if (SDL_Surface* sf = SDL_CreateSurface(l.w, l.h, SDL_PIXELFORMAT_RGBA32)) {
    if (SDL_Renderer* r = SDL_CreateSoftwareRenderer(sf)) {
      SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
      SDL_SetRenderDrawColor(r, 0, 0, 0, 170);  // a dark plate so the text reads on any wall
      SDL_RenderClear(r);
      SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
      SDL_RenderDebugText(r, 3.0f, 3.0f, text.c_str());
      SDL_FlushRenderer(r);
      SDL_DestroyRenderer(r);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, sf->pitch / 4);
    glGenTextures(1, &l.tex);
    glBindTexture(GL_TEXTURE_2D, l.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, l.w, l.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, sf->pixels);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    SDL_DestroySurface(sf);
  }
  *w = l.w;
  *h = l.h;
  labels_.push_back(l);
  return l.tex;
}

// The destination text floating above each level-link door's rim, facing the camera (the plate is upright and turns only about Y).
void PortalRenderer::draw_labels(const phys::PortalSet& ps, int scene_id, int exclude, const Mat4& mvp, const CamView& cam, int vp_w, int vp_h) {
  for (const phys::Portal& p : ps.portals) {
    if (!p.live || p.scene_id != scene_id || p.uid == exclude || p.slot < 0 || p.label.empty()) continue;
    int w = 0, h = 0;
    const GLuint tex = label_texture(p.label, &w, &h);
    if (!tex) continue;
    const double side = p.side(to_p(cam.pos));
    if (side <= 0) continue;
    const P3 across = phys::unit({cam.right.x, 0, cam.right.z});  // along the camera's right, so the text always reads left to right
    const double half_h = 9.0, half_w = half_h * static_cast<double>(w) / static_cast<double>(h);
    const P3 c = p.center + P3{0, p.half_h + 18.0, 0};
    float rgb[3];
    phys::portal_rgb(p.id, rgb);
    for (float& v : rgb) v = 0.5f + 0.5f * v;  // the door's colour, lightened for legibility
    draw_oval(mvp, c, across * half_w, P3{0, half_h, 0}, rgb, 2, tex, vp_w, vp_h);
  }
}

// Draws every visible portal inside a portal's offscreen view: uses the nested child target texture (mode 0)
// when recursive views were rendered at `child_depth`, or falls back to a solid glowing oval (mode 1) at max depth / unlinked.
void PortalRenderer::draw_nested_set(const phys::PortalSet& ps, int scene_id, int exclude, const Mat4& mvp, const CamView& cam,
                                     int vp_w, int vp_h, int child_depth, const std::vector<int>& child_slots) {
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  for (const phys::Portal& p : ps.portals) {
    if (!p.live || p.scene_id != scene_id || p.uid == exclude) continue;
    const double side = p.side(to_p(cam.pos));
    if (side <= 0) continue;
    float rgb[3];
    phys::portal_rgb(p.id, rgb);
    const P3 c = p.center - p.normal * static_cast<double>(recess_for(p, side));
    const int cslot = (child_depth < kMaxDepth && static_cast<size_t>(p.uid) < child_slots.size())
                          ? child_slots[static_cast<size_t>(p.uid)]
                          : -1;
    if (cslot >= 0) {
      draw_oval(mvp, c, p.tangent() * p.half_w, P3{0, p.half_h, 0}, rgb, 0, targets_[child_depth][cslot].color, vp_w, vp_h);
    } else {
      draw_oval(mvp, c, p.tangent() * p.half_w, P3{0, p.half_h, 0}, rgb, 1, 0, vp_w, vp_h);
    }
  }
  glDisable(GL_BLEND);
}

int PortalRenderer::render_depth(const phys::PortalSet& ps, int active_scene, int exclude_uid, const CamView& cam, const Mat4& proj,
                                 int tw, int th, int depth, int max_depth, const Lookup& look, std::vector<int>& out_slots) {
  out_slots.assign(ps.portals.size(), -1);
  if (depth >= max_depth || depth >= kMaxDepth) return 0;
  int used = 0;
  for (const phys::Portal& p : ps.portals) {
    if (used >= kMaxViews) break;
    if (!p.live || p.scene_id != active_scene || p.uid == exclude_uid || !ps.linked(p)) continue;
    if (p.side(to_p(cam.pos)) <= 0) continue;  // seen from behind: nothing to show
    if (!in_frustum(p, cam, proj)) continue;   // only portals inside the camera frustum get a view
    const phys::Portal& q = ps.portals[static_cast<size_t>(p.partner)];
    SceneView sv;
    if (!look(q.scene_id, &sv) || !sv.gpu) continue;

    // The camera carried through the pair: M = T_B R180 T_A^-1.
    const phys::Xf xf = phys::make_xf(p, q);
    const Vec3 pos = to_v(xf.point(to_p(cam.pos)));
    const Vec3 right = to_v(xf.vec(to_p(cam.right))), up = to_v(xf.vec(to_p(cam.up))), fwd = to_v(xf.vec(to_p(cam.fwd)));
    CamView vcam;
    vcam.pos = pos;
    vcam.right = right;
    vcam.up = up;
    vcam.fwd = fwd;
    vcam.vfov = cam.vfov;
    const Mat4 mvp = proj * vcam.view();

    // Render any nested portals visible from inside this portal's view FIRST into `targets_[depth + 1]`
    // so there is never a texture read/write feedback loop when we composite them into `targets_[depth]`.
    std::vector<int> child_slots;
    if (depth + 1 < max_depth && depth + 1 < kMaxDepth) {
      render_depth(ps, q.scene_id, q.uid, vcam, proj, tw, th, depth + 1, max_depth, look, child_slots);
    }

    Target& t = targets_[depth][used];
    if (!ensure_target(t, tw, th)) continue;
    RenderSettings st = sv.settings;
    st.scene_only = true;
    st.include_characters = true;  // show Tony Hawk (and P2 in split screen) inside every portal view
    const P3 n = q.normal;         // keep what is in front of the exit portal, discard what is behind it
    st.clip_plane[0] = static_cast<float>(n.x);
    st.clip_plane[1] = static_cast<float>(n.y);
    st.clip_plane[2] = static_cast<float>(n.z);
    st.clip_plane[3] = static_cast<float>(-phys::dot(n, q.center));

    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, t.w, t.h);
    glClearColor(sv.clear[0], sv.clear[1], sv.clear[2], 1.0f);
    glClearDepthf(1.0f);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    sv.gpu->draw(mvp, st);

    draw_nested_set(ps, q.scene_id, q.uid, mvp, vcam, t.w, t.h, depth + 1, child_slots);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    draw_labels(ps, q.scene_id, q.uid, mvp, vcam, t.w, t.h);
    glDisable(GL_BLEND);

    out_slots[static_cast<size_t>(p.uid)] = used;
    if (depth > max_depth_reached_) max_depth_reached_ = depth;
    if (depth == 0) {
      visible_ids_.push_back(p.id);
      visible_uids_.push_back(p.uid);
    }
    ++used;
  }
  return used;
}

int PortalRenderer::render_views(const phys::PortalSet& ps, int active_scene, const CamView& cam, const Mat4& proj, int vp_w, int vp_h, const Lookup& look,
                                 int max_depth) {
  visible_ids_.clear();
  visible_uids_.clear();
  slot_of_.assign(ps.portals.size(), -1);
  max_depth_reached_ = -1;
  if (!program_) return 0;
  const int tw = std::max(16, vp_w / 2), th = std::max(16, vp_h / 2);  // half resolution
  const int clamped_depth = std::clamp(max_depth, 1, kMaxDepth);
  GLint prev_fbo = 0, vp[4];
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
  glGetIntegerv(GL_VIEWPORT, vp);
  const int used = render_depth(ps, active_scene, -1, cam, proj, tw, th, 0, clamped_depth, look, slot_of_);
  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
  glViewport(vp[0], vp[1], vp[2], vp[3]);
  return used;
}

void PortalRenderer::draw_quads(const phys::PortalSet& ps, int active_scene, const CamView& cam, const Mat4& view_proj, int vp_w, int vp_h) {
  if (!program_) return;
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  for (const phys::Portal& p : ps.portals) {
    if (!p.live || p.scene_id != active_scene) continue;
    const double side = p.side(to_p(cam.pos));
    float rgb[3];
    phys::portal_rgb(p.id, rgb);
    if (side <= 0) {
      if (!p.on_wall) {  // freestanding level-link portal: show a dimmed back oval so you can spot it from behind
        const float back_rgb[3] = {rgb[0] * 0.45f, rgb[1] * 0.45f, rgb[2] * 0.45f};
        draw_oval(view_proj, p.center, p.tangent() * p.half_w, P3{0, p.half_h, 0}, back_rgb, 1, 0, vp_w, vp_h);
      }
      continue;
    }
    const P3 c = p.center - p.normal * static_cast<double>(recess_for(p, side));
    const int slot = static_cast<size_t>(p.uid) < slot_of_.size() ? slot_of_[static_cast<size_t>(p.uid)] : -1;
    if (slot >= 0) draw_oval(view_proj, c, p.tangent() * p.half_w, P3{0, p.half_h, 0}, rgb, 0, targets_[0][slot].color, vp_w, vp_h);
    else draw_oval(view_proj, c, p.tangent() * p.half_w, P3{0, p.half_h, 0}, rgb, 1, 0, vp_w, vp_h);
  }
  draw_labels(ps, active_scene, -1, view_proj, cam, vp_w, vp_h);
  const phys::Orb& o = ps.orb;
  if (o.live && o.scene_id == active_scene) {  // a glowing sphere: a camera-facing oval
    float rgb[3];
    phys::portal_rgb(o.color, rgb);
    const double r = 11.0;
    draw_oval(view_proj, o.pos, to_p(cam.right) * r, to_p(cam.up) * r, rgb, 1, 0, vp_w, vp_h);
  }
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
}

}  // namespace thps
