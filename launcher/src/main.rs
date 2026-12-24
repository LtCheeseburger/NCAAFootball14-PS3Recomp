#![windows_subsystem = "windows"]
use eframe::egui::{self, Color32, RichText, Vec2};
use std::{
    env, fs,
    os::windows::process::CommandExt,
    path::{Path, PathBuf},
    process::{Child, Command},
    time::Duration,
};

struct Launcher {
    root: PathBuf,
    disc: String,
    build: String,
    log: bool,
    debug: bool,
    status: String,
    child: Option<Child>,
    art: egui::TextureHandle,
}

fn project() -> Option<PathBuf> {
    [env::current_exe().ok(), env::current_dir().ok()]
        .into_iter()
        .flatten()
        .find_map(|p| {
            p.ancestors()
                .find(|d| d.join("tools/run_game.bat").is_file())
                .map(Path::to_owned)
        })
}

impl Launcher {
    fn start(&mut self) -> Result<(), String> {
        let disc = Path::new(self.disc.trim());
        let build = Path::new(self.build.trim());
        for (file, msg) in [
            (
                disc.join("PS3_GAME/USRDIR"),
                "Select the disc folder containing PS3_GAME.",
            ),
            (
                build.join("ncaa14.exe"),
                "Select the folder containing ncaa14.exe.",
            ),
            (
                self.root.join("inputs/EBOOT.ELF"),
                "Missing inputs/EBOOT.ELF.",
            ),
        ] {
            if !file.is_absolute() || !file.exists() {
                return Err(msg.into());
            }
        }
        let mut cmd = Command::new(env::var_os("COMSPEC").unwrap_or_else(|| "cmd.exe".into()));
        cmd.current_dir(&self.root)
            .args(["/d", "/v:off", "/c", r"tools\run_game.bat"])
            .creation_flags(0x08000000)
            .env("NCAA14_DISC", disc)
            .env("NCAA_BUILD", build)
            .env("NCAA_ELF", self.root.join("inputs/EBOOT.ELF"))
            .env_remove("NCAA_LAUNCHER")
            .env("NCAA_DEBUG_LOG", if self.debug { "1" } else { "0" })
            .env("GCM_SEMA_ACQUIRE", "1")
            .env_remove("FRAME_LOG");
        let dir = self.root.join("build");
        fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        if self.log {
            cmd.env("FRAME_LOG", dir.join("launcher-frames.csv"));
        }
        if self.debug {
            let file =
                fs::File::create(dir.join("launcher-debug.log")).map_err(|e| e.to_string())?;
            cmd.stdout(file.try_clone().map_err(|e| e.to_string())?)
                .stderr(file);
        }
        self.child = Some(cmd.spawn().map_err(|e| e.to_string())?);
        self.status = "Game running".into();
        if fs::write(
            dir.join("launcher-paths.txt"),
            format!("{}\n{}", self.disc, self.build),
        )
        .is_err()
        {
            self.status.push_str(" · Could not save paths");
        }
        Ok(())
    }
}
impl eframe::App for Launcher {
    fn update(&mut self, ctx: &egui::Context, _: &mut eframe::Frame) {
        if let Some(child) = self.child.as_mut() {
            match child.try_wait() {
                Ok(Some(code)) => {
                    self.status = format!("Game closed ({code})");
                    self.child = None;
                }
                Ok(None) => ctx.request_repaint_after(Duration::from_millis(750)),
                Err(e) => self.status = e.to_string(),
            }
        }
        egui::CentralPanel::default()
            .frame(egui::Frame::NONE)
            .show(ctx, |ui| {
                let rect = ui.max_rect();
                let w = (rect.width() * 0.43).max(355.);
                ui.painter().image(
                    self.art.id(),
                    rect,
                    egui::Rect::from_min_max(egui::pos2(0., 0.), egui::pos2(1., 1.)),
                    Color32::WHITE,
                );
                let mut panel = rect;
                panel.set_width(w);
                ui.painter().rect_filled(
                    panel,
                    0.,
                    Color32::from_rgba_unmultiplied(3, 12, 25, 185),
                );
                let gold = Color32::from_rgb(255, 190, 67);
                ui.scope_builder(egui::UiBuilder::new().max_rect(panel.shrink(32.)), |ui| {
                    ui.visuals_mut().override_text_color = Some(Color32::WHITE);
                    ui.spacing_mut().item_spacing.y = 9.;
                    ui.label(RichText::new("PC   /   RECOMPILATION").color(gold).strong());
                    ui.label(RichText::new("NCAA Football 14").size(32.).strong());
                    ui.label("Original timing   ·   Direct3D 12");
                    ui.add_space(14.);
                    ui.add_enabled_ui(self.child.is_none(), |ui| {
                        ui.label("Disc folder");
                        ui.add(
                            egui::TextEdit::singleline(&mut self.disc).desired_width(f32::INFINITY),
                        );
                        ui.label("Game build folder");
                        ui.add(
                            egui::TextEdit::singleline(&mut self.build)
                                .desired_width(f32::INFINITY),
                        );
                        ui.add_space(6.);
                        ui.checkbox(&mut self.log, "Record frame times");
                        ui.checkbox(&mut self.debug, "Write diagnostic log");
                        ui.add_space(12.);
                        if ui
                            .add_sized(
                                [ui.available_width(), 48.],
                                egui::Button::new(
                                    RichText::new("PLAY")
                                        .strong()
                                        .size(20.)
                                        .color(Color32::BLACK),
                                )
                                .fill(gold),
                            )
                            .clicked()
                        {
                            if let Err(e) = self.start() {
                                self.status = e;
                            }
                        }
                    });
                    ui.label(&self.status);
                });
            });
    }
}
fn main() -> eframe::Result {
    let opts = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size(Vec2::new(1088., 612.))
            .with_min_inner_size(Vec2::new(850., 540.)),
        ..Default::default()
    };
    eframe::run_native(
        "NCAA Football 14",
        opts,
        Box::new(|cc| {
            let root = project().ok_or("Place the launcher inside the project folder.")?;
            let saved =
                fs::read_to_string(root.join("build/launcher-paths.txt")).unwrap_or_default();
            let mut lines = saved.lines();
            let disc =
                env::var("NCAA14_DISC").unwrap_or_else(|_| lines.next().unwrap_or_default().into());
            let default = root.join("build/game");
            let build = env::var("NCAA_BUILD").unwrap_or_else(|_| {
                saved
                    .lines()
                    .nth(1)
                    .unwrap_or(&default.to_string_lossy())
                    .into()
            });
            let img = image::load_from_memory(include_bytes!("../assets/tunnel.png"))?.to_rgba8();
            let pixels = egui::ColorImage::from_rgba_unmultiplied(
                [img.width() as usize, img.height() as usize],
                &img,
            );
            let art = cc
                .egui_ctx
                .load_texture("stadium", pixels, Default::default());
            Ok(Box::new(Launcher {
                root,
                disc,
                build,
                art,
                log: false,
                debug: false,
                status: String::new(),
                child: None,
            }))
        }),
    )
}
