//! THPS sandbox launcher: pick your own disc image, press Build, press Play. Nothing is downloaded and nothing leaves this computer.

use eframe::egui;
use std::path::PathBuf;
use thps_launcher::{default_out_dir, find_viewer, list_package_levels, play_args_full, Session, Status, LAUNCHER_MODES};

struct App {
    s: Session,
    viewer: String,
    level: String,
    levels: Vec<String>,
    levels_for: Option<PathBuf>,
    mode: String,
    record: bool,
    extra: String,
    chosen: Option<PathBuf>,
    play_error: Option<String>,
}

impl App {
    fn new() -> Self {
        App {
            s: Session::new(default_out_dir()),
            viewer: find_viewer().map(|p| p.display().to_string()).unwrap_or_else(|| "thps_viewer".into()),
            level: "warehouse".into(),
            levels: Vec::new(),
            levels_for: None,
            mode: String::new(),
            record: false,
            extra: String::new(),
            chosen: None,
            play_error: None,
        }
    }

    fn refresh_levels(&mut self) {
        if self.levels_for == self.chosen {
            return;
        }
        self.levels_for = self.chosen.clone();
        self.levels = self.chosen.as_deref().map(list_package_levels).unwrap_or_default();
        if !self.levels.is_empty() && !self.levels.iter().any(|l| l == &self.level) {
            if self.levels.iter().any(|l| l == "skware") {
                self.level = "skware".into();
            } else {
                self.level = self.levels[0].clone();
            }
        }
    }

    fn play(&mut self, pkg: &std::path::Path) {
        self.play_error = None;
        if let Err(e) = std::process::Command::new(&self.viewer)
            .args(play_args_full(pkg, &self.level, &self.mode, self.record, &self.extra))
            .spawn()
        {
            self.play_error = Some(format!("cannot start {}: {e}", self.viewer));
        }
    }

