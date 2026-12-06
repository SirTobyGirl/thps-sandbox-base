// Tier 3: the software SPU mixer (spec Part B1.1): volume and pitch rules, voice allocation, envelopes and
// looping, with a synthetic bank. With a THPS1 package argument it also loads the real effect table and
// banks and renders a few effects.
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "audio/mixer.h"

using namespace thps::audio;
static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
#define CHECK_EQ(a, b) do { ++checks; const long long x_ = (long long)(a), y_ = (long long)(b); if (x_ != y_) { std::fprintf(stderr, "FAIL %s:%d %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, x_, y_); ++fails; } } while (0)

static std::vector<int16_t> g_const(4000, 16384);

static SfxDef def(uint32_t descriptor, int note, int percent, int tones, bool looping, uint16_t a1 = 0x80FF, uint16_t a2 = 0x1FC0) {
  SfxDef d;
  d.descriptor = descriptor;
  d.note_vol = (static_cast<uint32_t>(note) << 16) | static_cast<uint32_t>(percent);
  for (int i = 0; i < tones; ++i) {
    SfxVoiceDef v;
    v.pcm = g_const.data();
    v.len = static_cast<uint32_t>(g_const.size());
    v.looping = looping;
    v.center = 83; v.shift = 59;
    v.adsr1 = a1; v.adsr2 = a2;
    d.voices.push_back(v);
  }
  return d;
}

