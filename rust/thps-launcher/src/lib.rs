//! UI-independent launcher logic: one disc, one background build, the package folder and the command that starts the viewer.
//! No window needed to test it; `main.rs` is only the egui front end.

use std::collections::{BTreeMap, BTreeSet};
use std::ffi::OsString;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{channel, Receiver, Sender};
use thpkg_core::pack::{fnv1a64, path_id, NAMES_ID_KEY};
use thpkg_core::{crc32, ThpkgHeader, ThpkgTocEntry, THPKG_HEADER_SIZE, THPKG_TOC_ENTRY_SIZE};
use thps_extract::library::{build_package, inspect_disc, BuildResult, DiscSummary};
use thps_extract::pipeline::Options;

const DISC_EXTENSIONS: [&str; 4] = ["cue", "bin", "img", "iso"];

pub fn is_disc_file(p: &Path) -> bool {
    p.extension().and_then(|e| e.to_str()).is_some_and(|e| DISC_EXTENSIONS.iter().any(|d| d.eq_ignore_ascii_case(e)))
}

/// Where packages are written: `$XDG_DATA_HOME/thps-sandbox`, `~/.local/share/thps-sandbox` (Windows: under `%USERPROFILE%`), or `./packages`.
pub fn default_out_dir() -> PathBuf {
    if let Some(d) = std::env::var_os("XDG_DATA_HOME").filter(|v| !v.is_empty()) {
        return PathBuf::from(d).join("thps-sandbox");
    }
    if let Some(h) = std::env::var_os("HOME").or_else(|| std::env::var_os("USERPROFILE")) {
        return PathBuf::from(h).join(".local/share/thps-sandbox");
    }
    PathBuf::from("packages")
}

/// Finds the viewer: next to the launcher, in a CMake `build/engine` next to the source tree the launcher was built from, or in the working directory.
pub fn find_viewer() -> Option<PathBuf> {
    let mut c = Vec::new();
    if let Some(d) = std::env::current_exe().ok().and_then(|e| e.parent().map(Path::to_path_buf)) {
        for name in ["thps_viewer", "thps_viewer.exe"] {
            c.push(d.join(name));
            c.push(d.join("../../build/engine").join(name)); // target/release/ -> build/engine/
            c.push(d.join("../../../build/engine").join(name)); // target/<triple>/release/
        }
    }
    for rel in ["build/engine/thps_viewer", "build/engine/thps_viewer.exe", "thps_viewer"] {
        c.push(PathBuf::from(rel));
    }
    c.into_iter().find(|p| p.is_file())
}

/// `thps1` .. `thps4` for a package file of that name (the builder names a package after its game), else None.
pub fn game_of_package(p: &Path) -> Option<u32> {
    let s = p.file_stem()?.to_str()?;
    s.strip_prefix("thps")?.parse().ok().filter(|n| (1..=4).contains(n))
}

