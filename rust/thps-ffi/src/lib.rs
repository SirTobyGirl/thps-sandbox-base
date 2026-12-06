//! C ABI for the engine (ADR-003/ADR-013): open a `.thpkg`, build a render-ready scene from decoded
//! PSX levels, and read it back as flat POD arrays with explicit lengths.
//!
//! Rules: every function returns a status code (`THPS_OK` = 0) or a pointer that is null on error;
//! details of the last failure are available from `thps_last_error`. No panic crosses the boundary.
//! Pointers returned by `thps_scene_*` accessors stay valid until `thps_scene_free`.

use std::cell::RefCell;
use std::ffi::{c_char, CStr};
use std::panic::{catch_unwind, AssertUnwindSafe};
use thpkg_core::pack::PackReader;
use thps_extract::level;
use thps_extract::{collision, exe, rec, vab};
use thps_extract::scene::{self, PropPlacement, Scene};
use thps_extract::setup::{self, EmitterKind};
use thps_extract::trgnode;

// Keep the thpkg-core C ABI (header read/write, TOC) linked into this static library.
#[used]
static KEEP_CORE: [unsafe extern "C" fn(*const thpkg_core::ThpkgHeader, *mut u8, usize) -> i32; 1] =
    [thpkg_core::thpkg_header_write];
#[used]
static KEEP_CORE_ABI: extern "C" fn() -> u32 = thpkg_core::thpkg_abi_version;
#[used]
static KEEP_CORE_PARSE: unsafe extern "C" fn(*const u8, usize, *mut thpkg_core::ThpkgHeader) -> i32 =
    thpkg_core::thpkg_header_parse;
#[used]
static KEEP_CORE_TOC: unsafe extern "C" fn(*const u8, usize, *const thpkg_core::ThpkgHeader, u32, *mut thpkg_core::ThpkgTocEntry) -> i32 =
    thpkg_core::thpkg_toc_entry_read;
#[used]
static KEEP_CORE_VAL: unsafe extern "C" fn(*const u8, usize, *const thpkg_core::ThpkgHeader) -> i32 =
    thpkg_core::thpkg_toc_validate;

pub const THPS_FFI_ABI_VERSION: u32 = 16;
pub const THPS_OK: i32 = 0;
pub const THPS_ERR_NULL: i32 = -1;
pub const THPS_ERR_IO: i32 = -20;
pub const THPS_ERR_NOT_FOUND: i32 = -21;
pub const THPS_ERR_DECODE: i32 = -22;
pub const THPS_ERR_UTF8: i32 = -23;
pub const THPS_ERR_PACKAGE: i32 = -24;
pub const THPS_ERR_INDEX: i32 = -25;
pub const THPS_ERR_PANIC: i32 = -99;

pub const THPS_BLEND_OPAQUE: u8 = 255;

thread_local! {
    static LAST_ERROR: RefCell<String> = const { RefCell::new(String::new()) };
}

fn set_err(msg: impl Into<String>) {
    LAST_ERROR.with(|e| *e.borrow_mut() = msg.into());
}

/// Opaque handle owning a whole `.thpkg` in memory.
pub struct ThpsPackage {
    bytes: Vec<u8>,
    game_id: u32,
    asset_count: u32,
    /// `TYPE name\0` for every asset (4-byte type FourCC, then the path), for `thps_package_asset_names`.
    names: Vec<u8>,
    /// `name\tmodel\n` per selectable skater, read from the game's executable (ADR-054).
    roster: Vec<u8>,
    career: Vec<u8>,
    /// THPS 2 trick bindings and scripts as text (`tricks2::to_text`), empty for other games.
    t2_tricks: Vec<u8>,
}

/// Opaque handle owning a built scene and its C-layout arrays.
pub struct ThpsScene {
    owners: Vec<ThpsOwner>,
    vertices: Vec<ThpsVertex>,
    indices: Vec<u32>,
    batches: Vec<ThpsBatch>,
    textures: Vec<scene::SceneTexture>,
    info: ThpsSceneInfo,
    level: LevelData,
    character: Option<CharacterData>,
}

/// Skeleton data of a character scene (`thps_character_load`).
struct CharacterData {
    parents: Vec<u16>,
    models: usize,
    payload: Vec<u8>,
    anim_count: usize,
    /// Last decoded animation (`frames * models * 6` i16), kept alive for the returned pointer.
    decoded: Vec<i16>,
    /// Matrix characters (`0x2A`, ADR-050): per clip `frames * models * 12` i16 (3x3 Q4.12 rotation, Q12.4 translation),
    /// already in character space (no parent chain).
    matrix: Option<Vec<Option<thps_extract::anim::MatrixClip>>>,
}

/// Level data decoded from a `.TRG`; empty for scenes loaded without one.
#[derive(Default)]
struct LevelData {
    info: ThpsLevelInfo,
    rails: Vec<ThpsRail>,
    rail_points: Vec<ThpsVec3>,
    props: Vec<ThpsProp>,
    pickups: Vec<ThpsPickup>,
    glows: Vec<ThpsGlow>,
    emitters: Vec<ThpsEmitter>,
    cam_points: Vec<ThpsCamPoint>,
    /// Collision faces of the placed props, baked to world whole units (PS1 space, +Y down).
    prop_col: Vec<ThpsColFace>,
    /// Model checksums hidden (not drawn, not collidable) by the start-up pulse.
    hidden: Vec<u32>,
    trigger_vis: Vec<ThpsTriggerVis>,
    trigger_kills: Vec<ThpsTriggerKill>,
    gap_polys: Vec<ThpsGapPoly>,
    trigger_spawns: Vec<ThpsTriggerSpawn>,
    goal_targets: Vec<ThpsGoalTarget>,
    goal_objects: Vec<ThpsGoalObject>,
    trigger_props: Vec<ThpsTriggerProp>,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsVertex {
    /// World position, Y-up, one unit = one PS1 model unit.
    pub pos: [f32; 3],
    /// Normalised texture coordinates (texel / size); may exceed 1 for tiling batches.
    pub uv: [f32; 2],
    /// Colour bytes: textured faces 128 = 1.0x, untextured 255 = 1.0.
    pub rgba: [u8; 4],
    /// Owning bone (character meshes: position is bone-local, PS1 space +Y down); 0 for levels.
    pub part: u32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsBatch {
    pub first_index: u32,
    pub index_count: u32,
    /// Texture index, or -1 when untextured.
    pub texture: i32,
    /// 255 = opaque face, 0..=3 = PS1 semi-transparency mode.
    pub blend: u8,
    /// Non-zero when UVs wrap modulo the texture size.
    pub tiling: u8,
    pub reserved: u16,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsTextureView {
    pub width: u32,
    pub height: u32,
    /// RGBA8, row-major, top row first. Alpha 0 = discard, 255 = opaque, 128 = STP set.
    pub rgba: *const u8,
    pub rgba_len: usize,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsSceneInfo {
    pub vertex_count: u32,
    pub index_count: u32,
    pub batch_count: u32,
    pub texture_count: u32,
    pub objects_drawn: u32,
    pub unresolved_faces: u32,
    pub bounds_min: [f32; 3],
    pub bounds_max: [f32; 3],
}

/// Plain 3-vector (rail vertices).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsVec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

/// A level `CameraPoint` node (PS1 space, whole units, +Y down).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsCamPoint {
    pub node: u32,
    pub pos: [i32; 3],
    /// 1 = stationary tripod, 2 = trailing chase.
    pub cam_type: i32,
    /// Trailing preset 0..6.
    pub cam_param: i32,
}

/// Camera rig preset `{y_offset, pitch, dist}` from the executable.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsCamPreset {
    pub y_offset: i32,
    pub pitch: i32,
    pub dist: i32,
}

pub const THPS_EMITTER_SPARK: u32 = 0;
pub const THPS_EMITTER_WATER_LEVEL: u32 = 1;
pub const THPS_EMITTER_TV_MONITOR: u32 = 2;

/// Start-up state of a level resolved from its `.TRG`. Positions are world space, Y-up, in the same
/// units as scene vertices (PS1 `y` negated).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct ThpsLevelInfo {
    /// Non-zero when a restart node was found.
    pub has_start: u32,
    pub start_pos: [f32; 3],
    /// Unit facing vector in the XZ plane after `AdjustStartFacing`.
    pub start_front_xz: [f32; 2],
    /// Facing yaw after `AdjustStartFacing` (4096 = 360 degrees).
    pub start_yaw: u32,
    pub start_node: u32,
    pub fog_near: u32,
    pub fog_far: u32,
    pub fog_shift: i32,
    /// Bit 31 set = fade-to-colour off; else `0x00BBGGRR`.
    pub fade_color: u32,
    /// `0xFFFFFFFF` = no background clear; else `0x00RRGGBB`.
    pub sky_color: u32,
    pub sort_bias_1: i32,
    pub sort_bias_2: i32,
    pub reverb: u32,
    /// `.TRG` props that emitted geometry into the scene.
    pub props_drawn: u32,
    /// Props whose model hash was not found in the prop library (or the library was not given).
    pub props_unresolved: u32,
    /// Props that stay hidden (no model hash set by their script).
    pub props_hidden: u32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsRail {
    pub start_node: u32,
    /// 0 concrete, 1 metal, 2 wood.
    pub surface: u32,
    pub first_point: u32,
    pub point_count: u32,
    /// Linked trick/goal target node, or -1.
    pub trick_target: i32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsProp {
    pub node: u32,
    pub model_hash: u32,
    pub pos: [f32; 3],
    /// Euler angles, 4096 = 360 degrees, applied Y-X-Z in PS1 space.
    pub angles: [i16; 3],
    /// `OpSetBouncy` type (0 normal, 1 sawhorse, 2 cone, 3 trashcan, 4 chair, 5 box).
    pub bouncy: u16,
    /// 1 when a trigger region creates this prop later (it starts hidden and non-solid; ADR-079).
    pub pending: u16,
    /// Model index in the prop library, or -1 when unresolved.
    pub model_index: i32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsPickup {
    pub node: u32,
    pub pickup_type: u32,
    pub pos: [f32; 3],
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsGlow {
    pub node: u32,
    pub pos: [f32; 3],
    pub clip_dist: u16,
    pub inner_radius: u16,
    pub fringe_radius: u16,
    pub wobble_amp: u16,
    pub inner_rgb: [u8; 4],
    pub fringe_rgb: [u8; 4],
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsEmitter {
    pub node: u32,
    /// `THPS_EMITTER_*`.
    pub kind: u32,
    pub pos: [f32; 3],
}

fn guard<T>(default: T, f: impl FnOnce() -> T) -> T {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(v) => v,
        Err(_) => {
            set_err("internal panic");
            default
        }
    }
}

unsafe fn cstr<'a>(p: *const c_char) -> Result<&'a str, i32> {
    if p.is_null() {
        return Err(THPS_ERR_NULL);
    }
    CStr::from_ptr(p).to_str().map_err(|_| THPS_ERR_UTF8)
}

#[no_mangle]
pub extern "C" fn thps_ffi_abi_version() -> u32 {
    THPS_FFI_ABI_VERSION
}

/// Copies the last error message for this thread into `buf` (NUL-terminated, truncated to fit).
/// Returns the full message length (excluding NUL). `buf` may be null to query the length.
///
/// # Safety
/// `buf` must be null or valid for `buf_len` writable bytes.
#[no_mangle]
pub unsafe extern "C" fn thps_last_error(buf: *mut c_char, buf_len: usize) -> usize {
    LAST_ERROR.with(|e| {
        let s = e.borrow();
        if !buf.is_null() && buf_len > 0 {
            let n = s.len().min(buf_len - 1);
            std::ptr::copy_nonoverlapping(s.as_ptr(), buf as *mut u8, n);
            *buf.add(n) = 0;
        }
        s.len()
    })
}

/// Reads and validates a `.thpkg` file (header, TOC ranges/order).
///
/// # Safety
/// `path` must be a valid NUL-terminated string; `out` must be valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_package_open_file(path: *const c_char, out: *mut *mut ThpsPackage) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let path = match cstr(path) {
            Ok(p) => p,
            Err(c) => return c,
        };
        let bytes = match std::fs::read(path) {
            Ok(b) => b,
            Err(e) => {
                set_err(format!("{path}: {e}"));
                return THPS_ERR_IO;
            }
        };
        let (game_id, asset_count, names) = match PackReader::open(&bytes) {
            Ok(r) => {
                let mut names = Vec::new();
                for n in r.names() {
                    if let Ok(Some((e, _))) = r.get(&n) {
                        names.extend_from_slice(&e.asset_type.to_le_bytes());
                        names.extend_from_slice(n.as_bytes());
                        names.push(0);
                    }
                }
                (r.header.game_id, r.len(), names)
            }
            Err(c) => {
                set_err(format!("{path}: invalid package (code {c})"));
                return THPS_ERR_PACKAGE;
            }
        };
        let roster = build_roster(&bytes, game_id);
        let career = build_career(&bytes, game_id);
        let t2_tricks = build_t2_tricks(&bytes, game_id);
        *out = Box::into_raw(Box::new(ThpsPackage { bytes, game_id, asset_count, names, roster, career, t2_tricks }));
        THPS_OK
    })
}

/// # Safety
/// `pkg` must be null or a pointer returned by `thps_package_open_file`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_package_free(pkg: *mut ThpsPackage) {
    if !pkg.is_null() {
        drop(Box::from_raw(pkg));
    }
}

