//! PS-X EXE reader and the physics tuning tables of `SLUS_008.60` (spec the clean-room format spec
//! section 1.5, Milestone 2B). Nothing here embeds game data: tables are read from the user's own
//! executable at run time, or regenerated from the closed-form definitions below (which reproduce
//! the retail lookup tables exactly, verified against the disc).

use crate::{fmt_err, u16le, u32le, Result};

pub const HEADER_SIZE: usize = 0x800;
pub const SQRT_LUT_ADDR: u32 = 0x800C_7C90;
pub const SQRT_LUT_LEN: usize = 3072;
pub const SINCOS_LUT_ADDR: u32 = 0x800C_9670;
/// 4096 entries plus 4 pad entries (spec 1.5 #3).
pub const SINCOS_LUT_LEN: usize = 4100;
pub const TRUCK_TURN_ADDR: u32 = 0x800B_E42C;
pub const SKATER_TABLE_ADDR: u32 = 0x800A_44FC;
pub const SKATER_RECORD_SIZE: usize = 0x154;
pub const SKATER_COUNT: usize = 11;
pub const DECKS_PER_SKATER: usize = 8;
/// Camera tables (spec the clean-room format spec, camera section 9.3).
pub const TRICK_TABLE_ADDR: u32 = 0x800A_7358;
pub const TRICK_COUNT: usize = 67;
pub const TRICK_RECORD_SIZE: usize = 44;
pub const STYLE_ALT_ADDR: u32 = 0x800A_7250;
pub const STYLE_ALT_COUNT: usize = 6;
pub const GRIND_SCORE_ADDR: u32 = 0x800A_7EDC;
pub const GRIND_NAME_ADDR: u32 = 0x800A_7EF0;
pub const GRIND_DIRS: usize = 11;
pub const GTE_SQRT_ADDR: u32 = 0x800D_0A9C;
pub const GTE_RSQRT_ADDR: u32 = 0x800C_E548;
pub const CORDIC_ATAN_ADDR: u32 = 0x800C_E6D4;
pub const CAM_PRESET_ADDR: u32 = 0x800C_1118;
pub const CAM_POINT_FLAGS_ADDR: u32 = 0x800B_E22C;
pub const CAM_POINT_FLAGS_LEN: usize = 70;
/// CORDIC arctangent constants (brads) used by the camera's aim computation; these 12 values are not a
/// plain rounding of `atan(2^-i)`, so they are fixed here and cross-checked against the disc.
pub const CORDIC_ATAN: [i32; 12] = [511, 302, 159, 81, 41, 20, 10, 5, 3, 1, 0, 0];
/// Five `int32[7]` arrays: replay position/Euler/flip payload widths and two encoder-side arrays.
pub const REC_BIT_TABLE_ADDR: u32 = 0x800B_F498;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ExeInfo {
    pub entry: u32,
    pub load_addr: u32,
    pub size: u32,
}

pub fn parse_header(b: &[u8]) -> Result<ExeInfo> {
    if b.len() < HEADER_SIZE || &b[0..8] != b"PS-X EXE" {
        return fmt_err("exe: not a PS-X EXE");
    }
    let info = ExeInfo { entry: u32le(b, 0x10).unwrap(), load_addr: u32le(b, 0x18).unwrap(), size: u32le(b, 0x1C).unwrap() };
    if info.load_addr < 0x8000_0000 || (HEADER_SIZE + info.size as usize) > b.len() {
        return fmt_err("exe: header load address/size inconsistent with file length");
    }
    Ok(info)
}