/// Lists playable levels in `pkg` by reading only its header, TOC, and `NAME` table (no full-file read).
/// Matches the viewer's `list_levels` convention (`<lvl>_g.psx` or `<lvl>.psx` + `_l.psx` + `_t.trg`),
/// preferring levels with a decodable `TRG2` trigger file when present.
pub fn list_package_levels(pkg: &Path) -> Vec<String> {
    let mut f = match std::fs::File::open(pkg) {
        Ok(f) => f,
        Err(_) => return Vec::new(),
    };
    let file_len = match f.metadata() {
        Ok(m) => m.len(),
        Err(_) => return Vec::new(),
    };
    let mut hdr_buf = [0u8; THPKG_HEADER_SIZE];
    if f.read_exact(&mut hdr_buf).is_err() {
        return Vec::new();
    }
    let hdr = match ThpkgHeader::parse(&hdr_buf) {
        Ok(h) => h,
        Err(_) => return Vec::new(),
    };
    let toc_bytes = match (hdr.toc_count as usize).checked_mul(THPKG_TOC_ENTRY_SIZE) {
        Some(n) if (hdr.toc_offset.checked_add(n as u64)).is_some_and(|end| end <= file_len) => n,
        _ => return Vec::new(),
    };
    if f.seek(SeekFrom::Start(hdr.toc_offset)).is_err() {
        return Vec::new();
    }
    let mut toc_raw = vec![0u8; toc_bytes];
    if f.read_exact(&mut toc_raw).is_err() {
        return Vec::new();
    }

    let mut toc: BTreeMap<u64, ThpkgTocEntry> = BTreeMap::new();
    for chunk in toc_raw.as_chunks::<THPKG_TOC_ENTRY_SIZE>().0 {
        let Ok(e) = ThpkgTocEntry::parse(chunk) else { return Vec::new() };
        toc.insert(e.id, e);
    }

    let Some(&names_entry) = toc.get(&fnv1a64(NAMES_ID_KEY)) else {
        return Vec::new();
    };
    let Ok(names_len) = usize::try_from(names_entry.size) else {
        return Vec::new();
    };
    if names_entry.offset.checked_add(names_entry.size).is_none_or(|end| end > file_len) {
        return Vec::new();
    }
    if f.seek(SeekFrom::Start(names_entry.offset)).is_err() {
        return Vec::new();
    }
    let mut names_raw = vec![0u8; names_len];
    if f.read_exact(&mut names_raw).is_err() || crc32(&names_raw) != names_entry.payload_crc32 {
        return Vec::new();
    }

    let psx4 = u32::from_le_bytes(*b"PSX4");
    let trg2 = u32::from_le_bytes(*b"TRG2");
    let names_text = String::from_utf8_lossy(&names_raw);
    let mut have: BTreeSet<String> = BTreeSet::new();
    let mut all_names: Vec<String> = Vec::new();
    for line in names_text.lines() {
        let l = line.to_ascii_lowercase();
        have.insert(l.clone());
        all_names.push(l);
    }

    let asset_type = |name: &str| toc.get(&path_id(name)).map(|e| e.asset_type);
    let mut levels: Vec<String> = Vec::new();
    for l in &all_names {
        if l.contains('/') || !l.ends_with(".psx") || asset_type(l) != Some(psx4) {
            continue;
        }
        let stem = &l[..l.len() - 4];
        if let Some(base) = stem.strip_suffix("_g") {
            if !base.is_empty() {
                levels.push(base.to_owned());
            }
        } else if have.contains(&format!("{stem}_l.psx")) && have.contains(&format!("{stem}_t.trg")) {
            levels.push(stem.to_owned());
        }
    }
    levels.sort();
    levels.dedup();

    let skateable: Vec<String> = levels.iter().filter(|l| asset_type(&format!("{l}_t.trg")) == Some(trg2)).cloned().collect();
    let mut out = if skateable.is_empty() { levels } else { skateable };
    if let Some(pos) = out.iter().position(|l| l == "skware") {
        out.insert(pos + 1, "warehouse+".to_owned());
    }
    out
}

/// Game modes offered in the launcher dropdown: `(cli_value, display_label)`.
/// Empty `cli_value` lets `thps_viewer` open its boot Game Mode Selector on startup.
pub const LAUNCHER_MODES: [(&str, &str); 6] = [
    ("", "Ask on boot"),
    ("none", "Classic (Free Skate)"),
    ("ghosts", "Ghosts"),
    ("paint", "Paint"),
    ("portal", "Portal"),
    ("powerwash", "Powerwash"),
];

/// Viewer arguments for playing `pkg`. Levels of THPS 2-4 take the skater tables from THPS 1's package when it sits in the same folder.
/// `extra` is split on spaces and appended (more viewer options, e.g. `--experiment paint`).
pub fn play_args(pkg: &Path, level: &str, extra: &str) -> Vec<OsString> {
    play_args_full(pkg, level, "", false, extra)
}

/// Same as [`play_args`], optionally enabling live gameplay video recording (`--record`).
pub fn play_args_with_record(pkg: &Path, level: &str, record: bool, extra: &str) -> Vec<OsString> {
    play_args_full(pkg, level, "", record, extra)
}

/// Same as [`play_args`], with optional game mode (`""` = boot selector, `"none"` = Classic, or experiment name) and video recording.
pub fn play_args_full(pkg: &Path, level: &str, mode: &str, record: bool, extra: &str) -> Vec<OsString> {
    let mut a: Vec<OsString> = vec![pkg.into()];
    let level = level.trim();
    if !level.is_empty() {
        a.push("--level".into());
        a.push(level.into());
    }
    a.push("--skate".into());
    if game_of_package(pkg).is_some_and(|g| g != 1) {
        let t1 = pkg.with_file_name("thps1.thpkg");
        if t1.is_file() {
            a.push("--tables".into());
            a.push(t1.into());
        }
    }
    let extra_tokens: Vec<&str> = extra.split_whitespace().collect();
    let mode = mode.trim();
    if !mode.is_empty() && !extra_tokens.contains(&"--experiment") && !extra_tokens.contains(&"--classic") {
        a.push("--experiment".into());
        a.push(mode.into());
    }
    if record && !extra_tokens.contains(&"--record") {
        a.push("--record".into());
    }
    a.extend(extra_tokens.into_iter().map(OsString::from));
    a
}