/// # Safety
/// `pkg` must be a valid package pointer or null.
#[no_mangle]
pub unsafe extern "C" fn thps_package_game_id(pkg: *const ThpsPackage) -> u32 {
    pkg.as_ref().map_or(0, |p| p.game_id)
}

/// # Safety
/// `pkg` must be a valid package pointer or null.
#[no_mangle]
pub unsafe extern "C" fn thps_package_asset_count(pkg: *const ThpsPackage) -> u32 {
    pkg.as_ref().map_or(0, |p| p.asset_count)
}

/// Every asset as `TYPE name\0` (a 4-byte type FourCC followed by the path, NUL-terminated), packed
/// back to back. Writes the total byte length to `out_len`; null package gives null and 0. The buffer
/// lives as long as the package.
///
/// # Safety
/// `pkg` must be a valid package pointer or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_package_asset_names(pkg: *const ThpsPackage, out_len: *mut usize) -> *const u8 {
    match pkg.as_ref() {
        Some(p) => slice_out(&p.names, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// THPS 2's `tricks.bin` as text lines (ADR-066); empty for any other game or when it does not parse.
fn build_t2_tricks(bytes: &[u8], game_id: u32) -> Vec<u8> {
    if game_id != 2 {
        return Vec::new();
    }
    let Ok(reader) = PackReader::open(bytes) else { return Vec::new() };
    let Ok(Some((_, data))) = reader.get("tricks.bin") else { return Vec::new() };
    let mut text = thps_extract::tricks2::parse(data).map(|t| thps_extract::tricks2::to_text(&t)).unwrap_or_default();
    // `F`: the frame count of every clip of the skater animation bank (the specials' clips are THPS 2 ids).
    if let Ok(Some((_, anim))) = reader.get("sk2anim.psx") {
        if let Ok(counts) = exe::anim_frame_counts(anim) {
            let v: Vec<String> = counts.iter().map(|c| c.to_string()).collect();
            text.push_str(&format!("F\t{}\n", v.join(",")));
        }
    }
    text.into_bytes()
}

/// The skater list of a package as `name\tmodel\tstat,stat,...\n` lines (the stats are empty for THPS 1); empty when the game has no known table or the executable
/// is not in the package.
fn build_roster(bytes: &[u8], game_id: u32) -> Vec<u8> {
    let exe_name = match game_id {
        1 => "disc/slus_008.60",
        2 => "disc/slus_010.66",
        4 => "disc/slus_014.85",
        _ => return Vec::new(),
    };
    let Ok(reader) = PackReader::open(bytes) else { return Vec::new() };
    let Ok(Some((_, exe_bytes))) = reader.get(exe_name) else { return Vec::new() };
    let Ok(list) = exe::skater_roster(game_id, exe_bytes) else { return Vec::new() };
    let mut out = Vec::new();
    for e in list {
        out.extend_from_slice(e.name.as_bytes());
        out.push(b'\t');
        out.extend_from_slice(e.model.as_bytes());
        out.push(b'\t');
        let stats: Vec<String> = e.stats.iter().map(|b| b.to_string()).collect();
        out.extend_from_slice(stats.join(",").as_bytes());
        out.push(b'\n');
    }
    out
}

/// The career tables of THPS 1 as text lines (empty for other games): `L<TAB>index<TAB>name<TAB>city<TAB>is_competition<TAB>trg<TAB>gold<TAB>silver<TAB>bronze<TAB>goal_name<TAB>tapes<TAB>medals<TAB>high<TAB>pro`,
/// `S<TAB>index<TAB>name<TAB>style_combo<TAB>stat,..x5`, `B<TAB>skater<TAB>deck<TAB>name<TAB>req_tapes<TAB>bonus,..x5`.
fn build_career(bytes: &[u8], game_id: u32) -> Vec<u8> {
    if game_id != 1 {
        return Vec::new();
    }
    let Ok(reader) = PackReader::open(bytes) else { return Vec::new() };
    let Ok(Some((_, exe_bytes))) = reader.get("disc/slus_008.60") else { return Vec::new() };
    let Ok((levels, skaters)) = exe::career_tables(exe_bytes) else { return Vec::new() };
    let join = |a: &[i32]| a.iter().map(|v| v.to_string()).collect::<Vec<_>>().join(",");
    let mut out = String::new();
    for (i, l) in levels.iter().enumerate() {
        out.push_str(&format!(
            "L\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n",
            i, l.name, l.city, l.is_competition as u8, l.trg, l.gold, l.silver, l.bronze, l.goal_name, l.tapes_to_unlock, l.medals_to_unlock, l.high_score, l.pro_score
        ));
    }
    for (i, s) in skaters.iter().enumerate() {
        out.push_str(&format!("S\t{}\t{}\t{}\t{}\n", i, s.name, s.style_combo_id, join(&s.base_stats)));
        for (d, b) in s.boards.iter().enumerate() {
            out.push_str(&format!("B\t{}\t{}\t{}\t{}\t{}\n", i, d, b.name, b.req_tapes, join(&b.stat_bonus)));
        }
    }
    out.into_bytes()
}

/// The skaters a game offers, one `name<TAB>model<LF>` line each, read from its own executable. Writes the byte
/// length to `out_len`; an empty list (unknown game, no executable) gives length 0. The buffer lives as long as
/// the package.
///
/// # Safety
/// `pkg` must be a valid package pointer or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_package_skater_roster(pkg: *const ThpsPackage, out_len: *mut usize) -> *const u8 {
    match pkg.as_ref() {
        Some(p) => slice_out(&p.roster, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// THPS 1's career tables (levels, skaters, boards) as text lines, see `build_career`. Empty for other games or when the executable is missing.
///
/// # Safety
/// `pkg` must be a valid package pointer or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_package_career_tables(pkg: *const ThpsPackage, out_len: *mut usize) -> *const u8 {
    match pkg.as_ref() {
        Some(p) => slice_out(&p.career, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// THPS 2's trick data as text lines: `B<TAB>skater<TAB>cond,...<TAB>flags<TAB>score<TAB>name` per skater binding and
/// `S<TAB>score<TAB>name` per script (`-` for an unknown score). Empty for other games. The buffer lives as long as the package.
///
/// # Safety
/// `pkg` must be a valid package pointer or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_package_t2_tricks(pkg: *const ThpsPackage, out_len: *mut usize) -> *const u8 {
    match pkg.as_ref() {
        Some(p) => slice_out(&p.t2_tricks, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

unsafe fn path_list<'a>(list: *const *const c_char, n: usize) -> Result<Vec<&'a str>, i32> {
    if n == 0 {
        return Ok(Vec::new());
    }
    if list.is_null() {
        return Err(THPS_ERR_NULL);
    }
    (0..n).map(|i| cstr(*list.add(i))).collect()
}

/// The converted PS2-era level (`P2LV`, ADR-098) named by `name`, when that is what the asset is: `None` for any other asset (a `.PSX`).
fn p2_level(pkg: &ThpsPackage, name: &str) -> Option<Result<thps_extract::p2lv::P2Level, i32>> {
    let reader = PackReader::open(&pkg.bytes).ok()?;
    let Ok(Some((_, data))) = reader.get(name) else { return None };
    if !thps_extract::p2lv::P2Level::is_p2lv(data) {
        return None;
    }
    Some(thps_extract::p2lv::P2Level::decode(data).map_err(|e| {
        set_err(format!("{name}: {e}"));
        THPS_ERR_DECODE
    }))
}

fn load_levels(pkg: &ThpsPackage, paths: &[&str]) -> Result<Vec<level::Level>, i32> {
    let reader = PackReader::open(&pkg.bytes).map_err(|_| THPS_ERR_PACKAGE)?;
    paths
        .iter()
        .map(|p| {
            let (_, data) = match reader.get(p) {
                Ok(Some(v)) => v,
                Ok(None) => {
                    set_err(format!("asset not found: {p}"));
                    return Err(THPS_ERR_NOT_FOUND);
                }
                Err(c) => {
                    set_err(format!("{p}: payload check failed (code {c})"));
                    return Err(THPS_ERR_PACKAGE);
                }
            };
            level::decode(data).map_err(|e| {
                set_err(format!("{p}: {e}"));
                THPS_ERR_DECODE
            })
        })
        .collect()
}

/// Decodes the listed `.PSX` assets and builds a render-ready scene. Objects of `geometry` levels
/// are drawn; textures and palettes are pooled from `geometry` and `library` levels.
///
/// # Safety
/// `pkg` must be a valid package; `geometry`/`library` must point to `n_*` valid C strings (or be
/// null when the count is 0); `out` must be valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_load(
    pkg: *const ThpsPackage,
    geometry: *const *const c_char,
    n_geometry: usize,
    library: *const *const c_char,
    n_library: usize,
    out: *mut *mut ThpsScene,
) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let (g, l) = match (path_list(geometry, n_geometry), path_list(library, n_library)) {
            (Ok(g), Ok(l)) => (g, l),
            (Err(c), _) | (_, Err(c)) => return c,
        };
        if let [one] = g.as_slice() {  // a converted PS2-era level: its own scene and start, no `.TRG`
            if let Some(r) = p2_level(pkg, one) {
                let lvl = match r {
                    Ok(v) => v,
                    Err(c) => return c,
                };
                let mut data = LevelData::default();
                if let Some((p, f)) = lvl.start {
                    data.info.has_start = 1;
                    data.info.start_pos = p;
                    data.info.start_front_xz = f;
                    data.info.start_yaw = (((f[0].atan2(f[1]) / std::f32::consts::TAU * 4096.0).round() as i32) & 0xFFF) as u32;
                }
                for r in &lvl.rails {
                    if r.points.len() < 2 {
                        continue;
                    }
                    data.rails.push(ThpsRail { start_node: data.rail_points.len() as u32, surface: r.surface as u32, first_point: data.rail_points.len() as u32, point_count: r.points.len() as u32, trick_target: -1 });
                    data.rail_points.extend(r.points.iter().map(|p| ThpsVec3 { x: p[0], y: p[1], z: p[2] }));
                }
                *out = Box::into_raw(Box::new(make_scene(lvl.to_scene(), data)));
                return THPS_OK;
            }
        }
        let geo = match load_levels(pkg, &g) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let lib = match load_levels(pkg, &l) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let geo_refs: Vec<&level::Level> = geo.iter().collect();
        let lib_refs: Vec<&level::Level> = lib.iter().collect();
        let s: Scene = scene::build_scene(&geo_refs, &lib_refs);
        *out = Box::into_raw(Box::new(make_scene(s, LevelData::default())));
        THPS_OK
    })
}

/// Builds a character scene (rest mesh in bone-local space plus skeleton and animations) from a
/// `.PSX` with a `0x2C` animation packet, e.g. `hawk.psx` or `spidey.psx`.
///
/// # Safety
/// `pkg` must be a live package handle, `name` a NUL-terminated string and `out` writable.
#[no_mangle]
pub unsafe extern "C" fn thps_character_load(pkg: *const ThpsPackage, name: *const c_char, out: *mut *mut ThpsScene) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let names = match path_list(&name, 1) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let reader = match PackReader::open(&pkg.bytes) {
            Ok(r) => r,
            Err(_) => return THPS_ERR_PACKAGE,
        };
        let data = match reader.get(names[0]) {
            Ok(Some((_, d))) => d,
            Ok(None) => {
                set_err(format!("asset not found: {}", names[0]));
                return THPS_ERR_NOT_FOUND;
            }
            Err(_) => return THPS_ERR_PACKAGE,
        };
        let lvl = match level::decode(data) {
            Ok(l) => l,
            Err(e) => {
                set_err(format!("{}: {e}", names[0]));
                return THPS_ERR_DECODE;
            }
        };
        let (models, payload, parents) = match thps_extract::anim::character_packet(data) {
            Ok(v) => v,
            Err(e) => {
                // Enemies rig by object and are posed procedurally (ADR-048).
                return match thps_extract::anim::matrix_character(data, &lvl) {
                    Ok(q) => {
                        let anim_count = q.clips.len();
                        let mut sc = make_scene(scene::build_object_character(&lvl), LevelData::default());
                        sc.character = Some(CharacterData { models: q.parts, parents: q.parents, payload: Vec::new(), anim_count, decoded: Vec::new(), matrix: Some(q.clips) });
                        *out = Box::into_raw(Box::new(sc));
                        THPS_OK
                    }
                    Err(_) => {
                        set_err(format!("{}: {e}", names[0]));
                        THPS_ERR_DECODE
                    }
                };
            }
        };
        let anim_count = payload.get(0..4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize).unwrap_or(0);
        let mut sc = make_scene(scene::build_character(&lvl), LevelData::default());
        sc.character = Some(CharacterData { parents, models, payload: payload.to_vec(), anim_count, decoded: Vec::new(), matrix: None });
        *out = Box::into_raw(Box::new(sc));
        THPS_OK
    })
}

/// 12 for matrix characters (`0x2A`: 3x3 Q4.12 rotation + Q12.4 translation per bone, already in character space), else 6.
///
/// # Safety
/// `scene` must be a live scene handle or null.
#[no_mangle]
pub unsafe extern "C" fn thps_character_stride(scene: *const ThpsScene) -> u32 {
    match scene.as_ref().and_then(|s| s.character.as_ref()) {
        Some(c) if c.matrix.is_some() => 12,
        _ => 6,
    }
}

/// Bone count and animation count of a character scene (0, 0 otherwise).
///
/// # Safety
/// `scene` must be a live scene handle; the out pointers must be writable or null.
#[no_mangle]
pub unsafe extern "C" fn thps_character_counts(scene: *const ThpsScene, out_bones: *mut u32, out_anims: *mut u32) {
    let (b, a) = scene.as_ref().and_then(|s| s.character.as_ref()).map(|c| (c.models as u32, c.anim_count as u32)).unwrap_or((0, 0));
    if let Some(o) = out_bones.as_mut() {
        *o = b;
    }
    if let Some(o) = out_anims.as_mut() {
        *o = a;
    }
}

/// Parent bone index per bone (`parent[root] == root`).
///
/// # Safety
/// `scene` must be a live scene handle and `out_len` writable.
#[no_mangle]
pub unsafe extern "C" fn thps_character_parents(scene: *const ThpsScene, out_len: *mut usize) -> *const u16 {
    match scene.as_ref().and_then(|s| s.character.as_ref()) {
        Some(c) => slice_out(&c.parents, out_len),
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// Decodes animation `anim` into `frames * bones * 6` i16 (rot xyz in 4096 = 360 degrees, pivot xyz
/// in Q12.4). The pointer stays valid until the next call on this scene. Null on error.
///
/// # Safety
/// `scene` must be a live scene handle; `out_frames` writable.
#[no_mangle]
pub unsafe extern "C" fn thps_character_anim(scene: *mut ThpsScene, anim: u32, out_frames: *mut u32) -> *const i16 {
    let Some(c) = scene.as_mut().and_then(|s| s.character.as_mut()) else { return std::ptr::null() };
    if let Some(q) = &c.matrix {
        return match q.get(anim as usize).and_then(|a| a.as_ref()) {
            Some(a) => {
                c.decoded = a.data.clone();
                if let Some(o) = out_frames.as_mut() {
                    *o = a.frames as u32;
                }
                c.decoded.as_ptr()
            }
            None => {
                set_err("animation not decoded (compressed kind)");
                std::ptr::null()
            }
        };
    }
    match thps_extract::anim::decode_animation(&c.payload, anim as usize, c.models) {
        Ok(a) => {
            c.decoded = a.frames.iter().flatten().flatten().copied().collect();
            if let Some(o) = out_frames.as_mut() {
                *o = a.frames.len() as u32;
            }
            c.decoded.as_ptr()
        }
        Err(e) => {
            set_err(e.to_string());
            std::ptr::null()
        }
    }
}

fn make_scene(s: Scene, level: LevelData) -> ThpsScene {
    let info = ThpsSceneInfo {
        vertex_count: s.vertices.len() as u32,
        index_count: s.indices.len() as u32,
        batch_count: s.batches.len() as u32,
        texture_count: s.textures.len() as u32,
        objects_drawn: s.objects_drawn,
        unresolved_faces: s.unresolved_faces,
        bounds_min: s.bounds_min,
        bounds_max: s.bounds_max,
    };
    let vertices = s.vertices.iter().map(|v| ThpsVertex { pos: v.pos, uv: v.uv, rgba: v.rgba, part: v.part as u32 }).collect();
    let owners = s.owners.iter().map(|&(kind, key)| ThpsOwner { kind, key }).collect();
    let batches = s
        .batches
        .iter()
        .map(|b| ThpsBatch {
            first_index: b.first_index,
            index_count: b.index_count,
            texture: b.texture,
            blend: b.blend,
            tiling: b.tiling as u8,
            reserved: 0,
        })
        .collect();
    ThpsScene { owners, vertices, indices: s.indices, batches, textures: s.textures, info, level, character: None }
}

/// Y-up world position from PS1 integer units.
fn world(p: [i32; 3]) -> [f32; 3] {
    [p[0] as f32, -(p[1] as f32), p[2] as f32]
}

fn level_data(setup: &setup::LevelSetup, props_drawn: u32, resolved: &[Option<usize>]) -> LevelData {
    let mut d = LevelData::default();
    let env = &setup.env;
    d.info = ThpsLevelInfo {
        fog_near: env.fog_near as u32,
        fog_far: env.fog_far(),
        fog_shift: env.fog_shift as i32,
        fade_color: env.fade_color,
        sky_color: env.sky_color,
        sort_bias_1: env.sort_bias_1 as i32,
        sort_bias_2: env.sort_bias_2 as i32,
        reverb: env.reverb as u32,
        props_drawn,
        props_unresolved: resolved.iter().filter(|r| r.is_none()).count() as u32,
        props_hidden: setup.hidden_props,
        ..Default::default()
    };
    if let Some(st) = &setup.start {
        d.info.has_start = 1;
        d.info.start_pos = world(st.pos);
        d.info.start_front_xz = st.front_xz;
        d.info.start_yaw = st.facing_yaw as u32;
        d.info.start_node = st.node;
    }
    for r in &setup.rails {
        d.rails.push(ThpsRail {
            start_node: r.start_node,
            surface: r.surface as u32,
            first_point: d.rail_points.len() as u32,
            point_count: r.points.len() as u32,
            trick_target: r.trick_target.map_or(-1, |t| t as i32),
        });
        d.rail_points.extend(r.points.iter().map(|&p| {
            let w = world(p);
            ThpsVec3 { x: w[0], y: w[1], z: w[2] }
        }));
    }
    for (p, m) in setup.props.iter().zip(resolved) {
        d.props.push(ThpsProp {
            node: p.node,
            model_hash: p.model_hash,
            pos: world(p.pos),
            angles: p.angles,
            bouncy: p.bouncy,
            pending: p.pending as u16,
            model_index: m.map_or(-1, |i| i as i32),
        });
    }
    for p in &setup.pickups {
        d.pickups.push(ThpsPickup { node: p.node, pickup_type: p.pickup_type as u32, pos: world(p.pos) });
    }
    for g in &setup.glows {
        let c = |v: [u8; 3]| [v[0], v[1], v[2], 255];
        d.glows.push(ThpsGlow {
            node: g.node,
            pos: world(g.pos),
            clip_dist: g.params.clip_dist,
            inner_radius: g.params.inner_radius,
            fringe_radius: g.params.fringe_radius,
            wobble_amp: g.params.wobble_amp,
            inner_rgb: c(g.params.inner_rgb),
            fringe_rgb: c(g.params.fringe_rgb),
        });
    }
    for c in &setup.camera_points {
        d.cam_points.push(ThpsCamPoint { node: c.node, pos: c.pos, cam_type: c.cam_type as i32, cam_param: c.cam_param as i32 });
    }
    for e in &setup.emitters {
        let kind = match e.kind {
            EmitterKind::Spark => THPS_EMITTER_SPARK,
            EmitterKind::WaterLevel => THPS_EMITTER_WATER_LEVEL,
            EmitterKind::TvMonitor => THPS_EMITTER_TV_MONITOR,
        };
        d.emitters.push(ThpsEmitter { node: e.node, kind, pos: world(e.pos) });
    }
    d
}

/// Like `thps_scene_load`, but also decodes the `.TRG` asset `trg` and places its start-up props
/// (models looked up by hash in the library level named by the level's `CmdSetPropFile`), then
/// exposes the rails, pickups, lights, emitters, spawn and environment through `thps_level_*`.
/// `restart` (may be null) overrides the restart node picked by the level's own start-up list.
///
/// # Safety
/// As `thps_scene_load`; `trg` must be a valid C string; `restart` null or a valid C string.
#[no_mangle]
pub unsafe extern "C" fn thps_level_load(
    pkg: *const ThpsPackage,
    trg: *const c_char,
    restart: *const c_char,
    geometry: *const *const c_char,
    n_geometry: usize,
    library: *const *const c_char,
    n_library: usize,
    out: *mut *mut ThpsScene,
) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let trg_name = match cstr(trg) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let restart = if restart.is_null() {
            None
        } else {
            match cstr(restart) {
                Ok(v) => Some(v),
                Err(c) => return c,
            }
        };
        let (g, l) = match (path_list(geometry, n_geometry), path_list(library, n_library)) {
            (Ok(g), Ok(l)) => (g, l),
            (Err(c), _) | (_, Err(c)) => return c,
        };
        let trg_file = {
            let Ok(reader) = PackReader::open(&pkg.bytes) else { return THPS_ERR_PACKAGE };
            match reader.get(trg_name) {
                Ok(Some((_, data))) => match trgnode::decode(data) {
                    Ok(f) => f,
                    Err(e) => {
                        set_err(format!("{trg_name}: {e}"));
                        return THPS_ERR_DECODE;
                    }
                },
                Ok(None) => {
                    set_err(format!("asset not found: {trg_name}"));
                    return THPS_ERR_NOT_FOUND;
                }
                Err(c) => {
                    set_err(format!("{trg_name}: payload check failed (code {c})"));
                    return THPS_ERR_PACKAGE;
                }
            }
        };
        let geo = match load_levels(pkg, &g) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let lib = match load_levels(pkg, &l) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let setup = setup::build_setup(&trg_file, restart);

        // The prop library is the library level named by CmdSetPropFile.
        let prop_lib = setup.prop_file.as_deref().and_then(|name| {
            let want = format!("{}.psx", name.to_ascii_lowercase());
            l.iter().position(|p| p.to_ascii_lowercase() == want)
        });
        let resolved: Vec<Option<usize>> = setup
            .props
            .iter()
            .map(|p| prop_lib.and_then(|i| lib[i].model_checksums.iter().position(|&c| c == p.model_hash)))
            .collect();
        let placements: Vec<PropPlacement> = setup
            .props
            .iter()
            .zip(&resolved)
            .filter_map(|(p, m)| {
                Some(PropPlacement { node: p.node, library_index: prop_lib?, model_index: (*m)?, pos: p.pos, angles: p.angles })
            })
            .collect();

        let geo_refs: Vec<&level::Level> = geo.iter().collect();
        let lib_refs: Vec<&level::Level> = lib.iter().collect();
        let s: Scene = scene::build_scene_hidden(&geo_refs, &lib_refs, &placements, &[]); // objects hidden at start are still drawn: visibility changes at run time are not rendered yet (ADR-034)
        let mut data = level_data(&setup, s.props_drawn, &resolved);
        data.hidden = setup.hidden_models.clone();
        data.trigger_kills = setup
            .trigger_kills
            .iter()
            .map(|k| ThpsTriggerKill { trigger_hash: k.trigger_hash, target_hash: k.target_hash, target_node: k.target_node })
            .collect();
        data.trigger_props = setup.trigger_props.iter().map(|t| ThpsTriggerProp { trigger_hash: t.trigger_hash, node: t.node }).collect();
        data.trigger_spawns = setup
            .trigger_spawns
            .iter()
            .map(|t| ThpsTriggerSpawn { trigger_hash: t.trigger_hash, node: t.node, pickup_type: t.pickup_type as u32, pos: world(t.pos) })
            .collect();
        data.goal_targets = setup.goal_targets.iter().map(|t| ThpsGoalTarget { node: t.node, pos: world(t.pos) }).collect();
        data.goal_objects = setup.goal_objects.iter().map(|&h| ThpsGoalObject { hash: h }).collect();
        data.gap_polys = setup.gap_polys.iter().map(|g| ThpsGapPoly { trigger_hash: g.trigger_hash, target_hash: g.target_hash, gap_id: g.gap_id as u32 }).collect();
        data.trigger_vis = setup.trigger_vis.iter().map(|t| ThpsTriggerVis { trigger_hash: t.trigger_hash, vis: t.vis as u32, target_hash: t.target_hash }).collect();
        for pl in &placements {
            if let Some(model) = lib.get(pl.library_index).and_then(|l| l.models.get(pl.model_index)) {
                // Bouncy props are never solid for the skater (the sweep flags them non-collidable): their faces
                // carry the tag `0xFFFF0000 | node` so the engine can hide them from collision (ADR-045).
                let bouncy = setup.props.iter().any(|p| p.node == pl.node && p.bouncy != 0);
                let pending = setup.props.iter().any(|p| p.node == pl.node && p.pending);
                let tag = if bouncy || pending { 0xFFFF_0000 | pl.node } else { 0 };
                data.prop_col.extend(collision::bake_prop(model, pl.pos, pl.angles).iter().map(|f| ThpsColFace {
                    tag,
                    v: f.v,
                    normal: f.normal,
                    flags: f.flags,
                    flags2: f.flags2,
                    triangle: f.triangle as u16,
                }));
            }
        }
        *out = Box::into_raw(Box::new(make_scene(s, data)));
        THPS_OK
    })
}

