#include "mixer.h"

#include <algorithm>
#include <cmath>

namespace thps::audio {

SfxBank::~SfxBank() { thps_audio_free(raw_); }

std::unique_ptr<SfxBank> SfxBank::load(const Package& pkg, const std::string& trg_name, std::string* err) {
  ThpsAudio* a = nullptr;
  if (thps_audio_load(pkg.raw(), trg_name.empty() ? nullptr : trg_name.c_str(), &a) != THPS_OK) {
    char buf[256] = {};
    thps_last_error(buf, sizeof buf);
    if (err) *err = buf;
    return nullptr;
  }
  auto bank = std::make_unique<SfxBank>();
  bank->raw_ = a;
  bank->level_id = thps_audio_level_id(a);
  for (uint32_t id = 0; id < 175; ++id) {
    SfxDef d;
    if (thps_audio_sfx(a, id, &d.descriptor, &d.note_vol) != THPS_OK) break;
    ThpsSfxVoice tmp[16];
    const size_t n = std::min<size_t>(16, thps_audio_sfx_voices(a, id, tmp, 16));
    for (size_t i = 0; i < n; ++i) {
      SfxVoiceDef v;
      v.pcm = tmp[i].pcm;
      v.len = tmp[i].pcm_len;
      v.loop_start = tmp[i].loop_start;
      v.looping = tmp[i].looping != 0;
      v.center = tmp[i].center;
      v.shift = tmp[i].shift;
      v.adsr1 = tmp[i].adsr1;
      v.adsr2 = tmp[i].adsr2;
      d.voices.push_back(v);
    }
    bank->sfx.push_back(std::move(d));
  }
  return bank;
}

int32_t spu_pitch(int note, int center, int shift) {
  const double semis = static_cast<double>(note - center) + static_cast<double>(shift) / 128.0;
  const double p = 4096.0 * std::pow(2.0, semis / 12.0);
  return static_cast<int32_t>(std::clamp(p, 0.0, 16383.0));
}

void Mixer::set_sfx_volume(int v) { master_ = std::clamp(v, 0, 12) * 1365; }

void Mixer::set_output_scale_pct(int pct) {
  std::lock_guard<std::mutex> l(m_);
  output_scale_pct_ = std::clamp(pct, 0, 200);
}

int Mixer::output_scale_pct() const {
  std::lock_guard<std::mutex> l(m_);
  return output_scale_pct_;
}

void Mixer::set_muted(bool muted) {
  std::lock_guard<std::mutex> l(m_);
  muted_ = muted;
}

bool Mixer::is_muted() const {
  std::lock_guard<std::mutex> l(m_);
  return muted_;
}

uint32_t Mixer::busy() const {
  uint32_t m = 0;
  for (int i = 0; i < kVoices; ++i)
    if (voices_[i].phase != Phase::Off) m |= 1u << i;
  return m;
}
uint32_t Mixer::busy_mask() const { std::lock_guard<std::mutex> l(m_); return busy(); }
int32_t Mixer::voice_volume(int v, int ch) const { std::lock_guard<std::mutex> l(m_); return ch ? voices_[v].vol_r : voices_[v].vol_l; }
int32_t Mixer::voice_pitch(int v) const { std::lock_guard<std::mutex> l(m_); return voices_[v].pitch; }

uint32_t Mixer::play(int32_t id, int32_t vol) {
  if (id < 0 || id == 0xFFFF || !bank_ || id >= static_cast<int32_t>(bank_->sfx.size())) return 0;
  const SfxDef& d = bank_->sfx[id];
  if (d.voices.empty()) return 0;
  vol = std::min(vol, 16384);
  // out = (vol * (master * percent / 100) * 4) >> 16, equal on both channels. The product needs 64 bits for
  // the loud effects (500%), where the retail 32-bit arithmetic would wrap; the intended value clamps.
  std::lock_guard<std::mutex> l(m_);
  const int64_t p = static_cast<int64_t>(master_) * d.vol_percent() / 100;
  const int32_t out = static_cast<int32_t>(std::clamp<int64_t>((static_cast<int64_t>(vol) * p * 4) >> 16, -16383, 16383));
  uint32_t mask = 0;
  for (const SfxVoiceDef& def : d.voices) {
    int free_v = -1;
    for (int i = 0; i < kVoices; ++i)
      if (voices_[i].phase == Phase::Off && !(mask & (1u << i))) { free_v = i; break; }
    if (free_v < 0) {  // any failed allocation plays nothing
      for (int i = 0; i < kVoices; ++i)
        if (mask & (1u << i)) voices_[i].phase = Phase::Off;
      return 0;
    }
    Voice& v = voices_[free_v];
    v = Voice{};
    v.def = def;
    v.base_pitch = v.pitch = spu_pitch(d.note(), def.center, def.shift);
    v.vol_l = v.vol_r = out;
    v.phase = def.pcm && def.len ? Phase::Attack : Phase::Off;
    mask |= 1u << free_v;
  }
  return mask;
}

void Mixer::modify_vol(uint32_t mask, int32_t l, int32_t r) {
  l = std::min(l, 16383);
  r = std::min(r, 16383);
  l = std::clamp((l * master_) >> 14, -16383, 16383);
  r = std::clamp((r * master_) >> 14, -16383, 16383);
  std::lock_guard<std::mutex> lk(m_);
  for (int i = 0; i < kVoices; ++i)
    if (mask & (1u << i)) { voices_[i].vol_l = l; voices_[i].vol_r = r; }
}

void Mixer::set_pitch(uint32_t mask, int32_t pitch) {
  std::lock_guard<std::mutex> lk(m_);
  for (int i = 0; i < kVoices; ++i)
    if (mask & (1u << i)) voices_[i].pitch = std::clamp(pitch, 0, 0x3FFF);
}

void Mixer::stop(uint32_t mask) {
  std::lock_guard<std::mutex> lk(m_);
  for (int i = 0; i < kVoices; ++i)
    if ((mask & (1u << i)) && voices_[i].phase != Phase::Off) {
      voices_[i].phase = Phase::Release;
      voices_[i].counter = 0;  // the envelope's rate counter restarts with the phase
    }
}

// SPU ADSR (one step per output sample). adsr1 = bits 0..15, adsr2 = bits 16..31 of the 32-bit register:
// sustain level, decay shift, attack step/shift/mode in adsr1; release shift/mode and the sustain step,
// shift, direction and mode in adsr2.
void Mixer::env_step(Voice& v) {
  int shift = 0, step = 0;
  bool exp = false, dec = false;
  const uint16_t a1 = v.def.adsr1, a2 = v.def.adsr2;
  switch (v.phase) {
    case Phase::Attack: shift = (a1 >> 10) & 31; step = 7 - ((a1 >> 8) & 3); exp = (a1 >> 15) & 1; break;
    case Phase::Decay: shift = (a1 >> 4) & 15; step = -8; exp = true; dec = true; break;
    case Phase::Sustain:
      shift = (a2 >> 8) & 31;
      dec = (a2 >> 14) & 1;
      step = dec ? -8 + ((a2 >> 6) & 3) : 7 - ((a2 >> 6) & 3);
      exp = (a2 >> 15) & 1;
      break;
    case Phase::Release: shift = a2 & 31; step = -8; exp = (a2 >> 5) & 1; dec = true; break;
    case Phase::Off: return;
  }
  int32_t cycles = 1 << std::max(0, shift - 11);
  if (shift < 11) step <<= (11 - shift);
  if (exp && !dec && v.level > 0x6000) cycles *= 4;
  if (exp && dec) step = (step * v.level) >> 15;
  if (--v.counter > 0) return;
  v.counter = cycles;
  v.level = std::clamp(v.level + step, 0, 0x7FFF);
  switch (v.phase) {
    case Phase::Attack: if (v.level >= 0x7FFF) { v.phase = Phase::Decay; v.counter = 0; } break;
    case Phase::Decay: if (v.level <= ((a1 & 15) + 1) * 0x800) { v.phase = Phase::Sustain; v.counter = 0; } break;
    case Phase::Release: if (v.level <= 0) v.phase = Phase::Off; break;
    default: break;
  }
}

void Mixer::render(int16_t* out, int frames) {
  std::lock_guard<std::mutex> lk(m_);
  for (int f = 0; f < frames; ++f) {
    int32_t l = 0, r = 0;
    for (Voice& v : voices_) {
      if (v.phase == Phase::Off) continue;
      const uint32_t i = static_cast<uint32_t>(v.pos);
      const double frac = v.pos - i;
      const int32_t s0 = v.def.pcm[i];
      uint32_t j = i + 1;
      if (j >= v.def.len) j = v.def.looping ? v.def.loop_start : i;
      const int32_t s1 = v.def.pcm[j];
      const int32_t s = static_cast<int32_t>(s0 + (s1 - s0) * frac);
      const int32_t e = (s * v.level) >> 15;
      l += (e * v.vol_l) >> 14;
      r += (e * v.vol_r) >> 14;
      env_step(v);
      v.pos += v.pitch / 4096.0;
      if (v.pos >= v.def.len) {
        if (v.def.looping && v.def.len > v.def.loop_start) v.pos = v.def.loop_start + std::fmod(v.pos - v.def.len, std::max<double>(1.0, v.def.len - v.def.loop_start));
        else v.phase = Phase::Off;
      }
    }
    if (muted_ || output_scale_pct_ == 0) {
      out[2 * f] = 0;
      out[2 * f + 1] = 0;
    } else {
      int32_t cl = std::clamp(l, -32768, 32767);
      int32_t cr = std::clamp(r, -32768, 32767);
      if (output_scale_pct_ != 100) {
        cl = std::clamp((cl * output_scale_pct_) / 100, -32768, 32767);
        cr = std::clamp((cr * output_scale_pct_) / 100, -32768, 32767);
      }
      out[2 * f] = static_cast<int16_t>(cl);
      out[2 * f + 1] = static_cast<int16_t>(cr);
    }
  }
}

}  // namespace thps::audio