#[derive(Debug, Clone, PartialEq)]
pub enum Status {
    Idle,
    Building,
    Done { output: PathBuf, assets: usize, bytes: usize },
    Failed(String),
}

enum Event {
    Finished(Result<BuildResult, String>),
}

/// One disc, built on a worker thread. Call `poll` once per UI frame.
pub struct Session {
    pub disc: Option<PathBuf>,
    pub summary: Option<Result<DiscSummary, String>>,
    pub status: Status,
    pub out_dir: PathBuf,
    /// The music: the audio sectors of the `.STR` streams (no video). Off by default: the sandbox does not play it.
    pub audio_streams: bool,
    pub log: Vec<String>,
    tx: Sender<Event>,
    rx: Receiver<Event>,
}

impl Session {
    pub fn new(out_dir: PathBuf) -> Self {
        let (tx, rx) = channel();
        Session { disc: None, summary: None, status: Status::Idle, out_dir, audio_streams: false, log: Vec::new(), tx, rx }
    }

    pub fn busy(&self) -> bool {
        self.status == Status::Building
    }

    /// Picks a disc image or `.cue` (a `.bin` with a `.cue` beside it counts as that `.cue`). Ignored while building or for other file types.
    pub fn select(&mut self, path: PathBuf) -> bool {
        if self.busy() || !is_disc_file(&path) {
            return false;
        }
        let path = if path.extension().is_some_and(|e| e.eq_ignore_ascii_case("bin")) && path.with_extension("cue").exists() { path.with_extension("cue") } else { path };
        let summary = inspect_disc(&path);
        self.log.push(match &summary {
            Ok(s) => format!("{}: {}", path.display(), s.title),
            Err(e) => format!("{}: not readable ({e})", path.display()),
        });
        self.disc = Some(path);
        self.summary = Some(summary);
        self.status = Status::Idle;
        true
    }

    /// True when the picked disc is a game the builder knows.
    pub fn buildable(&self) -> bool {
        !self.busy() && self.summary.as_ref().is_some_and(|s| s.as_ref().is_ok_and(|s| s.game_id != 0))
    }

    /// Starts the build on a worker thread. False when there is nothing buildable.
    pub fn start(&mut self) -> bool {
        if !self.buildable() {
            return false;
        }
        let (path, out, tx) = (self.disc.clone().expect("buildable has a disc"), self.out_dir.clone(), self.tx.clone());
        let opts = Options { audio_streams: self.audio_streams, ..Options::default() };
        self.status = Status::Building;
        self.log.push(format!("building {} into {}", path.display(), out.display()));
        std::thread::spawn(move || {
            let _ = tx.send(Event::Finished(build_package(&path, &out, &opts)));
        });
        true
    }

    pub fn poll(&mut self) {
        while let Ok(Event::Finished(r)) = self.rx.try_recv() {
            match r {
                Ok(r) => {
                    self.log.push(format!("wrote {} ({} assets, {} bytes)", r.output.display(), r.assets, r.bytes));
                    for w in r.warnings.iter().take(20) {
                        self.log.push(format!("  warning: {w}"));
                    }
                    self.status = Status::Done { output: r.output, assets: r.assets, bytes: r.bytes };
                }
                Err(e) => {
                    self.log.push(format!("failed: {e}"));
                    self.status = Status::Failed(e);
                }
            }
        }
    }