impl ExeInfo {
    /// File offset of a RAM address inside the loaded image.
    pub fn ram_to_file(&self, addr: u32) -> Option<usize> {
        let rel = addr.checked_sub(self.load_addr)?;
        (rel < self.size).then_some(rel as usize + HEADER_SIZE)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Deck {
    pub req_tapes: u8,
    pub stats: [i32; 5],
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SkaterRecord {
    /// Ollie, Speed, Air, Balance, unused.
    pub base_stats: [i32; 5],
    /// Special-combo family id (record offset 0x0C).
    pub combo_id: i32,
    /// Stance string starts with `R`/`r` (regular); otherwise goofy.
    pub regular_stance: bool,
    pub decks: [Deck; DECKS_PER_SKATER],
}

/// One entry of the executable's trick table (44 bytes, section 5.2 of the 2026-12-01 spec).
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct Trick {
    pub flags: i32,
    /// Skeletal animation index; 78 marks an unused slot.
    pub anim_id: i32,
    pub anim_speed: i32,
    pub name: String,
    pub hold_frame: i32,
    pub safe_end_window: i32,
    pub bail_min_frame: i32,
    pub base_score: i32,
    pub flip_count: i32,
    pub flip_speed: i32,
    pub auto_tap_spin: i32,
}

/// Camera rig preset `{y_offset, pitch, dist}`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct CamPreset {
    pub y_offset: i16,
    pub pitch: i16,
    pub dist: i16,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PhysTables {
    pub sqrt_lut: Vec<u16>,
    /// `(sin, cos)` in Q4.12, `SINCOS_LUT_LEN` entries.
    pub sincos_lut: Vec<[i16; 2]>,
    /// Truck tightness -> turn stat (`{5, 3, 1}` on retail).
    pub truck_turn: [i32; 3],
    pub skaters: Vec<SkaterRecord>,
    pub cam_presets: [CamPreset; 5],
    /// The 66 tricks plus the `flags == -1` terminator.
    pub tricks: Vec<Trick>,
    /// Per-style replacements for tricks 6, 9 and 10.
    pub style_alt: Vec<Trick>,
    pub grind_scores: [u16; 10],
    pub grind_names: Vec<String>,
    /// Per camera point: low byte = zoom weight, bit 0x100 = dynamic distance zoom.
    pub cam_point_flags: Vec<i32>,
}

/// `sqrt_lut[k] = isqrt((2 * (1024 + k) + 1) << 19)`; reproduces the retail table bit for bit.
pub fn generate_sqrt_lut() -> Vec<u16> {
    (0..SQRT_LUT_LEN as u64)
        .map(|k| {
            let n = (2 * (1024 + k) + 1) << 19;
            let mut r = (n as f64).sqrt() as u64;
            while r * r > n {
                r -= 1;
            }
            while (r + 1) * (r + 1) <= n {
                r += 1;
            }
            r as u16
        })
        .collect()
}

/// `(round(sin * 4096), round(cos * 4096))` over the 4096-step circle; the four pad entries repeat
/// the retail layout (`sin` continues to rise, `cos` fixed) and are not used by the simulation.
pub fn generate_sincos_lut() -> Vec<[i16; 2]> {
    let mut v: Vec<[i16; 2]> = (0..4096)
        .map(|i| {
            let a = std::f64::consts::TAU * i as f64 / 4096.0;
            [(a.sin() * 4096.0 + 0.5).floor() as i16, (a.cos() * 4096.0 + 0.5).floor() as i16]
        })
        .collect();
    v.extend((0..4).map(|k| [(6144 + k) as i16, 8064]));
    v
}

fn read_i32(b: &[u8], o: usize) -> Result<i32> {
    u32le(b, o).map(|v| v as i32).ok_or_else(|| crate::Error::Format(format!("exe: read past end at {o:#x}")))
}

/// Reads all tables from the executable image and validates their shape.
pub fn extract_tables(b: &[u8]) -> Result<PhysTables> {
    let info = parse_header(b)?;
    let at = |addr: u32, len: usize, what: &str| -> Result<usize> {
        let o = info.ram_to_file(addr).ok_or_else(|| crate::Error::Format(format!("exe: {what} address {addr:#x} outside image")))?;
        if o + len > b.len() {
            return fmt_err(format!("exe: {what} overruns file"));
        }
        Ok(o)
    };
    let o = at(SQRT_LUT_ADDR, SQRT_LUT_LEN * 2, "sqrt_lut")?;
    let sqrt_lut: Vec<u16> = (0..SQRT_LUT_LEN).map(|i| u16le(b, o + i * 2).unwrap()).collect();
    let o = at(SINCOS_LUT_ADDR, SINCOS_LUT_LEN * 4, "sincos_lut")?;
    let sincos_lut: Vec<[i16; 2]> =
        (0..SINCOS_LUT_LEN).map(|i| [u16le(b, o + i * 4).unwrap() as i16, u16le(b, o + i * 4 + 2).unwrap() as i16]).collect();
    let o = at(TRUCK_TURN_ADDR, 12, "truck_turn_table")?;
    let truck_turn = [read_i32(b, o)?, read_i32(b, o + 4)?, read_i32(b, o + 8)?];
    let base = at(SKATER_TABLE_ADDR, SKATER_COUNT * SKATER_RECORD_SIZE, "skater_stat_table")?;
    let mut skaters = Vec::new();
    for i in 0..SKATER_COUNT {
        let r = base + i * SKATER_RECORD_SIZE;
        let mut base_stats = [0; 5];
        for (k, s) in base_stats.iter_mut().enumerate() {
            *s = read_i32(b, r + 0x18 + k * 4)?;
        }
        let ptr = u32le(b, r + 0x40).unwrap();
        let regular_stance = info.ram_to_file(ptr).and_then(|f| b.get(f)).is_some_and(|&c| c == b'R' || c == b'r');
        let mut decks = [Deck::default(); DECKS_PER_SKATER];
        for (d, deck) in decks.iter_mut().enumerate() {
            let o = r + 0x54 + d * 32;
            deck.req_tapes = *b.get(o + 8).ok_or_else(|| crate::Error::Format("exe: deck record past end".into()))?;
            for (k, stat) in deck.stats.iter_mut().enumerate() {
                *stat = read_i32(b, o + 0x0C + k * 4)?;
            }
        }
        skaters.push(SkaterRecord { base_stats, combo_id: read_i32(b, r + 0x0C)?, regular_stance, decks });
    }
    let o = at(CAM_PRESET_ADDR, 5 * 12, "camera preset table")?;
    let mut cam_presets = [CamPreset { y_offset: 0, pitch: 0, dist: 0 }; 5];
    for (i, p) in cam_presets.iter_mut().enumerate() {
        *p = CamPreset {
            y_offset: u16le(b, o + i * 12).unwrap() as i16,
            pitch: u16le(b, o + i * 12 + 2).unwrap() as i16,
            dist: u16le(b, o + i * 12 + 4).unwrap() as i16,
        };
    }
    let o = at(CAM_POINT_FLAGS_ADDR, CAM_POINT_FLAGS_LEN * 4, "camera point flags")?;
    let cam_point_flags = (0..CAM_POINT_FLAGS_LEN).map(|i| read_i32(b, o + i * 4)).collect::<Result<Vec<_>>>()?;
    let cstr_at = |ptr: u32| -> String {
        info.ram_to_file(ptr)
            .and_then(|f| b.get(f..))
            .map(|r| r.iter().take_while(|&&c| c != 0).map(|&c| c as char).collect())
            .unwrap_or_default()
    };
    let read_tricks = |addr: u32, n: usize, what: &str| -> Result<Vec<Trick>> {
        let o = at(addr, n * TRICK_RECORD_SIZE, what)?;
        (0..n)
            .map(|i| {
                let r = o + i * TRICK_RECORD_SIZE;
                let name_ptr = u32le(b, r + 0x0C).unwrap_or(0);
                Ok(Trick {
                    flags: read_i32(b, r)?,
                    anim_id: read_i32(b, r + 4)?,
                    anim_speed: read_i32(b, r + 8)?,
                    name: if name_ptr >= 0x8000_0000 { cstr_at(name_ptr) } else { String::new() },
                    hold_frame: read_i32(b, r + 0x10)?,
                    safe_end_window: read_i32(b, r + 0x14)?,
                    bail_min_frame: read_i32(b, r + 0x18)?,
                    base_score: read_i32(b, r + 0x1C)?,
                    flip_count: read_i32(b, r + 0x20)?,
                    flip_speed: read_i32(b, r + 0x24)?,
                    auto_tap_spin: read_i32(b, r + 0x28)?,
                })
            })
            .collect()
    };
    let tricks = read_tricks(TRICK_TABLE_ADDR, TRICK_COUNT, "trick table")?;
    if tricks.last().map(|t| t.flags) != Some(-1) {
        return fmt_err("exe: trick table has no terminator");
    }
    let style_alt = read_tricks(STYLE_ALT_ADDR, STYLE_ALT_COUNT, "style alternate flips")?;
    let o = at(GRIND_SCORE_ADDR, 20, "grind score table")?;
    let mut grind_scores = [0u16; 10];
    for (i, g) in grind_scores.iter_mut().enumerate() {
        *g = u16le(b, o + i * 2).unwrap();
    }
    let o = at(GRIND_NAME_ADDR, GRIND_DIRS * 4, "grind name table")?;
    let grind_names = (0..GRIND_DIRS).map(|i| cstr_at(u32le(b, o + i * 4).unwrap_or(0))).collect();
    Ok(PhysTables { sqrt_lut, sincos_lut, truck_turn, skaters, cam_presets, tricks, style_alt, grind_scores, grind_names, cam_point_flags })
}

/// The five `int32[7]` replay bit-width arrays from the executable (spec: `.REC` section 3.2).
pub fn rec_bit_tables(exe: &[u8]) -> Result<[[i32; 7]; 5]> {
    let info = parse_header(exe)?;
    let base = info.ram_to_file(REC_BIT_TABLE_ADDR).ok_or_else(|| crate::Error::Format("exe: rec table outside image".into()))?;
    let mut out = [[0i32; 7]; 5];
    for (a, arr) in out.iter_mut().enumerate() {
        for (i, v) in arr.iter_mut().enumerate() {
            *v = read_i32(exe, base + (a * 7 + i) * 4)?;
        }
    }
    Ok(out)
}

/// `gte_sqrt_table[m - 64] = isqrt(m << 18)` for `m` in `64..=255` (matches the retail table exactly).
pub fn generate_gte_sqrt_lut() -> Vec<u16> {
    (64u64..256).map(|m| isqrt(m << 18) as u16).collect()
}

/// `gte_rsqrt_table[m - 64] = floor(32768 / sqrt(m))` (matches the retail table exactly).
pub fn generate_gte_rsqrt_lut() -> Vec<u16> {
    (64u64..256).map(|m| isqrt((1u64 << 30) / m) as u16).collect()
}

fn isqrt(n: u64) -> u64 {
    let mut r = (n as f64).sqrt() as u64;
    while r * r > n {
        r -= 1;
    }
    while (r + 1) * (r + 1) <= n {
        r += 1;
    }
    r
}

/// The camera's GTE sqrt / rsqrt tables and CORDIC constants as stored in the executable.
pub fn camera_math_tables(exe: &[u8]) -> Result<(Vec<u16>, Vec<u16>, [i32; 12])> {
    let info = parse_header(exe)?;
    let rd = |addr: u32, what: &str| {
        info.ram_to_file(addr).ok_or_else(|| crate::Error::Format(format!("exe: {what} outside image")))
    };
    let o = rd(GTE_SQRT_ADDR, "gte_sqrt_table")?;
    let sq = (0..192).map(|i| u16le(exe, o + i * 2).ok_or_else(|| crate::Error::Format("exe: short".into()))).collect::<Result<Vec<_>>>()?;
    let o = rd(GTE_RSQRT_ADDR, "gte_rsqrt_table")?;
    let rs = (0..192).map(|i| u16le(exe, o + i * 2).ok_or_else(|| crate::Error::Format("exe: short".into()))).collect::<Result<Vec<_>>>()?;
    let o = rd(CORDIC_ATAN_ADDR, "cordic_atan_table")?;
    let mut cd = [0i32; 12];
    for (i, v) in cd.iter_mut().enumerate() {
        *v = read_i32(exe, o + i * 4)?;
    }
    Ok((sq, rs, cd))
}

/// Per-animation frame counts from the `0x2C` packet of a skater `.PSX` (spec 1.5 #6): `u32 count`,
/// then `count` 8-byte headers whose byte 0 is `num_frames`... the spec places it at `+8 + anim * 8`
/// from the payload start, i.e. byte 0 of header `anim` once the 8-byte preamble is skipped.
pub fn anim_frame_counts(psx: &[u8]) -> Result<Vec<u8>> {
    let info = crate::psx::parse(psx)?;
    let Some(p) = info.packets.iter().find(|p| p.kind == crate::psx::PKT_ANIM_EULER) else {
        return fmt_err("psx: no 0x2C animation packet");
    };
    let data = &psx[p.start as usize..(p.start + p.size) as usize];
    let count = u32le(data, 0).ok_or_else(|| crate::Error::Format("psx: truncated 0x2C packet".into()))? as usize;
    if count > 4096 {
        return fmt_err("psx: absurd animation count");
    }
    (0..count)
        .map(|a| data.get(8 + a * 8).copied().ok_or_else(|| crate::Error::Format("psx: 0x2C headers overrun".into())))
        .collect()
}

/// THPS2's skater table (`SLUS_010.66`): 0x154-byte records from this address (ADR-054).
pub const THPS2_SKATER_TABLE_ADDR: u32 = 0x800B_6834;
pub const THPS2_SKATER_RECORD_SIZE: usize = 0x154;
const THPS2_MAX_SKATERS: usize = 24;
/// THPS 4 (PS1, `SLUS_014.85`) uses the THPS2 record layout from this address (ADR-056).
pub const THPS4_SKATER_TABLE_ADDR: u32 = 0x800B_9B00;

/// One selectable skater: the name the game shows, the model file (`<model>.psx`) and, for THPS2, the twelve
/// stat bytes of record offsets 0x128..0x134 (their order is not yet mapped to named stats).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RosterEntry {
    pub name: String,
    pub model: String,
    pub stats: Vec<u8>,
}

/// The skater roster read from a game's own executable at run time (nothing is embedded). THPS1 keeps the
/// model id at record offset 0x00 and the name at 0x2C; THPS2 keeps the model id at 0x00 and the name at 0x20
/// of records that start at [`THPS2_SKATER_TABLE_ADDR`]. THPS2's four custom-skater slots (model `error`) are
/// not listed. Other game ids have no known table: empty list.
pub fn skater_roster(game_id: u32, b: &[u8]) -> Result<Vec<RosterEntry>> {
    let info = parse_header(b)?;
    let cstr = |ptr: u32| -> Option<String> {
        let f = info.ram_to_file(ptr)?;
        let end = b[f..].iter().position(|&c| c == 0)?;
        let s = std::str::from_utf8(&b[f..f + end]).ok()?;
        (!s.is_empty() && s.len() < 40 && s.bytes().all(|c| (0x20..0x7F).contains(&c))).then(|| s.to_string())
    };
    let mut out = Vec::new();
    let (base, rec, count, name_off, model_off) = match game_id {
        1 => (SKATER_TABLE_ADDR, SKATER_RECORD_SIZE, SKATER_COUNT, 0x2C, 0x00),
        2 => (THPS2_SKATER_TABLE_ADDR, THPS2_SKATER_RECORD_SIZE, THPS2_MAX_SKATERS, 0x20, 0x00),
        4 => (THPS4_SKATER_TABLE_ADDR, THPS2_SKATER_RECORD_SIZE, THPS2_MAX_SKATERS, 0x20, 0x00),
        _ => return Ok(out),
    };
    let first = info.ram_to_file(base).ok_or_else(|| crate::Error::Format("exe: skater table outside image".into()))?;
    for i in 0..count {
        let r = first + i * rec;
        if r + rec > b.len() {
            break;
        }
        let (Some(name), Some(model)) = (cstr(u32le(b, r + name_off).unwrap_or(0)), cstr(u32le(b, r + model_off).unwrap_or(0))) else {
            if game_id != 1 { break } else { continue }
        };
        if game_id != 1 && model.contains('.') {
            break; // past the last record: the next 0x154 bytes are another table (bitmap names)
        }
        if model == "error" {
            continue;
        }
        let stats = if game_id != 1 { b[r + 0x128..r + 0x134].to_vec() } else { Vec::new() };
        out.push(RosterEntry { name, model, stats });
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn generated_tables_have_expected_shape_and_values() {
        let s = generate_sqrt_lut();
        assert_eq!((s.len(), s[0], s[1], s[3071]), (3072, 32775, 32791, 65531));
        assert!(s.windows(2).all(|w| w[0] < w[1]));
        let t = generate_sincos_lut();
        assert_eq!(t.len(), 4100);
        assert_eq!((t[0], t[1], t[2]), ([0, 4096], [6, 4096], [13, 4096]));
        assert_eq!((t[1024], t[2048], t[3072]), ([4096, 0], [0, -4096], [-4096, 0]));
    }

    #[test]
    fn gte_tables_have_expected_shape() {
        let s = generate_gte_sqrt_lut();
        let r = generate_gte_rsqrt_lut();
        assert_eq!((s.len(), s[0], s[1], s[191]), (192, 4096, 4127, 8175));
        assert_eq!((r.len(), r[0], r[1], r[191]), (192, 4096, 4064, 2052));
    }

    #[test]
    fn header_and_address_mapping() {
        let mut b = vec![0u8; HEADER_SIZE + 0x100];
        b[..8].copy_from_slice(b"PS-X EXE");
        b[0x10..0x14].copy_from_slice(&0x8001_0000u32.to_le_bytes());
        b[0x18..0x1C].copy_from_slice(&0x8001_0000u32.to_le_bytes());
        b[0x1C..0x20].copy_from_slice(&0x100u32.to_le_bytes());
        let i = parse_header(&b).unwrap();
        assert_eq!(i.ram_to_file(0x8001_0000), Some(0x800));
        assert_eq!(i.ram_to_file(0x8001_00FF), Some(0x8FF));
        assert_eq!(i.ram_to_file(0x8001_0100), None);
        assert_eq!(i.ram_to_file(0x8000_FFFF), None);
        assert!(parse_header(&b[..0x700]).is_err());
        assert!(extract_tables(&b).is_err()); // tables are outside this tiny image
        b[0] = b'X';
        assert!(parse_header(&b).is_err());
    }
}

/// RAM address and size of the sound-effect voice table (spec Part B1.1): 175 entries of two `u32`.
pub const SFX_TABLE_RAM: u32 = 0x800B_8A9C;
pub const SFX_COUNT: usize = 175;
/// RAM address of the level table (spec disc table): ten entries of 0x78 bytes.
pub const LEVEL_TABLE_RAM: u32 = 0x800A_5398;
const LEVEL_ENTRY: usize = 0x78;

/// One effect: `descriptor` bit 31 loops, bit 30 selects the level bank, bits 22..16 the program, the low
/// 16 bits the tone mask; `note_vol` holds the MIDI note (high 16, 0 = 60) and volume percent (low 16).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SfxEntry {
    pub descriptor: u32,
    pub note_vol: u32,
}

impl SfxEntry {
    pub fn looping(&self) -> bool {
        self.descriptor & 0x8000_0000 != 0
    }
    pub fn level_bank(&self) -> bool {
        self.descriptor & 0x4000_0000 != 0
    }
    pub fn program(&self) -> usize {
        ((self.descriptor >> 16) & 0x7F) as usize
    }
    pub fn tone_mask(&self) -> u16 {
        self.descriptor as u16
    }
    pub fn note(&self) -> u32 {
        let n = self.note_vol >> 16;
        if n == 0 {
            60
        } else {
            n
        }
    }
    pub fn vol_percent(&self) -> u32 {
        self.note_vol & 0xFFFF
    }
}

/// Reads the 175-entry effect table from the boot executable.
pub fn sfx_table(exe: &[u8]) -> Result<Vec<SfxEntry>> {
    let info = parse_header(exe)?;
    let Some(off) = info.ram_to_file(SFX_TABLE_RAM) else { return fmt_err("exe: sfx table outside the image") };
    if off + SFX_COUNT * 8 > exe.len() {
        return fmt_err("exe: sfx table overruns the file");
    }
    Ok((0..SFX_COUNT)
        .map(|i| SfxEntry {
            descriptor: u32le(exe, off + i * 8).unwrap(),
            note_vol: u32le(exe, off + i * 8 + 4).unwrap(),
        })
        .collect())
}

/// A level's names from the level table (strings are NUL-terminated in the executable).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LevelSound {
    pub name: String,
    pub vab_name: String,
    pub trg_name: String,
    pub is_competition: bool,
}

pub fn level_sounds(exe: &[u8]) -> Result<Vec<LevelSound>> {
    let info = parse_header(exe)?;
    let cstr = |ram: u32| -> Option<String> {
        let o = info.ram_to_file(ram)?;
        let end = exe.get(o..)?.iter().position(|&c| c == 0)?;
        Some(String::from_utf8_lossy(&exe[o..o + end]).into_owned())
    };
    let base = info.ram_to_file(LEVEL_TABLE_RAM).ok_or_else(|| crate::Error::Format("exe: level table outside the image".into()))?;
    let mut out = Vec::new();
    for i in 0..9 {
        let o = base + i * LEVEL_ENTRY;
        let (Some(name), Some(vab), Some(trg), Some(comp)) = (u32le(exe, o), u32le(exe, o + 8), u32le(exe, o + 0x14), u32le(exe, o + 0xC)) else {
            return fmt_err("exe: level table overruns the file");
        };
        let (Some(name), Some(vab_name), Some(trg_name)) = (cstr(name), cstr(vab), cstr(trg)) else {
            return fmt_err("exe: level table string pointer outside the image");
        };
        out.push(LevelSound { name, vab_name, trg_name, is_competition: comp != 0 });
    }
    Ok(out)
}

#[cfg(test)]
mod sfx_tests {
    use super::*;