/// Model checksums hidden by the start-up pulse (pass them to `thps_collision_load_ex`).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_hidden_models(scene: *const ThpsScene, out_len: *mut usize) -> *const u32 {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.hidden, out_len),
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// Level camera points (every `CameraPoint` node, in node order).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_cam_points(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsCamPoint {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.cam_points, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// # Safety
/// `scene` must be valid; `out` must be valid for one `ThpsLevelInfo`.
#[no_mangle]
pub unsafe extern "C" fn thps_level_info(scene: *const ThpsScene, out: *mut ThpsLevelInfo) -> i32 {
    match (scene.as_ref(), out.is_null()) {
        (Some(s), false) => {
            *out = s.level.info;
            THPS_OK
        }
        _ => THPS_ERR_NULL,
    }
}

/// Grind rails; each indexes a run of `thps_level_rail_points`. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_rails(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsRail {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.rails, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// All rail vertices of all rails, Y-up world positions. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_rail_points(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsVec3 {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.rail_points, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Visible `PlatformProp` instances present at the start of play. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_props(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsProp {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.props, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Collision faces of the `.TRG`-placed props (boxes, sawhorses), world whole units, PS1 space (+Y down).
/// Append them to the world mesh from `thps_collision_faces`. Writes the count to `out_len`.
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_prop_collision(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsColFace {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.prop_col, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Pickups present at the start of play. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_pickups(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsPickup {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.pickups, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Glow lights present at the start of play. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_glows(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsGlow {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.glows, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Script-agent effect anchors (sparks, water level, TV). Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_emitters(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsEmitter {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.emitters, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// # Safety
/// `scene` must be null or a pointer returned by `thps_scene_load`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_free(scene: *mut ThpsScene) {
    if !scene.is_null() {
        drop(Box::from_raw(scene));
    }
}

/// # Safety
/// `scene` must be valid; `out` must be valid for one `ThpsSceneInfo`.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_info(scene: *const ThpsScene, out: *mut ThpsSceneInfo) -> i32 {
    match (scene.as_ref(), out.is_null()) {
        (Some(s), false) => {
            *out = s.info;
            THPS_OK
        }
        _ => THPS_ERR_NULL,
    }
}

unsafe fn slice_out<T>(v: &[T], out_len: *mut usize) -> *const T {
    if !out_len.is_null() {
        *out_len = v.len();
    }
    v.as_ptr()
}

/// Returns the vertex array and writes its element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_vertices(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsVertex {
    match scene.as_ref() {
        Some(s) => slice_out(&s.vertices, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_indices(scene: *const ThpsScene, out_len: *mut usize) -> *const u32 {
    match scene.as_ref() {
        Some(s) => slice_out(&s.indices, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_batches(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsBatch {
    match scene.as_ref() {
        Some(s) => slice_out(&s.batches, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Fills `out` with a view of texture `index` (pixels owned by the scene).
///
/// # Safety
/// `scene` must be valid; `out` must be valid for one `ThpsTextureView`.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_texture(scene: *const ThpsScene, index: u32, out: *mut ThpsTextureView) -> i32 {
    let (Some(s), false) = (scene.as_ref(), out.is_null()) else { return THPS_ERR_NULL };
    match s.textures.get(index as usize) {
        Some(t) => {
            *out = ThpsTextureView { width: t.width, height: t.height, rgba: t.rgba.as_ptr(), rgba_len: t.rgba.len() };
            THPS_OK
        }
        None => THPS_ERR_INDEX,
    }
}


// ---------------------------------------------------------------------------------------------
// Milestone 2B: physics tables and collision mesh

/// Opaque handle owning the tuning tables read from the user's executable and skater animation.
pub struct ThpsPhys {
    sqrt_lut: Vec<u16>,
    sincos_lut: Vec<i16>,
    truck_turn: [i32; 3],
    skaters: Vec<ThpsSkaterStat>,
    anim_frames: Vec<u8>,
    cam_presets: Vec<ThpsCamPreset>,
    cam_point_flags: Vec<i32>,
    tricks: Vec<ThpsTrick>,
    style_alt: Vec<ThpsTrick>,
    grind_scores: Vec<u16>,
    grind_names: Vec<[u8; 32]>,
    gaps: Vec<ThpsGapDef>,
}

/// One entry of the gap definition table (`gap_id` -> score and name).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsGapDef {
    pub id: i16,
    pub score: i16,
    pub name: [u8; 32],
}

/// Opaque handle owning a collision mesh.
pub struct ThpsCollision {
    faces: Vec<ThpsColFace>,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsSkaterStat {
    /// Ollie, Speed, Air, Balance, unused.
    pub base_stats: [i32; 5],
    /// Special-combo family id (adds to the special lookup key).
    pub combo_id: i32,
    pub regular_stance: u32,
    pub deck_req_tapes: [u32; 8],
    pub deck_stats: [[i32; 5]; 8],
}

/// One trick-table entry (see the trick spec, section 5.2). `anim_id` 78 marks an unused slot.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsTrick {
    pub flags: i32,
    pub anim_id: i32,
    pub anim_speed: i32,
    pub hold_frame: i32,
    pub safe_end_window: i32,
    pub bail_min_frame: i32,
    pub base_score: i32,
    pub flip_count: i32,
    pub flip_speed: i32,
    pub auto_tap_spin: i32,
    /// NUL-terminated display name.
    pub name: [u8; 32],
}

/// The 67 trick-table entries (the last one is the `flags == -1` terminator).
///
/// # Safety
/// `p` null or live; `out_len` writable or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_tricks(p: *const ThpsPhys, out_len: *mut usize) -> *const ThpsTrick {
    match p.as_ref() {
        Some(p) => slice_out(&p.tricks, out_len),
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// The six per-style replacements for tricks 6, 9 and 10.
///
/// # Safety
/// As `thps_phys_tricks`.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_style_alt(p: *const ThpsPhys, out_len: *mut usize) -> *const ThpsTrick {
    match p.as_ref() {
        Some(p) => slice_out(&p.style_alt, out_len),
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// Grind display names, 32 bytes each (NUL padded), one per grind direction (11 entries).
///
/// # Safety
/// As `thps_phys_tricks`.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_grind_names(p: *const ThpsPhys, out_len: *mut usize) -> *const u8 {
    match p.as_ref() {
        Some(p) => {
            if let Some(o) = out_len.as_mut() {
                *o = p.grind_names.len();
            }
            p.grind_names.as_ptr() as *const u8
        }
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// Grind base scores per grind direction (10 values).
///
/// # Safety
/// As `thps_phys_tricks`.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_grind_scores(p: *const ThpsPhys, out_len: *mut usize) -> *const u16 {
    match p.as_ref() {
        Some(p) => slice_out(&p.grind_scores, out_len),
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// A trigger region's visibility command: crossing the region with model checksum `trigger_hash` shows
/// (`vis` = 1) or hides (0) the static object with checksum `target_hash`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsTriggerVis {
    pub trigger_hash: u32,
    pub vis: u32,
    pub target_hash: u32,
}

/// Visibility commands of all trigger regions.
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_trigger_vis(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsTriggerVis {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.trigger_vis, out_len),
        None => {
            if let Some(o) = out_len.as_mut() {
                *o = 0;
            }
            std::ptr::null()
        }
    }
}

/// World whole-unit collision face (PS1 space, +Y down).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsColFace {
    /// Checksum of the owning model (0 for props).
    pub tag: u32,
    /// Triangle: `v[0..3]`; quad winds `(v0, v1, v3, v2)`.
    pub v: [[i32; 3]; 4],
    pub normal: [i16; 3],
    pub flags: u16,
    pub flags2: u16,
    /// Non-zero for a triangle.
    pub triangle: u16,
}

/// A copy of one asset's bytes (see `thps_package_asset_copy`).
pub struct ThpsBlob {
    data: Vec<u8>,
}

/// Copies the payload of the asset `name` (case-insensitive) out of the package; free it with `thps_blob_free`.
///
/// # Safety
/// `pkg` valid; `name` a valid C string; `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_package_asset_copy(pkg: *const ThpsPackage, name: *const c_char, out: *mut *mut ThpsBlob) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let name = match cstr(name) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let Ok(reader) = PackReader::open(&pkg.bytes) else { return THPS_ERR_PACKAGE };
        match reader.get(name) {
            Ok(Some((_, d))) => {
                *out = Box::into_raw(Box::new(ThpsBlob { data: d.to_vec() }));
                THPS_OK
            }
            Ok(None) => {
                set_err(format!("asset not found: {name}"));
                THPS_ERR_NOT_FOUND
            }
            Err(c) => {
                set_err(format!("{name}: payload check failed (code {c})"));
                THPS_ERR_PACKAGE
            }
        }
    })
}

/// The bytes of a blob and their count.
///
/// # Safety
/// `b` from `thps_package_asset_copy`; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_blob_data(b: *const ThpsBlob, out_len: *mut usize) -> *const u8 {
    let Some(b) = b.as_ref() else { return std::ptr::null() };
    if !out_len.is_null() {
        *out_len = b.data.len();
    }
    b.data.as_ptr()
}

/// Frees a blob.
///
/// # Safety
/// `b` null or from `thps_package_asset_copy`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_blob_free(b: *mut ThpsBlob) {
    if !b.is_null() {
        drop(Box::from_raw(b));
    }
}

/// Decoded stream audio (an `STRX` asset's CD-XA ADPCM sectors as 16-bit PCM), see `thps_stream_audio_decode`.
pub struct ThpsStreamAudio {
    rate: u32,
    channels: u32,
    pcm: Vec<i16>,
}

/// Decodes the audio of the raw CD stream asset `name` (e.g. `disc/dk.str`, a package built with `--with-streams`): the channel with the
/// most audio sectors, 4-bit CD-XA ADPCM, to interleaved 16-bit PCM. The package is untouched, so this may run on a worker thread.
///
/// # Safety
/// `pkg` valid; `name` a valid C string; `out` valid for one pointer write; free the result with `thps_stream_audio_free`.
#[no_mangle]
pub unsafe extern "C" fn thps_stream_audio_decode(pkg: *const ThpsPackage, name: *const c_char, out: *mut *mut ThpsStreamAudio) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let name = match cstr(name) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let Ok(reader) = PackReader::open(&pkg.bytes) else { return THPS_ERR_PACKAGE };
        let data = match reader.get(name) {
            Ok(Some((_, d))) => d,
            Ok(None) => {
                set_err(format!("asset not found: {name}"));
                return THPS_ERR_NOT_FOUND;
            }
            Err(c) => {
                set_err(format!("{name}: payload check failed (code {c})"));
                return THPS_ERR_PACKAGE;
            }
        };
        match thps_extract::xa::decode_audio(data, None) {
            Ok(d) => {
                *out = Box::into_raw(Box::new(ThpsStreamAudio { rate: d.rate, channels: if d.stereo { 2 } else { 1 }, pcm: d.pcm }));
                THPS_OK
            }
            Err(e) => {
                set_err(format!("{name}: {e:?}"));
                THPS_ERR_DECODE
            }
        }
    })
}

/// Decodes raw CD-XA sectors held in memory (a song of THPS 2-4's `music/NN.xa`, ADR-092): the same decoder as `thps_stream_audio_decode`, for
/// data the caller already copied out of the package, so no package has to stay open. Free the result with `thps_stream_audio_free`.
///
/// # Safety
/// `data` valid for `len` bytes; `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_xa_decode(data: *const u8, len: usize, out: *mut *mut ThpsStreamAudio) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() || (data.is_null() && len > 0) {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let bytes = if len == 0 { &[][..] } else { std::slice::from_raw_parts(data, len) };
        match thps_extract::xa::decode_audio(bytes, None) {
            Ok(d) => {
                *out = Box::into_raw(Box::new(ThpsStreamAudio { rate: d.rate, channels: if d.stereo { 2 } else { 1 }, pcm: d.pcm }));
                THPS_OK
            }
            Err(e) => {
                set_err(format!("xa: {e:?}"));
                THPS_ERR_DECODE
            }
        }
    })
}

/// The decoded audio: writes the sample rate, the channel count (1 or 2) and the frame count, and returns the interleaved samples (valid
/// until `thps_stream_audio_free`).
///
/// # Safety
/// `a` from `thps_stream_audio_decode`; the out pointers valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_stream_audio_info(a: *const ThpsStreamAudio, rate: *mut u32, channels: *mut u32, frames: *mut usize) -> *const i16 {
    let Some(a) = a.as_ref() else { return std::ptr::null() };
    if !rate.is_null() {
        *rate = a.rate;
    }
    if !channels.is_null() {
        *channels = a.channels;
    }
    if !frames.is_null() {
        *frames = a.pcm.len() / a.channels as usize;
    }
    a.pcm.as_ptr()
}

/// Frees what `thps_stream_audio_decode` returned.
///
/// # Safety
/// `a` null or from `thps_stream_audio_decode`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_stream_audio_free(a: *mut ThpsStreamAudio) {
    if !a.is_null() {
        drop(Box::from_raw(a));
    }
}

/// Reads the physics tables from the package's boot executable and the animation frame counts from
/// the skater `.PSX` named `skater_psx` (e.g. `hawk.psx`).
///
/// # Safety
/// `pkg` valid; `skater_psx` a valid C string; `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_load(pkg: *const ThpsPackage, skater_psx: *const c_char, out: *mut *mut ThpsPhys) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let name = match cstr(skater_psx) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let Ok(reader) = PackReader::open(&pkg.bytes) else { return THPS_ERR_PACKAGE };
        let get = |n: &str| -> Result<Vec<u8>, i32> {
            match reader.get(n) {
                Ok(Some((_, d))) => Ok(d.to_vec()),
                Ok(None) => {
                    set_err(format!("asset not found: {n}"));
                    Err(THPS_ERR_NOT_FOUND)
                }
                Err(c) => {
                    set_err(format!("{n}: payload check failed (code {c})"));
                    Err(THPS_ERR_PACKAGE)
                }
            }
        };
        let exe_bytes = match get("disc/slus_008.60") {
            Ok(v) => v,
            Err(c) => return c,
        };
        let psx = match get(name) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let t = match exe::extract_tables(&exe_bytes) {
            Ok(t) => t,
            Err(e) => {
                set_err(format!("executable tables: {e}"));
                return THPS_ERR_DECODE;
            }
        };
        let anim_frames = match exe::anim_frame_counts(&psx) {
            Ok(a) => a,
            Err(e) => {
                set_err(format!("{name}: {e}"));
                return THPS_ERR_DECODE;
            }
        };
        let skaters = t
            .skaters
            .iter()
            .map(|s| {
                let mut st = ThpsSkaterStat {
                    base_stats: s.base_stats,
                    combo_id: s.combo_id,
                    regular_stance: s.regular_stance as u32,
                    deck_req_tapes: [0; 8],
                    deck_stats: [[0; 5]; 8],
                };
                for (d, deck) in s.decks.iter().enumerate() {
                    st.deck_req_tapes[d] = deck.req_tapes as u32;
                    st.deck_stats[d] = deck.stats;
                }
                st
            })
            .collect();
        let conv = |t: &exe::Trick| {
            let mut name = [0u8; 32];
            for (d, c) in name.iter_mut().zip(t.name.bytes().take(31)) {
                *d = c;
            }
            ThpsTrick {
                flags: t.flags,
                anim_id: t.anim_id,
                anim_speed: t.anim_speed,
                hold_frame: t.hold_frame,
                safe_end_window: t.safe_end_window,
                bail_min_frame: t.bail_min_frame,
                base_score: t.base_score,
                flip_count: t.flip_count,
                flip_speed: t.flip_speed,
                auto_tap_spin: t.auto_tap_spin,
                name,
            }
        };
        let name32 = |n: &str| {
            let mut b = [0u8; 32];
            for (d, c) in b.iter_mut().zip(n.bytes().take(31)) {
                *d = c;
            }
            b
        };
        *out = Box::into_raw(Box::new(ThpsPhys {
            tricks: t.tricks.iter().map(conv).collect(),
            style_alt: t.style_alt.iter().map(conv).collect(),
            grind_scores: t.grind_scores.to_vec(),
            grind_names: t.grind_names.iter().map(|n| name32(n)).collect(),
            gaps: exe::gap_table(&exe_bytes).unwrap_or_default().iter().map(|g| ThpsGapDef { id: g.id, score: g.score, name: name32(&g.name) }).collect(),
            sqrt_lut: t.sqrt_lut,
            sincos_lut: t.sincos_lut.iter().flat_map(|p| *p).collect(),
            truck_turn: t.truck_turn,
            skaters,
            anim_frames,
            cam_presets: t.cam_presets.iter().map(|p| ThpsCamPreset { y_offset: p.y_offset as i32, pitch: p.pitch as i32, dist: p.dist as i32 }).collect(),
            cam_point_flags: t.cam_point_flags.clone(),
        }));
        THPS_OK
    })
}