    /// Game packages already in the output folder (`thps1.thpkg` .. `thps4.thpkg`), by name.
    pub fn library(&self) -> Vec<PathBuf> {
        let mut v: Vec<PathBuf> = std::fs::read_dir(&self.out_dir)
            .map(|rd| rd.flatten().map(|e| e.path()).filter(|p| p.extension().is_some_and(|e| e == "thpkg") && game_of_package(p).is_some()).collect())
            .unwrap_or_default();
        v.sort();
        v
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn disc_filter_and_selection() {
        assert!(is_disc_file(Path::new("A.CUE")) && is_disc_file(Path::new("x.iso")) && !is_disc_file(Path::new("notes.txt")));
        let mut s = Session::new(std::env::temp_dir().join("thps_launcher_test_none"));
        assert!(!s.select(PathBuf::from("readme.txt")));
        assert!(!s.buildable() && !s.start());
        assert!(s.select(PathBuf::from("/nonexistent/game.cue")));
        assert!(matches!(s.summary, Some(Err(_))));
        assert!(!s.buildable() && !s.start(), "an unreadable disc cannot be built");
        assert!(!s.busy());
    }

    #[test]
    fn package_names_and_play_args() {
        assert_eq!(game_of_package(Path::new("/x/thps3.thpkg")), Some(3));
        assert_eq!(game_of_package(Path::new("/x/spidey.thpkg")), None);
        assert_eq!(game_of_package(Path::new("/x/thps9.thpkg")), None);
        let dir = std::env::temp_dir().join(format!("thps_launcher_args_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let strs = |v: Vec<OsString>| v.into_iter().map(|s| s.to_string_lossy().into_owned()).collect::<Vec<_>>();
        let p1 = dir.join("thps1.thpkg");
        assert_eq!(strs(play_args(&p1, "warehouse", "")), [p1.to_string_lossy(), "--level".into(), "warehouse".into(), "--skate".into()]);
        assert_eq!(strs(play_args(&p1, "  ", "--experiment paint  --mute"))[1..], ["--skate", "--experiment", "paint", "--mute"]);
        assert_eq!(
            strs(play_args_with_record(&p1, "skware", true, "--experiment paint"))[1..],
            ["--level", "skware", "--skate", "--record", "--experiment", "paint"]
        );
        assert_eq!(
            strs(play_args_with_record(&p1, "skware", true, "--record clip.mp4"))[1..],
            ["--level", "skware", "--skate", "--record", "clip.mp4"],
            "does not duplicate --record when already in extra"
        );
        assert_eq!(
            strs(play_args_full(&p1, "skware", "powerwash", true, ""))[1..],
            ["--level", "skware", "--skate", "--experiment", "powerwash", "--record"]
        );
        assert_eq!(
            strs(play_args_full(&p1, "skware", "ghosts", false, "--experiment paint"))[1..],
            ["--level", "skware", "--skate", "--experiment", "paint"],
            "explicit --experiment in extra overrides launcher mode dropdown"
        );
        let p2 = dir.join("thps2.thpkg");
        assert!(!strs(play_args(&p2, "hangar", "")).contains(&"--tables".to_string()), "no THPS 1 package, no tables argument");
        std::fs::write(&p1, b"x").unwrap();
        let a = strs(play_args(&p2, "hangar", ""));
        let i = a.iter().position(|x| x == "--tables").expect("tables argument");
        assert_eq!(a[i + 1], p1.to_string_lossy());
        std::fs::write(dir.join("notes.txt"), b"x").unwrap();
        std::fs::write(dir.join("spidey.thpkg"), b"x").unwrap();
        let mut s = Session::new(dir.clone());
        assert_eq!(s.library(), vec![p1.clone()], "only thps1..4 packages are listed");
        s.out_dir = dir.join("missing");
        assert!(s.library().is_empty());
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn list_levels_from_synthetic_package() {
        use thpkg_core::pack::PackBuilder;

        let dir = std::env::temp_dir().join(format!("thps_launcher_levels_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let pkg = dir.join("thps1.thpkg");

        let mut pb = PackBuilder::new(1);
        pb.add("skware.psx", *b"PSX4", b"g".to_vec()).unwrap();
        pb.add("skware_l.psx", *b"PSX4", b"l".to_vec()).unwrap();
        pb.add("skware_t.trg", *b"TRG2", b"t".to_vec()).unwrap();
        pb.add("skhan_g.psx", *b"PSX4", b"g".to_vec()).unwrap();
        pb.add("skhan_t.trg", *b"TRG2", b"t".to_vec()).unwrap();
        pb.add("nottrg_g.psx", *b"PSX4", b"g".to_vec()).unwrap();
        pb.add("hawk.psx", *b"PSX4", b"c".to_vec()).unwrap();
        pb.add("sub/nested_g.psx", *b"PSX4", b"n".to_vec()).unwrap();
        std::fs::write(&pkg, pb.finish().unwrap()).unwrap();

        assert_eq!(list_package_levels(&pkg), vec!["skhan".to_string(), "skware".to_string(), "warehouse+".to_string()]);
        assert!(list_package_levels(&dir.join("missing.thpkg")).is_empty());

        std::fs::remove_dir_all(&dir).unwrap();
    }
}