    fn fake_exe() -> Vec<u8> {
        let mut v = vec![0u8; 0x800 + 0x000C_D000];
        v[0..8].copy_from_slice(b"PS-X EXE");
        v[0x10..0x14].copy_from_slice(&0x8009_1F9Cu32.to_le_bytes());
        v[0x18..0x1C].copy_from_slice(&0x8001_0000u32.to_le_bytes());
        v[0x1C..0x20].copy_from_slice(&0x000C_D000u32.to_le_bytes());
        v
    }

    #[test]
    fn sfx_entries_decode_bit_fields() {
        let mut v = fake_exe();
        let off = 0x800 + (SFX_TABLE_RAM - 0x8001_0000) as usize;
        let d = 0x8000_0000u32 | 0x4000_0000 | (3 << 16) | 0x0021;
        v[off + 8 * 15..off + 8 * 15 + 4].copy_from_slice(&d.to_le_bytes());
        v[off + 8 * 15 + 4..off + 8 * 15 + 8].copy_from_slice(&((62u32 << 16) | 150).to_le_bytes());
        let t = sfx_table(&v).unwrap();
        assert_eq!(t.len(), 175);
        let e = t[15];
        assert!(e.looping() && e.level_bank());
        assert_eq!((e.program(), e.tone_mask(), e.note(), e.vol_percent()), (3, 0x21, 62, 150));
        assert_eq!(t[0].note(), 60, "note 0 means middle C");
        assert!(sfx_table(&v[..off + 100]).is_err());
    }
}

/// RAM address of the skater and board table (career spec 4.2 B): 11 records of 0x154 bytes, the same table the roster reads.
pub const CAREER_SKATER_RECORD: usize = 0x154;
pub const CAREER_SKATERS: usize = 11;
const CAREER_BOARDS: usize = 8;

/// A row of the level descriptor table (career spec 4.2 A): the fields the career logic reads, strings resolved.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CareerLevel {
    pub name: String,
    pub city: String,
    pub is_competition: bool,
    pub trg: String,
    pub gold: u32,
    pub silver: u32,
    pub bronze: u32,
    pub goal_name: String,
    pub tapes_to_unlock: i32,
    pub medals_to_unlock: i32,
    pub high_score: i32,
    pub pro_score: i32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CareerBoard {
    pub name: String,
    pub req_tapes: u8,
    pub stat_bonus: [i32; 5],
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CareerSkater {
    pub name: String,
    pub style_combo_id: i32,
    pub base_stats: [i32; 5],
    pub boards: Vec<CareerBoard>,
}

/// The nine stock levels (the tenth entry is the empty sentinel), the eleven skaters with their eight boards each, read at run
/// time from the THPS 1 executable (nothing is embedded).
pub fn career_tables(exe: &[u8]) -> Result<(Vec<CareerLevel>, Vec<CareerSkater>)> {
    let info = parse_header(exe)?;
    let cstr = |ram: u32| -> Option<String> {
        let o = info.ram_to_file(ram)?;
        let end = exe.get(o..)?.iter().position(|&c| c == 0)?;
        Some(String::from_utf8_lossy(&exe[o..o + end]).into_owned())
    };
    let lbase = info.ram_to_file(LEVEL_TABLE_RAM).ok_or_else(|| crate::Error::Format("exe: level table outside the image".into()))?;
    let mut levels = Vec::new();
    for i in 0..10 {
        let o = lbase + i * LEVEL_ENTRY;
        let rd = |off: usize| u32le(exe, o + off);
        let (Some(name_p), Some(city_p), Some(comp), Some(trg_p), Some(g), Some(s), Some(b), Some(goal_p), Some(tapes), Some(medals), Some(high), Some(pro)) =
            (rd(0), rd(4), rd(0xC), rd(0x14), rd(0x18), rd(0x1C), rd(0x20), rd(0x38), rd(0x3C), rd(0x40), rd(0x44), rd(0x48))
        else {
            return fmt_err("exe: level table overruns the file");
        };
        let Some(name) = cstr(name_p) else { return fmt_err("exe: level name pointer outside the image") };
        if name.is_empty() {
            break; // the sentinel
        }
        levels.push(CareerLevel {
            name,
            city: cstr(city_p).unwrap_or_default(),
            is_competition: comp != 0,
            trg: cstr(trg_p).unwrap_or_default(),
            gold: g,
            silver: s,
            bronze: b,
            goal_name: cstr(goal_p).unwrap_or_default(),
            tapes_to_unlock: tapes as i32,
            medals_to_unlock: medals as i32,
            high_score: high as i32,
            pro_score: pro as i32,
        });
    }
    let sbase = info.ram_to_file(SKATER_TABLE_ADDR).ok_or_else(|| crate::Error::Format("exe: skater table outside the image".into()))?;
    let mut skaters = Vec::new();
    for i in 0..CAREER_SKATERS {
        let r = sbase + i * CAREER_SKATER_RECORD;
        if r + CAREER_SKATER_RECORD > exe.len() {
            return fmt_err("exe: skater table overruns the file");
        }
        let name = u32le(exe, r + 0x2C).and_then(cstr).unwrap_or_default();
        let mut base_stats = [0i32; 5];
        for (k, st) in base_stats.iter_mut().enumerate() {
            *st = u32le(exe, r + 0x18 + 4 * k).unwrap_or(0) as i32;
        }
        let mut boards = Vec::new();
        for d in 0..CAREER_BOARDS {
            let bo = r + 0x54 + d * 0x20;
            let mut bonus = [0i32; 5];
            for (k, v) in bonus.iter_mut().enumerate() {
                *v = u32le(exe, bo + 0x0C + 4 * k).unwrap_or(0) as i32;
            }
            boards.push(CareerBoard { name: u32le(exe, bo + 4).and_then(cstr).unwrap_or_default(), req_tapes: exe[bo + 8], stat_bonus: bonus });
        }
        skaters.push(CareerSkater { name, style_combo_id: u32le(exe, r + 0x0C).unwrap_or(0) as i32, base_stats, boards });
    }
    Ok((levels, skaters))
}

#[cfg(test)]
mod career_tests {
    use super::*;

    fn put32(v: &mut [u8], ram: u32, x: u32) {
        let o = 0x800 + (ram - 0x8001_0000) as usize;
        v[o..o + 4].copy_from_slice(&x.to_le_bytes());
    }
    fn put_str(v: &mut [u8], ram: u32, s: &str) {
        let o = 0x800 + (ram - 0x8001_0000) as usize;
        v[o..o + s.len()].copy_from_slice(s.as_bytes());
    }

    #[test]
    fn career_tables_decode_levels_skaters_and_boards() {
        let mut v = vec![0u8; 0x800 + 0x000C_D000];
        v[0..8].copy_from_slice(b"PS-X EXE");
        v[0x10..0x14].copy_from_slice(&0x8009_1F9Cu32.to_le_bytes());
        v[0x18..0x1C].copy_from_slice(&0x8001_0000u32.to_le_bytes());
        v[0x1C..0x20].copy_from_slice(&0x000C_D000u32.to_le_bytes());
        let strs = 0x800C_0000u32;
        for (i, t) in ["Warehouse", "Woodland Hills", "SkWare_T", "boxes", "Skate Park", "Chicago", "skvans_t", "objects", "Tony Hawk", "Deck One"].iter().enumerate() {
            put_str(&mut v, strs + 0x40 * i as u32, t);
        }
        let sp = |i: u32| strs + 0x40 * i;
        let l0 = LEVEL_TABLE_RAM;
        put32(&mut v, l0, sp(0));
        put32(&mut v, l0 + 4, sp(1));
        put32(&mut v, l0 + 0x14, sp(2));
        put32(&mut v, l0 + 0x38, sp(3));
        put32(&mut v, l0 + 0x44, 5000);
        put32(&mut v, l0 + 0x48, 15000);
        let l1 = l0 + 0x78;
        put32(&mut v, l1, sp(4));
        put32(&mut v, l1 + 4, sp(5));
        put32(&mut v, l1 + 0xC, 1);
        put32(&mut v, l1 + 0x14, sp(6));
        put32(&mut v, l1 + 0x18, 15000);
        put32(&mut v, l1 + 0x1C, 10000);
        put32(&mut v, l1 + 0x20, 5000);
        put32(&mut v, l1 + 0x38, sp(7));
        put32(&mut v, l1 + 0x3C, 8);
        // the third record's name pointer is empty: the sentinel ends the table
        put32(&mut v, l0 + 2 * 0x78, strs + 0x500);
        let s0 = SKATER_TABLE_ADDR;
        put32(&mut v, s0 + 0x2C, sp(8));
        put32(&mut v, s0 + 0x0C, 0x1234);
        for k in 0..5u32 {
            put32(&mut v, s0 + 0x18 + 4 * k, 3 + k);
        }
        put32(&mut v, s0 + 0x54 + 4, sp(9));
        let o = 0x800 + (s0 + 0x54 + 8 - 0x8001_0000) as usize;
        v[o] = 7;
        put32(&mut v, s0 + 0x54 + 0x0C + 8, 2);
        let (levels, skaters) = career_tables(&v).unwrap();
        assert_eq!(levels.len(), 2);
        assert_eq!((levels[0].name.as_str(), levels[0].city.as_str(), levels[0].trg.as_str(), levels[0].goal_name.as_str()), ("Warehouse", "Woodland Hills", "SkWare_T", "boxes"));
        assert_eq!((levels[0].is_competition, levels[0].high_score, levels[0].pro_score), (false, 5000, 15000));
        assert_eq!((levels[1].is_competition, levels[1].gold, levels[1].silver, levels[1].bronze, levels[1].tapes_to_unlock), (true, 15000, 10000, 5000, 8));
        assert_eq!(skaters.len(), 11);
        assert_eq!((skaters[0].name.as_str(), skaters[0].style_combo_id, skaters[0].base_stats), ("Tony Hawk", 0x1234, [3, 4, 5, 6, 7]));
        assert_eq!(skaters[0].boards.len(), 8);
        assert_eq!((skaters[0].boards[0].name.as_str(), skaters[0].boards[0].req_tapes, skaters[0].boards[0].stat_bonus[2]), ("Deck One", 7, 2));
        assert!(career_tables(&v[..0x800 + 0x1000]).is_err(), "a truncated executable is an error, not a panic");
    }
}

/// RAM address and size of the gap definition table (props spec section 7): 166 entries of
/// `{ i16 gap_id, i16 score, u32 name_ptr }`, the last one a sentinel with `gap_id == -1`.
pub const GAP_TABLE_RAM: u32 = 0x800A_8258;
pub const GAP_COUNT: usize = 166;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GapDef {
    pub id: i16,
    pub score: i16,
    pub name: String,
}

/// Reads the gap table (without the sentinel) from the boot executable.
pub fn gap_table(exe: &[u8]) -> Result<Vec<GapDef>> {
    let info = parse_header(exe)?;
    let Some(base) = info.ram_to_file(GAP_TABLE_RAM) else { return fmt_err("exe: gap table outside the image") };
    let mut out = Vec::new();
    for i in 0..GAP_COUNT {
        let o = base + i * 8;
        let (Some(id), Some(score), Some(ptr)) = (u16le(exe, o), u16le(exe, o + 2), u32le(exe, o + 4)) else {
            return fmt_err("exe: gap table overruns the file");
        };
        if id as i16 == -1 {
            break;
        }
        let name = info
            .ram_to_file(ptr)
            .and_then(|n| {
                let end = exe.get(n..)?.iter().position(|&c| c == 0)?;
                Some(String::from_utf8_lossy(&exe[n..n + end]).into_owned())
            })
            .unwrap_or_default();
        out.push(GapDef { id: id as i16, score: score as i16, name });
    }
    Ok(out)
}

#[cfg(test)]
mod roster_tests {
    use super::*;

    fn image() -> Vec<u8> {
        let mut v = vec![0u8; 0x800 + 0x000D_0000];
        v[0..8].copy_from_slice(b"PS-X EXE");
        v[0x18..0x1C].copy_from_slice(&0x8001_0000u32.to_le_bytes());
        v[0x1C..0x20].copy_from_slice(&0x000D_0000u32.to_le_bytes());
        v
    }
    fn put_str(v: &mut [u8], addr: u32, s: &str) {
        let f = (addr - 0x8001_0000) as usize + 0x800;
        v[f..f + s.len()].copy_from_slice(s.as_bytes());
    }
    fn put_u32(v: &mut [u8], addr: u32, x: u32) {
        let f = (addr - 0x8001_0000) as usize + 0x800;
        v[f..f + 4].copy_from_slice(&x.to_le_bytes());
    }

    #[test]
    fn thps2_roster_skips_custom_slots_and_stops_at_the_end() {
        let mut v = image();
        let names = ["Alpha Skater", "Beta Skater", "Custom Skater 1", "Gamma Skater"];
        let models = ["alpha2", "beta2", "error", "gamma2"];
        for i in 0..4 {
            let rec = THPS2_SKATER_TABLE_ADDR + (i * THPS2_SKATER_RECORD_SIZE) as u32;
            let (na, ma) = (0x800C_0000 + i as u32 * 0x40, 0x800C_0020 + i as u32 * 0x40);
            put_str(&mut v, na, names[i]);
            put_str(&mut v, ma, models[i]);
            put_u32(&mut v, rec + 0x20, na);
            put_u32(&mut v, rec, ma);
            for k in 0..12 {
                let f = (rec + 0x128 + k - 0x8001_0000) as usize + 0x800;
                v[f] = (i as u8) * 10 + k as u8;
            }
        }
        let r = skater_roster(2, &v).unwrap();
        assert_eq!(r.iter().map(|e| e.name.as_str()).collect::<Vec<_>>(), ["Alpha Skater", "Beta Skater", "Gamma Skater"]);
        assert_eq!(r[1].model, "beta2");
        assert_eq!(r[1].stats, (10..22).collect::<Vec<u8>>());
        assert!(skater_roster(3, &v).unwrap().is_empty());
    }

    #[test]
    fn thps1_roster_reads_model_and_name() {
        let mut v = image();
        put_str(&mut v, 0x800C_0000, "Test Skater");
        put_str(&mut v, 0x800C_0020, "test");
        put_u32(&mut v, SKATER_TABLE_ADDR + 0x2C, 0x800C_0000);
        put_u32(&mut v, SKATER_TABLE_ADDR, 0x800C_0020);
        let r = skater_roster(1, &v).unwrap();
        assert_eq!((r.len(), r[0].name.as_str(), r[0].model.as_str()), (1, "Test Skater", "test"));
    }
}