/// # Safety
/// `p` null or a pointer from `thps_phys_load`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_free(p: *mut ThpsPhys) {
    if !p.is_null() {
        drop(Box::from_raw(p));
    }
}

unsafe fn phys_slice<T>(p: *const ThpsPhys, out_len: *mut usize, f: impl FnOnce(&ThpsPhys) -> &[T]) -> *const T {
    match p.as_ref() {
        Some(ph) => slice_out(f(ph), out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// `uint16_t[3072]` square-root table as read from the disc.
///
/// # Safety
/// `p` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_sqrt_lut(p: *const ThpsPhys, out_len: *mut usize) -> *const u16 {
    phys_slice(p, out_len, |ph| &ph.sqrt_lut)
}

/// `int16_t` sin/cos pairs as read from the disc; the length counts `int16_t` values (2 per entry).
///
/// # Safety
/// `p` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_sincos_lut(p: *const ThpsPhys, out_len: *mut usize) -> *const i16 {
    phys_slice(p, out_len, |ph| &ph.sincos_lut)
}

/// The 11 skater stat records.
///
/// # Safety
/// `p` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_skaters(p: *const ThpsPhys, out_len: *mut usize) -> *const ThpsSkaterStat {
    phys_slice(p, out_len, |ph| &ph.skaters)
}