    fn ui_contents(&mut self, ui: &mut egui::Ui) {
        self.s.poll();
        let dropped: Vec<PathBuf> = ui.ctx().input(|i| i.raw.dropped_files.iter().map(|f| f.path().to_path_buf()).collect());
        if let Some(p) = dropped.into_iter().next() {
            self.s.select(p);
        }
        if self.s.busy() {
            self.levels_for = None;
            ui.ctx().request_repaint_after(std::time::Duration::from_millis(100));
        }

        ui.heading("THPS sandbox");
        ui.label("1. Pick your own disc image (.cue, .bin, .img, .iso).  2. Build.  3. Play.  Packages are made on this computer; nothing is downloaded.");
        ui.weak("THPS 1 is the one to start with: the skater physics always comes from it.");
        ui.separator();

        ui.horizontal(|ui| {
            if ui.add_enabled(!self.s.busy(), egui::Button::new("Select disc…")).clicked() {
                if let Some(f) = rfd::FileDialog::new().add_filter("Disc images", &["cue", "bin", "img", "iso"]).pick_file() {
                    self.s.select(f);
                }
            }
            ui.label("or drop a disc file here");
        });
        match (&self.s.disc, &self.s.summary) {
            (Some(p), Some(Ok(sm))) => {
                ui.label(format!("{}  ({})", sm.title, p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default())).on_hover_text(p.display().to_string());
                if sm.game_id == 0 {
                    ui.colored_label(egui::Color32::YELLOW, "Not a supported game.");
                }
            }
            (Some(_), Some(Err(e))) => {
                ui.colored_label(egui::Color32::LIGHT_RED, format!("Unreadable: {e}"));
            }
            _ => {
                ui.weak("No disc selected.");
            }
        }

        ui.add_space(6.0);
        ui.horizontal(|ui| {
            ui.label("Package folder:");
            let mut t = self.s.out_dir.display().to_string();
            if ui.text_edit_singleline(&mut t).changed() {
                self.s.out_dir = PathBuf::from(t);
            }
            if ui.add_enabled(!self.s.busy(), egui::Button::new("Browse…")).clicked() {
                if let Some(d) = rfd::FileDialog::new().pick_folder() {
                    self.s.out_dir = d;
                }
            }
        });
        ui.checkbox(&mut self.s.audio_streams, "Include the music (the sandbox does not play it; adds 35 to 200 MB)");

        ui.add_space(6.0);
        ui.horizontal(|ui| {
            if ui.add_enabled(self.s.buildable(), egui::Button::new("Build")).clicked() {
                self.s.start();
            }
            match &self.s.status {
                Status::Idle => {}
                Status::Building => {
                    ui.spinner();
                    ui.label("Building… (a minute or two)");
                }
                Status::Done { assets, bytes, .. } => {
                    ui.colored_label(egui::Color32::LIGHT_GREEN, format!("Done: {assets} assets, {:.1} MB", *bytes as f64 / 1_048_576.0));
                }
                Status::Failed(e) => {
                    ui.colored_label(egui::Color32::LIGHT_RED, format!("Failed: {e}"));
                }
            }
        });

        ui.separator();
        ui.strong("Play");
        let lib = self.s.library();
        if lib.is_empty() {
            ui.weak("No package built yet in the folder above.");
        } else {
            if self.chosen.as_ref().is_none_or(|c| !lib.contains(c)) {
                self.chosen = if let Status::Done { output, .. } = &self.s.status { lib.iter().find(|p| *p == output).cloned() } else { None }.or_else(|| lib.first().cloned());
            }
            self.refresh_levels();
            ui.horizontal(|ui| {
                ui.label("Package:");
                let cur = self.chosen.as_ref().and_then(|p| p.file_name()).map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
                egui::ComboBox::from_id_salt("pkg").selected_text(cur).show_ui(ui, |ui| {
                    for p in &lib {
                        let name = p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
                        ui.selectable_value(&mut self.chosen, Some(p.clone()), name);
                    }
                });
                ui.label("Level:");
                if self.levels.is_empty() {
                    ui.add(egui::TextEdit::singleline(&mut self.level).desired_width(110.0)).on_hover_text("warehouse, school, ... (thps_viewer --list-levels lists them)");
                } else {
                    fn level_label(lvl: &str) -> &str {
                        if lvl == "warehouse+" { "Warehouse +" } else { lvl }
                    }
                    egui::ComboBox::from_id_salt("lvl").selected_text(level_label(&self.level)).show_ui(ui, |ui| {
                        for lvl in &self.levels {
                            ui.selectable_value(&mut self.level, lvl.clone(), level_label(lvl));
                        }
                    });
                }
                ui.label("Mode:");
                let mode_label = LAUNCHER_MODES.iter().find(|(k, _)| *k == self.mode).map(|(_, l)| *l).unwrap_or("Ask on boot");
                egui::ComboBox::from_id_salt("mode").selected_text(mode_label).show_ui(ui, |ui| {
                    for &(val, label) in &LAUNCHER_MODES {
                        ui.selectable_value(&mut self.mode, val.to_string(), label);
                    }
                });
            });
            ui.checkbox(&mut self.record, "Record gameplay video on start (saved to ~/Videos; F9 or Start menu toggles in-game)");
            ui.horizontal(|ui| {
                ui.label("Extra options:");
                ui.add(egui::TextEdit::singleline(&mut self.extra).desired_width(260.0)).on_hover_text("e.g. --experiment paint   --no-help   --mute");
            });
        }
        ui.horizontal(|ui| {
            ui.label("Viewer:");
            ui.text_edit_singleline(&mut self.viewer);
        });
        if ui.add_enabled(self.chosen.is_some() && !self.s.busy(), egui::Button::new("Play")).clicked() {
            if let Some(p) = self.chosen.clone() {
                self.play(&p);
            }
        }
        if let Some(e) = &self.play_error {
            ui.colored_label(egui::Color32::LIGHT_RED, e);
            ui.weak("Build the viewer first: cmake -S . -B build && cmake --build build");
        }
        ui.weak("In the game: arrows or WASD move, Space jump, Z grind, X flip, C grab, Q/E spin, R respawn, Tab camera, F9 record, Esc / Start opens menu.");

        ui.separator();
        egui::ScrollArea::vertical().stick_to_bottom(true).max_height(120.0).show(ui, |ui| {
            for l in &self.s.log {
                ui.monospace(l);
            }
        });
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        egui::CentralPanel::default().show(ui, |ui| self.ui_contents(ui));
    }
}

fn main() -> eframe::Result {
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default().with_inner_size([700.0, 520.0]).with_drag_and_drop(true),
        ..Default::default()
    };
    eframe::run_native("THPS sandbox", options, Box::new(|_cc| Ok(Box::new(App::new()))))
}