int main() {
  // SsPitchFromNote: native at the tone's centre, and the 1114 that the bonus pickup's pitch 1114 corresponds to.
  CHECK_EQ(spu_pitch(60, 60, 0), 4096);
  CHECK_EQ(spu_pitch(72, 60, 0), 8192);
  CHECK_EQ(spu_pitch(60, 83, 59), 1114);

  SfxBank bank;
  bank.sfx.resize(10);
  bank.sfx[0] = def(0x80000001, 0, 100, 1, true);   // looping, 100%
  bank.sfx[1] = def(0x00000001, 0, 500, 1, false);  // loud one-shot
  bank.sfx[2] = def(0x00000007, 0, 100, 3, false);  // three tones
  bank.sfx[3] = def(0, 0, 100, 0, false);           // no tones
  bank.sfx[4] = def(0x00000001, 60, 0, 1, false);   // 0% volume
  Mixer mx(&bank, 12);
  CHECK_EQ(mx.master_level(), 16380);

  // play: out = (vol * master * percent / 100 * 4) >> 16 on both channels, vol clamped to 16384.
  uint32_t a = mx.play(0, 8192);
  CHECK_EQ(a, 1);
  CHECK_EQ(mx.voice_volume(0, 0), 8190);
  CHECK_EQ(mx.voice_volume(0, 1), 8190);
  CHECK_EQ(mx.voice_pitch(0), 1114);  // note 0 -> 60
  uint32_t b = mx.play(1, 8192);
  CHECK_EQ(b, 2);
  CHECK_EQ(mx.voice_volume(1, 0), 16383);  // 500%: clamps
  uint32_t c = mx.play(0, 99999);
  CHECK_EQ(mx.voice_volume(__builtin_ctz(c), 0), (int)(((int64_t)16384 * 16380 * 4) >> 16));
  CHECK_EQ(mx.play(3, 8192), 0);    // no tones: nothing
  CHECK_EQ(mx.play(-1, 8192), 0);
  CHECK_EQ(mx.play(0xFFFF, 8192), 0);
  CHECK_EQ(mx.play(99, 8192), 0);
  mx.stop(a | b | c);

  // modify_vol: scaled by master >> 14 and clamped; set_pitch clamps to 0x3FFF.
  uint32_t d = mx.play(0, 8192);
  mx.modify_vol(d, 5669, 5669);
  const int vd = __builtin_ctz(d);
  CHECK_EQ(mx.voice_volume(vd, 0), (5669 * 16380) >> 14);
  mx.modify_vol(d, 99999, 100);
  CHECK_EQ(mx.voice_volume(vd, 0), (16383 * 16380) >> 14);
  CHECK_EQ(mx.voice_volume(vd, 1), (100 * 16380) >> 14);
  mx.set_pitch(d, 700);
  CHECK_EQ(mx.voice_pitch(vd), 700);
  mx.set_pitch(d, 99999);
  CHECK_EQ(mx.voice_pitch(vd), 0x3FFF);
  mx.stop(d);

  // SFX volume option: 0 silences, 6 -> 8190.
  { Mixer m0(&bank, 0); uint32_t v = m0.play(0, 8192); CHECK_EQ(m0.voice_volume(__builtin_ctz(v), 0), 0); }
  { Mixer m6(&bank, 6); CHECK_EQ(m6.master_level(), 8190); }
  { Mixer mz(&bank, 12); uint32_t v = mz.play(4, 8192); CHECK_EQ(mz.voice_volume(__builtin_ctz(v), 0), 0); }

  // Allocation: three tones take the three lowest free voices; with 24 busy a new effect plays nothing and
  // frees what it took.
  {
    Mixer m(&bank, 12);
    uint32_t t = m.play(2, 8192);
    CHECK_EQ(t, 7);
    for (int i = 0; i < 21; ++i) CHECK(m.play(0, 8192) != 0);
    CHECK_EQ(m.busy_mask(), 0xFFFFFFu);
    CHECK_EQ(m.play(2, 8192), 0);
    CHECK_EQ(m.play(0, 8192), 0);
    CHECK_EQ(m.busy_mask(), 0xFFFFFFu);
    m.stop(t);
    int16_t buf[2 * 4000];
    m.render(buf, 4000);  // the released voices fade out
    CHECK((m.busy_mask() & 7) == 0);
    CHECK(m.play(2, 8192) != 0);
  }

  // Rendering: attack reaches full level quickly (adsr 80FF/1FC0), a looping voice never ends, a one-shot
  // ends at its last sample (3 pitch steps of 1114/4096 per frame -> 4000 / 0.272 = ~14700 frames), and
  // stop() releases to silence.
  {
    Mixer m(&bank, 12);
    m.play(0, 8192);
    std::vector<int16_t> buf(2 * 20000);
    m.render(buf.data(), 20000);
    CHECK(buf[2 * 50] > 3000);          // full volume: 16384 * (8190 / 16384) ~ 8190
    CHECK(buf[2 * 19999] > 3000);       // still looping
    CHECK_EQ(m.busy_mask(), 1);
    m.stop(1);
    m.render(buf.data(), 20000);        // release shift 0: fast
    CHECK_EQ(m.busy_mask(), 0);
    CHECK_EQ(buf[2 * 19999], 0);
    Mixer n(&bank, 12);
    n.play(2, 8192);                    // one-shot, three voices
    n.render(buf.data(), 20000);
    CHECK_EQ(n.busy_mask(), 0);         // ran off the end of the sample
    // Silent after a voice ends; mixing three voices sums.
    Mixer o(&bank, 12);
    o.play(2, 8192);
    o.render(buf.data(), 100);
    CHECK(buf[2 * 99] > 3 * 4000 || buf[2 * 99] == 32767);

    // Output scale 50% halves rendered amplitude cleanly; mute produces exact silence while still advancing voices.
    Mixer full(&bank, 12), half(&bank, 12), muted(&bank, 12);
    half.set_output_scale_pct(50);
    muted.set_output_scale_pct(50);
    muted.set_muted(true);
    CHECK_EQ(half.output_scale_pct(), 50);
    CHECK(muted.is_muted());
    full.play(0, 8192);
    half.play(0, 8192);
    muted.play(2, 8192);
    std::vector<int16_t> bf(2 * 200), bh(2 * 200), bm(2 * 20000);
    full.render(bf.data(), 200);
    half.render(bh.data(), 200);
    CHECK(bf[2 * 100] > 3000);
    CHECK_EQ(bh[2 * 100], bf[2 * 100] / 2);
    CHECK_EQ(bh[2 * 100 + 1], bf[2 * 100 + 1] / 2);
    muted.render(bm.data(), 20000);
    bool any_nonzero = false;
    for (int16_t s : bm) any_nonzero |= (s != 0);
    CHECK(!any_nonzero);
    CHECK_EQ(muted.busy_mask(), 0);  // one-shot expired cleanly even while muted
    muted.set_muted(false);
    CHECK(!muted.is_muted());
  }

  // Real data (optional): the THPS1 package.
  if (const char* path = std::getenv("THPS_TEST_PKG")) {
    std::string err;
    auto pkg = thps::Package::open(path, &err);
    CHECK(pkg != nullptr);
    if (pkg) {
      auto real = SfxBank::load(*pkg, "SkWare_T.trg", &err);
      if (!real) std::fprintf(stderr, "load: %s\n", err.c_str());
      CHECK(real != nullptr);
      if (real) {
        CHECK_EQ(real->level_id, 0);
        CHECK_EQ(real->sfx.size(), 175);
        CHECK(real->sfx[6].voices.size() == 1 && real->sfx[6].voices[0].pcm != nullptr);   // ollie
        CHECK(real->sfx[0].voices[0].looping && (real->sfx[0].descriptor >> 31));          // concrete roll loops
        CHECK(!real->sfx[162].voices.empty());                                              // special chime
        Mixer m(real.get(), 12);
        const int ids[] = {6, 5, 36, 8, 20, 19, 18, 0, 7, 12};
        for (int id : ids) {
          const uint32_t v = m.play(id, 8192);
          CHECK(v != 0);
          std::vector<int16_t> buf(2 * 4410);
          m.render(buf.data(), 4410);
          int peak = 0;
          for (int16_t s : buf) peak = std::max(peak, std::abs(static_cast<int>(s)));
          if (peak == 0) std::fprintf(stderr, "sfx %d rendered silence\n", id);
          CHECK(peak > 0);
          m.stop(v);
        }
        auto school = SfxBank::load(*pkg, "SkSchl_T.trg", &err);
        CHECK(school && school->level_id == 1);
        CHECK(school && !school->sfx[58].voices.empty() && school->sfx[58].voices[0].pcm != nullptr);  // level-bank glass
        auto none = SfxBank::load(*pkg, "unknown", &err);
        CHECK(none && none->level_id == -1);
      }
    }
  }
  if (fails) { std::fprintf(stderr, "%d of %d checks failed\n", fails, checks); return 1; }
  std::printf("mixer_headless: %d checks passed\n", checks);
  return 0;
}