/// Frame count of each animation of the chosen skater.
///
/// # Safety
/// `p` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_anim_frames(p: *const ThpsPhys, out_len: *mut usize) -> *const u8 {
    phys_slice(p, out_len, |ph| &ph.anim_frames)
}

/// The 5 camera rig presets.
///
/// # Safety
/// `p` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_cam_presets(p: *const ThpsPhys, out_len: *mut usize) -> *const ThpsCamPreset {
    phys_slice(p, out_len, |ph| &ph.cam_presets)
}

/// Per-camera-point zoom flags (70 entries).
///
/// # Safety
/// `p` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_cam_point_flags(p: *const ThpsPhys, out_len: *mut usize) -> *const i32 {
    phys_slice(p, out_len, |ph| &ph.cam_point_flags)
}

/// Truck tightness (0 loose, 1 medium, 2 tight) -> turn stat.
///
/// # Safety
/// `p` valid; `out` valid for 3 `int32_t` writes.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_truck_turn(p: *const ThpsPhys, out: *mut i32) -> i32 {
    match (p.as_ref(), out.is_null()) {
        (Some(ph), false) => {
            for (i, v) in ph.truck_turn.iter().enumerate() {
                *out.add(i) = *v;
            }
            THPS_OK
        }
        _ => THPS_ERR_NULL,
    }
}

/// Builds the collision mesh of the listed world `.PSX` assets (every collidable object's faces).
///
/// # Safety
/// `pkg` valid; `geometry` points to `n_geometry` valid C strings; `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_collision_load(
    pkg: *const ThpsPackage,
    geometry: *const *const c_char,
    n_geometry: usize,
    out: *mut *mut ThpsCollision,
) -> i32 {
    thps_collision_load_ex(pkg, geometry, n_geometry, std::ptr::null(), 0, out)
}

/// Like `thps_collision_load`, skipping objects whose model checksum is in `hidden` (`n_hidden` words).
///
/// # Safety
/// As `thps_collision_load`; `hidden` is null or points to `n_hidden` words.
#[no_mangle]
pub unsafe extern "C" fn thps_collision_load_ex(
    pkg: *const ThpsPackage,
    geometry: *const *const c_char,
    n_geometry: usize,
    hidden: *const u32,
    n_hidden: usize,
    out: *mut *mut ThpsCollision,
) -> i32 {
    let hidden: &[u32] = if hidden.is_null() { &[] } else { std::slice::from_raw_parts(hidden, n_hidden) };
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let g = match path_list(geometry, n_geometry) {
            Ok(v) => v,
            Err(c) => return c,
        };
        if let [one] = g.as_slice() {  // a converted PS2-era level carries its collision triangles
            if let Some(r) = p2_level(pkg, one) {
                let lvl = match r {
                    Ok(v) => v,
                    Err(c) => return c,
                };
                let faces = lvl
                    .col
                    .iter()
                    .map(|f| ThpsColFace { tag: 0, v: [f.v[0], f.v[1], f.v[2], f.v[2]], normal: f.normal, flags: f.flags, flags2: f.flags2, triangle: 1 })
                    .collect();
                *out = Box::into_raw(Box::new(ThpsCollision { faces }));
                return THPS_OK;
            }
        }
        let levels = match load_levels(pkg, &g) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let refs: Vec<&level::Level> = levels.iter().collect();
        let mesh = match collision::build_with_hidden(&refs, hidden) {
            Ok(m) => m,
            Err(e) => {
                set_err(format!("collision: {e}"));
                return THPS_ERR_DECODE;
            }
        };
        let faces = mesh
            .faces
            .iter()
            .map(|f| ThpsColFace { tag: f.tag, v: f.v, normal: f.normal, flags: f.flags, flags2: f.flags2, triangle: f.triangle as u16 })
            .collect();
        *out = Box::into_raw(Box::new(ThpsCollision { faces }));
        THPS_OK
    })
}

/// # Safety
/// `c` null or a pointer from `thps_collision_load`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_collision_free(c: *mut ThpsCollision) {
    if !c.is_null() {
        drop(Box::from_raw(c));
    }
}

/// # Safety
/// `c` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_collision_faces(c: *const ThpsCollision, out_len: *mut usize) -> *const ThpsColFace {
    match c.as_ref() {
        Some(c) => slice_out(&c.faces, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}


// ---------------------------------------------------------------------------------------------
// Attract-mode replays (`.REC`)

/// Opaque handle owning a decoded replay.
pub struct ThpsReplay {
    info: ThpsRecInfo,
    frames: Vec<ThpsRecFrame>,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsRecInfo {
    pub frame_count: u32,
    pub skater_id: i32,
    pub level_id: i32,
    pub game_mode: i32,
    pub replay_flags: u32,
    /// Non-zero when the stored checksum matches.
    pub checksum_ok: u32,
}

/// One decoded replay tick (PS1 space, +Y down, whole units).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsRecFrame {
    pub pos: [i32; 3],
    /// 4096 = 360 degrees, Y-X-Z order as stored.
    pub euler: [i32; 3],
    pub flip_angle: i32,
    pub anim_frame: i32,
    pub state: u8,
    pub anim: u8,
    pub regular_stance: u8,
    /// 60 Hz vblanks this tick took when recorded (2 = steady 30 Hz).
    pub vb_delta: u8,
    /// bit 0 flip active, bit 1 sound present, bit 2 sound is "play".
    pub flags: u8,
    pub sound_id: u8,
    /// Splat body part, or 255.
    pub splat_part: u8,
    pub reserved: u8,
    /// Trick object index, or -1.
    pub trick_ob: i32,
}

/// Decodes the replay asset `name` (e.g. `demoa.rec`).
///
/// # Safety
/// `pkg` valid; `name` a valid C string; `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_rec_load(pkg: *const ThpsPackage, name: *const c_char, out: *mut *mut ThpsReplay) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let name = match cstr(name) {
            Ok(v) => v,
            Err(c) => return c,
        };
        let Ok(reader) = PackReader::open(&pkg.bytes) else { return THPS_ERR_PACKAGE };
        let data = match reader.get(name) {
            Ok(Some((_, d))) => d,
            Ok(None) => {
                set_err(format!("asset not found: {name}"));
                return THPS_ERR_NOT_FOUND;
            }
            Err(c) => {
                set_err(format!("{name}: payload check failed (code {c})"));
                return THPS_ERR_PACKAGE;
            }
        };
        let r = match rec::decode(data) {
            Ok(r) => r,
            Err(e) => {
                set_err(format!("{name}: {e}"));
                return THPS_ERR_DECODE;
            }
        };
        let h = &r.header;
        let info = ThpsRecInfo {
            frame_count: h.frame_count,
            skater_id: h.skater_id as i32,
            level_id: h.level_id as i32,
            game_mode: h.game_mode as i32,
            replay_flags: h.replay_flags as u32,
            checksum_ok: r.checksum_ok as u32,
        };
        let frames = r
            .frames
            .iter()
            .map(|f| ThpsRecFrame {
                pos: f.pos,
                euler: f.euler,
                flip_angle: f.flip_angle,
                anim_frame: f.anim_frame,
                state: f.state,
                anim: f.anim,
                regular_stance: f.regular_stance as u8,
                vb_delta: f.vb_delta,
                flags: f.flip_active as u8 | (f.sound.is_some() as u8) << 1 | (f.sound.is_some_and(|s| s.0) as u8) << 2,
                sound_id: f.sound.map_or(0, |s| s.1),
                splat_part: f.splat_part.unwrap_or(255),
                reserved: 0,
                trick_ob: f.trick_ob.map_or(-1, |t| t as i32),
            })
            .collect();
        *out = Box::into_raw(Box::new(ThpsReplay { info, frames }));
        THPS_OK
    })
}

/// # Safety
/// `r` null or a pointer from `thps_rec_load`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_rec_free(r: *mut ThpsReplay) {
    if !r.is_null() {
        drop(Box::from_raw(r));
    }
}

/// # Safety
/// `r` valid; `out` valid for one `ThpsRecInfo`.
#[no_mangle]
pub unsafe extern "C" fn thps_rec_info(r: *const ThpsReplay, out: *mut ThpsRecInfo) -> i32 {
    match (r.as_ref(), out.is_null()) {
        (Some(r), false) => {
            *out = r.info;
            THPS_OK
        }
        _ => THPS_ERR_NULL,
    }
}

/// # Safety
/// `r` valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_rec_frames(r: *const ThpsReplay, out_len: *mut usize) -> *const ThpsRecFrame {
    match r.as_ref() {
        Some(r) => slice_out(&r.frames, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Owner of a run of level vertices (`ThpsVertex::part` = index + 1; 0 = none): a geometry object keyed by
/// its model checksum (`kind` 0) or a `.TRG`-placed prop keyed by its node (`kind` 1).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsOwner {
    pub kind: u32,
    pub key: u32,
}

/// A trigger region's `SEND_KILL_LOUDLY`: shatters the glass pane `target_hash` or bounces the dynamic prop
/// at node `target_node` (`0xFFFFFFFF` = none).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsTriggerKill {
    pub trigger_hash: u32,
    pub target_hash: u32,
    pub target_node: u32,
}

/// A prop that a trigger region creates when the skater crosses it (ADR-079).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsTriggerProp {
    pub trigger_hash: u32,
    pub node: u32,
}

/// A pickup that a trigger region creates when the skater crosses it (the region's `SEND_PULSE` chain reaches it; ADR-079).
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsTriggerSpawn {
    pub trigger_hash: u32,
    pub node: u32,
    pub pickup_type: u32,
    pub pos: [f32; 3],
}

/// A career goal target (type 203 actor with the goal-counter command): a point the skater hits to count one toward the 5-target goal.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ThpsGoalTarget {
    pub node: u32,
    pub pos: [f32; 3],
}

/// A career goal object (node type 14): the model checksum of an object the skater must do a trick on.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsGoalObject {
    pub hash: u32,
}

/// A trigger polygon's `GAP_POLY_HIT`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ThpsGapPoly {
    pub trigger_hash: u32,
    pub target_hash: u32,
    pub gap_id: u32,
}

/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_scene_owners(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsOwner {
    match scene.as_ref() {
        Some(s) => slice_out(&s.owners, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_trigger_kills(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsTriggerKill {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.trigger_kills, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Props created by trigger regions. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_trigger_props(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsTriggerProp {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.trigger_props, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// The level's career goal targets (type 203 actors with the goal-counter command).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_goal_targets(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsGoalTarget {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.goal_targets, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// The level's career goal objects (node type 14).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_goal_objects(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsGoalObject {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.goal_objects, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// Pickups created by trigger regions. Writes the element count to `out_len` (null scene -> null, 0).
///
/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_trigger_spawns(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsTriggerSpawn {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.trigger_spawns, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// # Safety
/// `scene` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_level_gap_polys(scene: *const ThpsScene, out_len: *mut usize) -> *const ThpsGapPoly {
    match scene.as_ref() {
        Some(s) => slice_out(&s.level.gap_polys, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

/// The gap definition table read from the executable (without the sentinel).
///
/// # Safety
/// `p` must be valid or null; `out_len` valid or null.
#[no_mangle]
pub unsafe extern "C" fn thps_phys_gaps(p: *const ThpsPhys, out_len: *mut usize) -> *const ThpsGapDef {
    match p.as_ref() {
        Some(p) => slice_out(&p.gaps, out_len),
        None => {
            if !out_len.is_null() {
                *out_len = 0;
            }
            std::ptr::null()
        }
    }
}

// ---- HUD graphics (ADR-043): decoded `.BMP` sprites and `.FNT` fonts as RGBA items ----

/// One decoded image: a bitmap, or one glyph of a font (`param` and `advance` come from the glyph header; both 0 for bitmaps).
#[repr(C)]
pub struct ThpsGlyph {
    pub width: u32,
    pub height: u32,
    pub param: i32,
    pub advance: i32,
    /// `width * height * 4` RGBA bytes, valid until `thps_gfx_free`.
    pub rgba: *const u8,
}

/// Opaque handle owning the decoded images of one `.BMP` (one item) or `.FNT` (one item per glyph).
pub struct ThpsGfx {
    items: Vec<(u32, u32, i32, i32, Vec<u8>)>,
}

/// Decodes the package asset `name` (`font != 0`: a `.FNT`, otherwise an 8-bpp `.BMP`).
///
/// # Safety
/// `pkg` must be a valid package, `name` a valid C string, `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_gfx_load(pkg: *const ThpsPackage, name: *const c_char, font: i32, out: *mut *mut ThpsGfx) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let name = match cstr(name) {
            Ok(n) => n,
            Err(c) => return c,
        };
        let reader = match PackReader::open(&pkg.bytes) {
            Ok(r) => r,
            Err(_) => return THPS_ERR_PACKAGE,
        };
        let data = match reader.get(name) {
            Ok(Some((_, d))) => d,
            Ok(None) => {
                set_err(format!("asset not found: {name}"));
                return THPS_ERR_NOT_FOUND;
            }
            Err(_) => return THPS_ERR_PACKAGE,
        };
        let items = if font != 0 {
            match thps_extract::fnt::decode(data) {
                Ok(g) => g.into_iter().map(|g| (g.width, g.height, g.param, g.advance, g.rgba)).collect(),
                Err(e) => {
                    set_err(format!("{name}: {e}"));
                    return THPS_ERR_DECODE;
                }
            }
        } else {
            match thps_extract::bmp::decode(data) {
                Ok(b) => vec![(b.width, b.height, 0, 0, b.rgba)],
                Err(e) => {
                    set_err(format!("{name}: {e}"));
                    return THPS_ERR_DECODE;
                }
            }
        };
        *out = Box::into_raw(Box::new(ThpsGfx { items }));
        THPS_OK
    })
}

/// Number of images (glyphs) in the handle; 0 for null.
///
/// # Safety
/// `gfx` must be null or a pointer from `thps_gfx_load`.
#[no_mangle]
pub unsafe extern "C" fn thps_gfx_count(gfx: *const ThpsGfx) -> usize {
    gfx.as_ref().map_or(0, |g| g.items.len())
}

/// Reads image `index` into `out`.
///
/// # Safety
/// `gfx` must be null or a pointer from `thps_gfx_load`; `out` valid for one write.
#[no_mangle]
pub unsafe extern "C" fn thps_gfx_item(gfx: *const ThpsGfx, index: usize, out: *mut ThpsGlyph) -> i32 {
    let (Some(g), false) = (gfx.as_ref(), out.is_null()) else { return THPS_ERR_NULL };
    match g.items.get(index) {
        Some((w, h, p, a, px)) => {
            *out = ThpsGlyph { width: *w, height: *h, param: *p, advance: *a, rgba: px.as_ptr() };
            THPS_OK
        }
        None => THPS_ERR_INDEX,
    }
}

/// Frees a handle from `thps_gfx_load` (null is fine).
///
/// # Safety
/// `gfx` must be null or a pointer from `thps_gfx_load`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_gfx_free(gfx: *mut ThpsGfx) {
    if !gfx.is_null() {
        drop(Box::from_raw(gfx));
    }
}

// ---- Sound (ADR-044): the effect table and the VAB banks of one level, decoded ----

/// One SPU voice of an effect: the decoded sample of a tone with its pitch mapping and envelope.
#[repr(C)]
pub struct ThpsSfxVoice {
    /// Mono 16-bit samples at the tone's native rate (valid until `thps_audio_free`); null when the tone has no sample.
    pub pcm: *const i16,
    pub pcm_len: u32,
    pub loop_start: u32,
    /// Non-zero: after the last sample the voice jumps back to `loop_start`.
    pub looping: i32,
    pub center: u8,
    pub shift: u8,
    pub vol: u8,
    pub pan: u8,
    pub adsr1: u16,
    pub adsr2: u16,
}

/// Opaque handle: the 175-entry effect table, the general bank (`skate2.vab`) and the level bank.
pub struct ThpsAudio {
    table: Vec<exe::SfxEntry>,
    general: vab::Bank,
    level: Option<vab::Bank>,
    level_id: i32,
}

/// Loads the effect table from the boot executable and the banks `skate2.vab` and (when `trg_name`
/// matches a level of the executable's level table, ignoring case, directory and extension) that level's
/// bank. A missing level leaves bank 1 silent; a missing general bank or table is an error.
///
/// # Safety
/// `pkg` must be a valid package; `trg_name` null or a valid C string; `out` valid for one pointer write.
#[no_mangle]
pub unsafe extern "C" fn thps_audio_load(pkg: *const ThpsPackage, trg_name: *const c_char, out: *mut *mut ThpsAudio) -> i32 {
    guard(THPS_ERR_PANIC, || {
        if out.is_null() {
            return THPS_ERR_NULL;
        }
        *out = std::ptr::null_mut();
        let Some(pkg) = pkg.as_ref() else { return THPS_ERR_NULL };
        let trg = if trg_name.is_null() {
            String::new()
        } else {
            match cstr(trg_name) {
                Ok(t) => t.rsplit(['/', '\\']).next().unwrap_or("").rsplit_once('.').map_or_else(|| t.to_string(), |x| x.0.to_string()).to_ascii_lowercase(),
                Err(c) => return c,
            }
        };
        let reader = match PackReader::open(&pkg.bytes) {
            Ok(r) => r,
            Err(_) => return THPS_ERR_PACKAGE,
        };
        let get = |name: &str| reader.get(name).ok().flatten().map(|(_, d)| d);
        let Some(x) = get("disc/slus_008.60") else {
            set_err("boot executable not in the package");
            return THPS_ERR_NOT_FOUND;
        };
        let table = match exe::sfx_table(x) {
            Ok(t) => t,
            Err(e) => {
                set_err(format!("sfx table: {e}"));
                return THPS_ERR_DECODE;
            }
        };
        let Some(g) = get("skate2.vab") else {
            set_err("skate2.vab not in the package");
            return THPS_ERR_NOT_FOUND;
        };
        let general = match vab::Bank::parse(g) {
            Ok(b) => b,
            Err(e) => {
                set_err(format!("skate2.vab: {e}"));
                return THPS_ERR_DECODE;
            }
        };
        let (mut level, mut level_id) = (None, -1);
        if let Ok(levels) = exe::level_sounds(x) {
            if let Some((i, l)) = levels.iter().enumerate().find(|(_, l)| l.trg_name.to_ascii_lowercase() == trg) {
                level_id = i as i32;
                level = get(&format!("{}.vab", l.vab_name.to_ascii_lowercase())).and_then(|d| vab::Bank::parse(d).ok());
            }
        }
        *out = Box::into_raw(Box::new(ThpsAudio { table, general, level, level_id }));
        THPS_OK
    })
}

/// The index of the loaded level in the level table (0 Warehouse .. 8 Roswell), or -1 when the level is unknown.
///
/// # Safety
/// `a` must be null or from `thps_audio_load`.
#[no_mangle]
pub unsafe extern "C" fn thps_audio_level_id(a: *const ThpsAudio) -> i32 {
    a.as_ref().map_or(-1, |a| a.level_id)
}

/// Reads effect `id`'s two table words. Fails with `THPS_ERR_INDEX` for ids outside 0..175.
///
/// # Safety
/// `a` from `thps_audio_load`; `descriptor` and `note_vol` valid for one write each.
#[no_mangle]
pub unsafe extern "C" fn thps_audio_sfx(a: *const ThpsAudio, id: u32, descriptor: *mut u32, note_vol: *mut u32) -> i32 {
    let (Some(a), false, false) = (a.as_ref(), descriptor.is_null(), note_vol.is_null()) else { return THPS_ERR_NULL };
    match a.table.get(id as usize) {
        Some(e) => {
            *descriptor = e.descriptor;
            *note_vol = e.note_vol;
            THPS_OK
        }
        None => THPS_ERR_INDEX,
    }
}

/// Fills `out` with one voice per set bit of effect `id`'s tone mask (lowest bit first) and returns how many
/// bits are set (which can exceed `cap`). A bit whose tone or bank is missing yields a voice without a sample.
///
/// # Safety
/// `a` from `thps_audio_load`; `out` valid for `cap` entries (or null with `cap` 0).
#[no_mangle]
pub unsafe extern "C" fn thps_audio_sfx_voices(a: *const ThpsAudio, id: u32, out: *mut ThpsSfxVoice, cap: usize) -> usize {
    let Some(a) = a.as_ref() else { return 0 };
    let Some(e) = a.table.get(id as usize) else { return 0 };
    let bank = if e.level_bank() { a.level.as_ref() } else { Some(&a.general) };
    let mut n = 0;
    for bit in 0..16 {
        if e.tone_mask() & (1 << bit) == 0 {
            continue;
        }
        if n < cap && !out.is_null() {
            let mut v = ThpsSfxVoice { pcm: std::ptr::null(), pcm_len: 0, loop_start: 0, looping: 0, center: 60, shift: 0, vol: 0, pan: 64, adsr1: 0, adsr2: 0 };
            if let Some((t, vag)) = bank.and_then(|b| b.tone(e.program(), bit)) {
                v.center = t.center;
                v.shift = t.shift;
                v.vol = t.vol;
                v.pan = t.pan;
                v.adsr1 = t.adsr1;
                v.adsr2 = t.adsr2;
                if let Some(g) = vag {
                    v.pcm = g.pcm.as_ptr();
                    v.pcm_len = g.pcm.len() as u32;
                    v.loop_start = g.loop_start as u32;
                    v.looping = i32::from(g.looping);
                }
            }
            *out.add(n) = v;
        }
        n += 1;
    }
    n
}

/// Frees a handle from `thps_audio_load` (null is fine).
///
/// # Safety
/// `a` null or from `thps_audio_load`, not freed before.
#[no_mangle]
pub unsafe extern "C" fn thps_audio_free(a: *mut ThpsAudio) {
    if !a.is_null() {
        drop(Box::from_raw(a));
    }
}

/// Packs a user-supplied disc image (`.bin`, `.cue`, `.img`, `.iso`) into `<out_dir>/<stem>.thpkg`.
/// Writes the resulting `.thpkg` path (NUL-terminated) into `out_path` (`out_path_cap` bytes) when non-null.
///
/// # Safety
/// `disc_path` and `out_dir` must be valid NUL-terminated UTF-8 strings; `out_path` (if non-null) must be writable for `out_path_cap` bytes.
#[no_mangle]
pub unsafe extern "C" fn thps_pack_disc(
    disc_path: *const c_char,
    out_dir: *const c_char,
    out_path: *mut c_char,
    out_path_cap: usize,
) -> i32 {
    if disc_path.is_null() || out_dir.is_null() {
        set_err("null pointer");
        return THPS_ERR_NULL;
    }
    let Ok(disc_s) = CStr::from_ptr(disc_path).to_str() else {
        set_err("disc_path is not valid UTF-8");
        return THPS_ERR_UTF8;
    };
    let Ok(out_s) = CStr::from_ptr(out_dir).to_str() else {
        set_err("out_dir is not valid UTF-8");
        return THPS_ERR_UTF8;
    };
    let res = catch_unwind(AssertUnwindSafe(|| {
        let mut p = std::path::PathBuf::from(disc_s);
        if p.extension().is_some_and(|e| e.eq_ignore_ascii_case("bin")) && p.with_extension("cue").exists() {
            p = p.with_extension("cue");
        }
        let opts = thps_extract::pipeline::Options::default();
        thps_extract::library::build_package(&p, std::path::Path::new(out_s), &opts)
    }));
    match res {
        Ok(Ok(built)) => {
            if !out_path.is_null() && out_path_cap > 0 {
                let s = built.output.to_string_lossy();
                let bytes = s.as_bytes();
                let n = bytes.len().min(out_path_cap - 1);
                std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_path as *mut u8, n);
                *out_path.add(n) = 0;
            }
            THPS_OK
        }
        Ok(Err(e)) => {
            set_err(e);
            THPS_ERR_DECODE
        }
        Err(_) => {
            set_err("panic inside thps_pack_disc");
            THPS_ERR_PANIC
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;
    use thpkg_core::pack::PackBuilder;

    fn fixture_package() -> Vec<u8> {
        let mut b = PackBuilder::new(1);
        b.add("test.psx", *b"PSX4", level::build_synthetic()).unwrap();
        b.finish().unwrap()
    }

    #[test]
    fn end_to_end_through_the_c_abi() {
        let dir = std::env::temp_dir().join(format!("thps_ffi_test_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("t.thpkg");
        std::fs::write(&path, fixture_package()).unwrap();
        let cpath = CString::new(path.to_str().unwrap()).unwrap();
        unsafe {
            let mut pkg = std::ptr::null_mut();
            assert_eq!(thps_package_open_file(cpath.as_ptr(), &mut pkg), THPS_OK);
            assert_eq!(thps_package_game_id(pkg), 1);
            assert_eq!(thps_package_asset_count(pkg), 2);
            let mut nl = 0usize;
            let nm = thps_package_asset_names(pkg, &mut nl);
            assert!(!nm.is_null() && nl > 0);
            let blob = std::slice::from_raw_parts(nm, nl);
            assert_eq!(blob, b"PSX4test.psx\0", "type FourCC, path, NUL (the name table itself is not listed)");
            assert!(thps_package_asset_names(std::ptr::null(), &mut nl).is_null() && nl == 0);
            let name = CString::new("test.psx").unwrap();
            let list = [name.as_ptr()];
            let mut sc = std::ptr::null_mut();
            assert_eq!(thps_scene_load(pkg, list.as_ptr(), 1, std::ptr::null(), 0, &mut sc), THPS_OK);
            let mut info = std::mem::zeroed::<ThpsSceneInfo>();
            assert_eq!(thps_scene_info(sc, &mut info), THPS_OK);
            assert_eq!((info.vertex_count, info.index_count, info.batch_count, info.texture_count), (3, 3, 1, 1));
            let mut n = 0usize;
            let v = thps_scene_vertices(sc, &mut n);
            assert!(!v.is_null() && n == 3);
            let b = thps_scene_batches(sc, &mut n);
            assert_eq!((n, (*b).texture, (*b).blend), (1, 0, THPS_BLEND_OPAQUE));
            let mut tv = std::mem::zeroed::<ThpsTextureView>();
            assert_eq!(thps_scene_texture(sc, 0, &mut tv), THPS_OK);
            assert_eq!((tv.width, tv.height, tv.rgba_len), (8, 2, 64));
            assert_eq!(thps_scene_texture(sc, 1, &mut tv), THPS_ERR_INDEX);
            thps_scene_free(sc);
            thps_package_free(pkg);
        }
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn level_load_through_the_c_abi() {
        let psx = level::build_synthetic();
        let hash = level::decode(&psx).unwrap().model_checksums[0];
        let mut b = PackBuilder::new(1);
        b.add("test.psx", *b"PSX4", psx).unwrap();
        b.add("test_t.trg", *b"TRG2", thps_extract::trgnode::build_synthetic("test", hash)).unwrap();
        let dir = std::env::temp_dir().join(format!("thps_ffi_level_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("l.thpkg");
        std::fs::write(&path, b.finish().unwrap()).unwrap();
        let cpath = CString::new(path.to_str().unwrap()).unwrap();
        let trg = CString::new("test_t.trg").unwrap();
        let psx_name = CString::new("test.psx").unwrap();
        let list = [psx_name.as_ptr()];
        unsafe {
            let mut pkg = std::ptr::null_mut();
            assert_eq!(thps_package_open_file(cpath.as_ptr(), &mut pkg), THPS_OK);
            let mut sc = std::ptr::null_mut();
            assert_eq!(thps_level_load(pkg, trg.as_ptr(), std::ptr::null(), list.as_ptr(), 1, list.as_ptr(), 1, &mut sc), THPS_OK);
            let mut li = std::mem::zeroed::<ThpsLevelInfo>();
            assert_eq!(thps_level_info(sc, &mut li), THPS_OK);
            assert_eq!(li.has_start, 1);
            assert_eq!(li.start_pos, [100.0, 50.0, 200.0]); // Y negated
            assert_eq!((li.start_yaw, li.fog_near, li.fog_far, li.fog_shift), (1, 20000, 20512, 3));
            assert_eq!((li.sky_color, li.sort_bias_1, li.sort_bias_2), (0x00FF_8040, 512, 1000));
            assert_eq!((li.props_drawn, li.props_unresolved, li.props_hidden), (1, 0, 0));
            let mut n = 0usize;
            let props = thps_level_props(sc, &mut n);
            assert_eq!(n, 1);
            assert_eq!(((*props).node, (*props).bouncy, (*props).model_index, (*props).pos), (3, 5, 0, [10.0, 20.0, 30.0]));
            let rails = thps_level_rails(sc, &mut n);
            assert_eq!(n, 2);
            assert_eq!(((*rails).start_node, (*rails).surface, (*rails).point_count, (*rails).trick_target), (4, 1, 3, 7));
            let pts = thps_level_rail_points(sc, &mut n);
            assert_eq!(n, 4);
            assert_eq!(((*pts.add(1)).x, (*pts.add(1)).y, (*pts.add(1)).z), (100.0, 0.0, 0.0));
            assert!(!thps_level_pickups(sc, &mut n).is_null() && n == 1);
            thps_level_glows(sc, &mut n);
            assert_eq!(n, 0);
            // The prop's geometry was added to the scene on top of the world object.
            let mut si = std::mem::zeroed::<ThpsSceneInfo>();
            thps_scene_info(sc, &mut si);
            assert_eq!((si.objects_drawn, si.vertex_count), (1, 6));
            thps_scene_free(sc);
            // Restart override that does not exist: no start, but the level still loads.
            let nope = CString::new("nope").unwrap();
            assert_eq!(thps_level_load(pkg, trg.as_ptr(), nope.as_ptr(), list.as_ptr(), 1, list.as_ptr(), 1, &mut sc), THPS_OK);
            thps_level_info(sc, &mut li);
            assert_eq!(li.has_start, 0);
            thps_scene_free(sc);
            // Missing / invalid trg.
            let missing = CString::new("none_t.trg").unwrap();
            assert_eq!(thps_level_load(pkg, missing.as_ptr(), std::ptr::null(), list.as_ptr(), 1, list.as_ptr(), 1, &mut sc), THPS_ERR_NOT_FOUND);
            assert_eq!(thps_level_load(pkg, std::ptr::null(), std::ptr::null(), list.as_ptr(), 1, list.as_ptr(), 1, &mut sc), THPS_ERR_NULL);
            assert!(thps_level_props(std::ptr::null(), &mut n).is_null() && n == 0);
            assert!(thps_level_prop_collision(std::ptr::null(), &mut n).is_null() && n == 0);
            assert!(thps_level_cam_points(std::ptr::null(), &mut n).is_null() && n == 0);
            assert!(thps_phys_cam_presets(std::ptr::null(), &mut n).is_null() && n == 0);
            assert!(thps_phys_cam_point_flags(std::ptr::null(), &mut n).is_null() && n == 0);
            // Physics/collision entry points: null handling, and a package without the executable.
            let mut ph = std::ptr::null_mut();
            assert_eq!(thps_phys_load(std::ptr::null(), trg.as_ptr(), &mut ph), THPS_ERR_NULL);
            assert_eq!(thps_phys_load(pkg, trg.as_ptr(), &mut ph), THPS_ERR_NOT_FOUND); // no disc/slus_008.60
            assert!(ph.is_null());
            assert!(thps_phys_sqrt_lut(std::ptr::null(), &mut n).is_null() && n == 0);
            assert_eq!(thps_phys_truck_turn(std::ptr::null(), std::ptr::null_mut()), THPS_ERR_NULL);
            let mut col = std::ptr::null_mut();
            // The synthetic object is rotated: collision refuses to approximate it.
            assert_eq!(thps_collision_load(pkg, list.as_ptr(), 1, &mut col), THPS_ERR_DECODE);
            assert!(col.is_null());
            assert!(thps_collision_faces(std::ptr::null(), &mut n).is_null() && n == 0);
            thps_collision_free(std::ptr::null_mut());
            thps_phys_free(std::ptr::null_mut());
            // Replay entry points.
            let mut rp = std::ptr::null_mut();
            assert_eq!(thps_rec_load(pkg, trg.as_ptr(), &mut rp), THPS_ERR_DECODE); // exists, not a replay
            let nope_rec = CString::new("nope.rec").unwrap();
            assert_eq!(thps_rec_load(pkg, nope_rec.as_ptr(), &mut rp), THPS_ERR_NOT_FOUND);
            assert_eq!(thps_rec_load(std::ptr::null(), trg.as_ptr(), &mut rp), THPS_ERR_NULL);
            assert!(rp.is_null());
            assert!(thps_rec_frames(std::ptr::null(), &mut n).is_null() && n == 0);
            assert_eq!(thps_rec_info(std::ptr::null(), std::ptr::null_mut()), THPS_ERR_NULL);
            thps_rec_free(std::ptr::null_mut());
            thps_package_free(pkg);
        }
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn errors_and_null_handling() {
        unsafe {
            let mut pkg = std::ptr::null_mut();
            assert_eq!(thps_package_open_file(std::ptr::null(), &mut pkg), THPS_ERR_NULL);
            assert_eq!(thps_package_open_file(std::ptr::null(), std::ptr::null_mut()), THPS_ERR_NULL);
            let bad = CString::new("/nonexistent/x.thpkg").unwrap();
            assert_eq!(thps_package_open_file(bad.as_ptr(), &mut pkg), THPS_ERR_IO);
            assert!(pkg.is_null());
            assert_eq!(thps_pack_disc(std::ptr::null(), std::ptr::null(), std::ptr::null_mut(), 0), THPS_ERR_NULL);
            let out_dir = CString::new("/tmp").unwrap();
            assert_eq!(thps_pack_disc(bad.as_ptr(), out_dir.as_ptr(), std::ptr::null_mut(), 0), THPS_ERR_DECODE);
            let mut buf = [0 as c_char; 64];
            let full = thps_last_error(buf.as_mut_ptr(), buf.len());
            assert!(full > 0 && buf[0] != 0);
            assert!(thps_last_error(std::ptr::null_mut(), 0) > 0);
            let mut len = 99usize;
            assert!(thps_scene_vertices(std::ptr::null(), &mut len).is_null() && len == 0);
            assert_eq!(thps_scene_info(std::ptr::null(), std::ptr::null_mut()), THPS_ERR_NULL);
            assert_eq!(thps_scene_load(std::ptr::null(), std::ptr::null(), 0, std::ptr::null(), 0, std::ptr::null_mut()), THPS_ERR_NULL);
            thps_scene_free(std::ptr::null_mut());
            thps_package_free(std::ptr::null_mut());
        }
    }

    #[test]
    fn missing_asset_and_bad_package() {
        let dir = std::env::temp_dir().join(format!("thps_ffi_test2_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let ok = dir.join("ok.thpkg");
        std::fs::write(&ok, fixture_package()).unwrap();
        let junk = dir.join("junk.thpkg");
        std::fs::write(&junk, b"not a package at all, definitely").unwrap();
        unsafe {
            let mut pkg = std::ptr::null_mut();
            let cj = CString::new(junk.to_str().unwrap()).unwrap();
            assert_eq!(thps_package_open_file(cj.as_ptr(), &mut pkg), THPS_ERR_PACKAGE);
            let co = CString::new(ok.to_str().unwrap()).unwrap();
            assert_eq!(thps_package_open_file(co.as_ptr(), &mut pkg), THPS_OK);
            let missing = CString::new("nope.psx").unwrap();
            let list = [missing.as_ptr()];
            let mut sc = std::ptr::null_mut();
            assert_eq!(thps_scene_load(pkg, list.as_ptr(), 1, std::ptr::null(), 0, &mut sc), THPS_ERR_NOT_FOUND);
            assert!(sc.is_null());
            thps_package_free(pkg);
        }
        std::fs::remove_dir_all(&dir).ok();
    }
}

