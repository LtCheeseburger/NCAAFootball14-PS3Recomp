//! The setup program and launcher. It holds no game code: it makes game.dll
//! from the player's own copy (tools/setup_game.py), then starts the game.
#![windows_subsystem = "windows"]
mod saves;
use eframe::egui::{self, Color32, RichText, Vec2};
use std::{
    env, fs,
    io::{BufRead, BufReader, Write},
    os::windows::process::CommandExt,
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::mpsc::{channel, Receiver},
    time::Duration,
};

const NO_WINDOW: u32 = 0x0800_0000;
const GOLD: Color32 = Color32::from_rgb(255, 190, 67);
const GREY: Color32 = Color32::from_rgb(176, 188, 204);
const RED: Color32 = Color32::from_rgb(255, 128, 112);

#[derive(Default)]
struct Setup {
    step: String,
    part: f32,
    left: i64,
    lines: Vec<String>,
    failed: Option<String>,
    done: bool,
}

/// The picture options: variable, name, hint, choices (value, name). The first choice is the original PS3 picture.
/// run_game.bat reads them from run\picture.txt.
type Choices = &'static [(&'static str, &'static str)];
const PICTURE: [(&str, &str, &str, Choices); 8] = [
    ("RSX_SCALE", "Resolution", "",
        &[("1", "720p (original)"), ("1080p", "1080p"), ("1440p", "1440p"), ("2160p", "4K")]),
    ("RSX_UPSCALE", "Upscaling", "for a window larger than that",
        &[("cubic", "Standard"), ("fsr", "FSR 1 (sharper)")]),
    ("RSX_AA", "Edge smoothing", "SMAA keeps more detail",
        &[("off", "Off (original)"), ("fxaa", "FXAA"), ("smaa", "SMAA")]),
    ("RSX_ANISO", "Distant turf", "sharper far down the field",
        &[("1", "Original"), ("16", "16x")]),
    ("RSX_SHADOWS", "Shadows", "sharper shadow outlines",
        &[("1", "Original"), ("2", "2x"), ("4", "4x")]),
    ("RSX_GRASS", "Grass", "3D blades show in close-ups",
        &[("off", "Off (original)"), ("turf", "Better turf"), ("on", "Turf and 3D blades")]),
    ("RSX_HDR", "HDR", "HDR must be on in Windows",
        &[("off", "Off (original)"), ("on", "On")]),
    ("RSX_FPS", "Frame rate", "pictures in between, same game speed",
        &[("0", "Original"), ("display", "Display's rate"), ("max", "Uncapped")]),
];
/// The sliders: variable, name, hint, lowest, highest, the original.
const LEVELS: [(&str, &str, &str, u32, u32, u32); 10] = [
    ("RSX_SHARPEN", "Sharpening", "0 is off", 0, 100, 0),
    ("RSX_AO", "Contact shadows", "shade at feet and arms, 0 is off", 0, 100, 0),
    ("RSX_VOLUMETRIC", "Light beams", "from the lamps and the sun, 0 is off", 0, 100, 0),
    ("RSX_BLOOM", "Glow", "the haze around stadium lights", 0, 100, 100),
    ("RSX_GLARE", "Light flares", "the stars on the lamps", 0, 100, 100),
    ("RSX_DOF", "Background blur", "in cutscenes and close-ups", 0, 100, 100),
    ("RSX_BRIGHTNESS", "Brightness", "", 50, 150, 100),
    ("RSX_CONTRAST", "Contrast", "", 50, 150, 100),
    ("RSX_SATURATION", "Color", "", 50, 150, 100),
    ("RSX_HDR_WHITE", "HDR white", "the score bar's, in nits", 80, 500, 200),
];

#[derive(Clone, Debug, PartialEq)]
struct Picture {
    chosen: [usize; PICTURE.len()],
    level: [u32; LEVELS.len()],
}

impl Default for Picture {
    fn default() -> Picture { Picture { chosen: [0; PICTURE.len()], level: LEVELS.map(|l| l.5) } }
}

impl Picture {
    /// Anything not understood stays at the original.
    fn read(text: &str) -> Picture {
        let mut p = Picture::default();
        for (name, value) in text.lines().filter_map(|l| l.trim().split_once('=')) {
            for (i, (var, _, _, all)) in PICTURE.iter().enumerate() {
                if *var == name { p.chosen[i] = all.iter().position(|c| c.0 == value).unwrap_or(0); }
            }
            for (i, (var, _, _, lo, hi, original)) in LEVELS.iter().enumerate() {
                if *var == name { p.level[i] = value.parse().map_or(*original, |v: u32| v.clamp(*lo, *hi)); }
            }
        }
        p
    }

    fn text(&self) -> String {
        let choices = PICTURE.iter().zip(self.chosen).map(|((var, _, _, all), i)| format!("{var}={}\n", all[i].0));
        choices.chain(LEVELS.iter().zip(self.level).map(|(l, v)| format!("{}={v}\n", l.0))).collect()
    }
}

/// What the saves screen shows. `open`: the save whose older versions are listed.
struct Saves {
    live: Vec<saves::Save>,
    kept: Vec<saves::Kept>,
    open: Option<String>,
}

struct Launcher {
    root: PathBuf,
    disc: String,
    elf: String,
    update: String,
    ready: bool,
    status: String,
    problems: Vec<String>,
    game: Option<Child>,
    setup: Option<(Child, Receiver<String>, Setup)>,
    home: PathBuf,         // the folder of the saves
    saves: Option<Saves>,  // the saves screen, while it is open
    picture: Picture,
    picture_open: bool,
    backdrop: egui::TextureHandle,
    logo: egui::TextureHandle,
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

/// What a person picks is often one folder too high or too low.
fn disc_folder(p: PathBuf) -> PathBuf {
    if p.join("PS3_GAME").is_dir() {
        return p;
    }
    for up in p.ancestors().skip(1).take(3) {
        if up.join("PS3_GAME").is_dir() {
            return up.to_owned();
        }
    }
    p
}

fn update_folder(p: PathBuf) -> PathBuf {
    for sub in ["", "BLUS31159", "game/BLUS31159", "dev_hdd0/game/BLUS31159"] {
        let d = if sub.is_empty() { p.clone() } else { p.join(sub) };
        if d.join("USRDIR").is_dir() && d.join("PARAM.SFO").is_file() {
            return d;
        }
    }
    match p.parent() {
        Some(up) if p.ends_with("USRDIR") => up.to_owned(),
        _ => p,
    }
}

fn minutes(s: i64) -> String {
    match s {
        i64::MIN..=-1 => String::new(),
        0..=89 => "about a minute left".into(),
        _ => format!("about {} minutes left", (s + 30) / 60),
    }
}

impl Launcher {
    fn python(&self) -> PathBuf {
        let own = self.root.join("python/python.exe");
        if own.is_file() { own } else { "python".into() }
    }

    /// game.dll is there and was made for this release and for a processor like this one.
    fn check_ready(&mut self) {
        let read = |n: &str| fs::read_to_string(self.root.join(n)).map(|s| s.trim().to_owned()).ok();
        let made = read("game.dll.txt").unwrap_or_default();
        let (recipe, cpu) = made.split_once(' ').unwrap_or((&made, ""));
        let wanted = read("recipe.txt");
        self.ready = self.root.join("game.dll").is_file()
            && (wanted.is_none() || wanted.as_deref() == Some(recipe))
            && (cpu != "avx2" || (is_x86_feature_detected!("avx2") && is_x86_feature_detected!("fma")));
    }

    fn save_paths(&self) {
        let dir = self.root.join("run");
        let _ = fs::create_dir_all(&dir);
        let _ = fs::write(dir.join("launcher.txt"), format!("{}\n{}\n{}\n", self.disc, self.elf, self.update));
    }

    fn command(&self, program: PathBuf) -> Command {
        let mut c = Command::new(program);
        c.current_dir(&self.root)
            .creation_flags(NO_WINDOW)
            .env("NCAA14_DISC", self.disc.trim())
            .env("NCAA14_GAME", self.update.trim())
            .env("NCAA_ELF", self.elf.trim())
            .env("PS3_GAMEDATA_ROOT", &self.home)
            .env("PYTHONUTF8", "1");
        c
    }

    fn start_setup(&mut self) {
        self.save_paths();
        self.problems.clear();
        for (value, what) in [
            (&self.disc, "Choose the disc folder first."),
            (&self.elf, "Choose the decrypted EBOOT.ELF first."),
            (&self.update, "Choose the update folder first."),
        ] {
            if value.trim().is_empty() || !Path::new(value.trim()).exists() {
                self.status = what.into();
                return;
            }
        }
        let _ = fs::create_dir_all(self.root.join("build"));
        let mut log = fs::File::create(self.root.join("build/setup.log")).ok();
        let child = self
            .command(self.python())
            .args(["-I", "-u", r"tools\setup_game.py"])
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn();
        let mut child = match child {
            Ok(c) => c,
            Err(e) => {
                self.status = format!("Setup could not start: {e}");
                return;
            }
        };
        let (tx, rx) = channel();
        let (out, err) = (child.stdout.take().unwrap(), child.stderr.take().unwrap());
        let tx2 = tx.clone();
        std::thread::spawn(move || {
            for l in BufReader::new(err).lines().map_while(Result::ok) {
                if tx2.send(l).is_err() { break; }
            }
        });
        std::thread::spawn(move || {
            for l in BufReader::new(out).lines().map_while(Result::ok) {
                if let Some(f) = log.as_mut() { let _ = writeln!(f, "{l}"); }
                if tx.send(l).is_err() { break; }
            }
        });
        self.status.clear();
        self.setup = Some((child, rx, Setup { left: -1, step: "Starting".into(), ..Default::default() }));
    }

    /// Setup starts a compiler per processor core: end the whole tree.
    fn stop_setup(&mut self) {
        if let Some((mut child, _, _)) = self.setup.take() {
            let _ = Command::new("taskkill")
                .args(["/T", "/F", "/PID", &child.id().to_string()])
                .creation_flags(NO_WINDOW)
                .status();
            let _ = child.wait();
            self.status = "Setup stopped. It continues where it was when you start it again.".into();
        }
    }

    fn poll_setup(&mut self) {
        let Some((child, rx, s)) = self.setup.as_mut() else { return };
        let take = |l: String, s: &mut Setup| {
            if let Some(t) = l.strip_prefix("@step ") { s.step = t.into(); s.left = -1; }
            else if let Some(t) = l.strip_prefix("@progress ") {
                let mut n = t.split(' ').filter_map(|x| x.parse::<i64>().ok());
                s.part = n.next().unwrap_or(0) as f32 / 1000.;
                s.left = n.next().unwrap_or(-1);
            }
            else if let Some(t) = l.strip_prefix("@failed ") { s.failed = Some(t.into()); }
            else if l == "@done" { s.done = true; }
            else if !l.trim().is_empty() { s.lines.push(l); }
        };
        while let Ok(l) = rx.try_recv() { take(l, s); }
        if let Ok(Some(code)) = child.try_wait() {
            while let Ok(l) = rx.recv_timeout(Duration::from_millis(200)) { take(l, s); }
            if s.done {
                self.status = "Setup is complete.".into();
            } else {
                self.status = s.failed.clone().unwrap_or(format!("Setup ended early ({code})."));
                let bad: Vec<String> = s.lines.iter()
                    .filter(|l| l.contains("  BAD ") || l.contains("Fix: "))
                    .map(|l| l.replace("  BAD  ", "").trim().to_owned()).collect();
                self.problems = if bad.is_empty() { s.lines.iter().rev().take(8).rev().cloned().collect() } else { bad };
            }
            self.setup = None;
            self.check_ready();
        }
    }

    fn play(&mut self) {
        self.save_paths();
        let shell = env::var_os("COMSPEC").unwrap_or_else(|| "cmd.exe".into());
        let _ = fs::create_dir_all(self.root.join("run"));
        let mut cmd = self.command(shell.into());
        cmd.args(["/d", "/v:off", "/c", r"tools\run_game.bat"]).stdin(Stdio::null());
        match fs::File::create(self.root.join("run/last-start.log")) {
            Ok(f) => {
                if let Ok(g) = f.try_clone() { cmd.stdout(g); }
                cmd.stderr(f);
            }
            Err(_) => { cmd.stdout(Stdio::null()).stderr(Stdio::null()); }
        }
        match cmd.spawn() {
            Ok(c) => { self.game = Some(c); self.status = "The game is running.".into(); self.problems.clear(); }
            Err(e) => self.status = format!("The game could not start: {e}"),
        }
    }

    fn list_saves(&mut self, open: Option<String>) {
        let root = saves::root(&self.home);
        self.saves = Some(Saves { live: saves::live(&root), kept: saves::list(&root), open });
    }

    fn saves_screen(&mut self, ui: &mut egui::Ui, busy: bool) {
        let Some(now) = self.saves.take() else { return };
        let root = saves::root(&self.home);
        let Saves { live, kept, mut open } = now;
        let mut said: Option<Vec<Result<String, String>>> = None;
        let mut back = false;
        let one = |r: std::io::Result<()>, ok: String, name: &str| vec![r.map(|()| ok).map_err(|e| format!("{name}: {e}"))];
        let note = |ui: &mut egui::Ui, t: &str| { ui.label(RichText::new(t).small().color(GREY)); };
        let title = open.as_deref().map_or("Saves".to_owned(), |n| format!("Older versions of {}", saves::label(n)));
        ui.label(RichText::new(title).strong().size(19.));
        note(ui, if open.is_some() { "Restore puts a version back. The save you have now is kept too, so you can change your mind." }
            else { "Every save keeps its last 10 versions and one per day for 14 days. A damaged save is replaced by its newest good version when the game starts." });
        if busy { ui.label(RichText::new("Close the game to change saves.").color(GOLD)); }
        let room = (ui.available_height() - 118.).max(80.);
        egui::ScrollArea::vertical().max_height(room).auto_shrink([false, true]).show(ui, |ui| {
            let old = |ui: &mut egui::Ui, k: &saves::Kept, named: bool| {
                ui.horizontal(|ui| {
                    let go = ui.add_enabled(!busy, egui::Button::new("Restore")).clicked();
                    if named { ui.label(RichText::new(saves::label(&k.name)).strong()); }
                    ui.label(RichText::new(format!("saved {}", saves::when(k.saved))).color(GREY));
                    go
                }).inner.then(|| one(saves::restore(&root, k), format!("{}, saved {}, is back.", saves::label(&k.name), saves::when(k.saved)), &saves::label(&k.name)))
            };
            if let Some(name) = open.clone() {
                for k in kept.iter().filter(|k| !k.deleted && k.name == name) { said = old(ui, k, false).or(said.take()); }
                return;
            }
            if live.is_empty() { ui.label("There are none yet."); }
            for s in &live {
                let (name, older) = (saves::label(&s.name), kept.iter().filter(|k| !k.deleted && k.name == s.name).count());
                ui.horizontal(|ui| {
                    if ui.add_enabled(older > 0, egui::Button::new(format!("Versions ({older})"))).clicked() { open = Some(s.name.clone()); }
                    if ui.add_enabled(!busy, egui::Button::new("Delete")).clicked() {
                        said = Some(one(saves::delete(&root, &s.name), format!("{name} is deleted. It is still in the list below."), &name));
                    }
                    ui.label(RichText::new(&name).strong());
                    ui.label(RichText::new(format!("{}, {}", saves::ago(s.saved), saves::size(s.size))).color(GREY));
                });
                if let Some(p) = &s.problem { ui.label(RichText::new(format!("{name}: {p}")).small().color(RED)); }
            }
            if kept.iter().any(|k| k.deleted) { ui.add_space(6.); ui.label(RichText::new("Deleted or replaced").strong()); }
            for k in kept.iter().filter(|k| k.deleted) { said = old(ui, k, true).or(said.take()); }
        });
        ui.horizontal(|ui| {
            if ui.button("Back").clicked() { if open.is_some() { open = None } else { back = true } }
            if open.is_some() { return; }
            if ui.add_enabled(!busy, egui::Button::new("Bring saves in…")).on_hover_text("From RPCS3, an older release, or a copy: choose its folder").clicked() {
                if let Some(p) = folder("The folder of RPCS3, of an older release, or of a save", "") { said = Some(saves::bring_in(&root, &p)); }
            }
            if ui.add_enabled(!live.is_empty(), egui::Button::new("Copy all to…")).clicked() {
                if let Some(p) = folder("Where to put a copy of every save", "") {
                    said = Some(vec![saves::copy_out(&root, &p).map(|(n, to)| format!("{n} saves were copied to {}.", to.display())).map_err(|e| format!("The saves could not be copied: {e}"))]);
                }
            }
            if ui.button("Open folder").clicked() {
                let _ = fs::create_dir_all(&root);
                let _ = Command::new("explorer.exe").arg(root.as_os_str().to_string_lossy().replace('/', "\\")).spawn();
            }
        });
        if !self.status.is_empty() { ui.label(&self.status); }
        for p in &self.problems { ui.label(RichText::new(p).small().color(RED)); }
        if let Some(said) = said {
            let (good, bad): (Vec<_>, Vec<_>) = said.into_iter().partition(Result::is_ok);
            self.status = good.into_iter().flatten().collect::<Vec<_>>().join(" ");
            self.problems = bad.into_iter().filter_map(Result::err).collect();
            self.list_saves(open);
        } else if back {
            self.status.clear();
            self.problems.clear();
        } else {
            self.saves = Some(Saves { live, kept, open });
        }
    }

    fn picture_screen(&mut self, ui: &mut egui::Ui, busy: bool) {
        let before = self.picture.clone();
        let note = |ui: &mut egui::Ui, t: &str| { ui.label(RichText::new(t).small().color(GREY)); };
        let mark = |on: bool, t: &str| {
            let b = egui::Button::new(if on { RichText::new(t).strong().color(Color32::BLACK) } else { RichText::new(t) });
            if on { b.fill(GOLD) } else { b }
        };
        ui.label(RichText::new("Picture").strong().size(19.));
        note(ui, "Changes take effect the next time you press PLAY. Drag or maximize the game's window to see a higher resolution.");
        note(ui, "If the game slows down, choose a lower one. One larger than the window makes edges smoother.");
        if busy { ui.label(RichText::new("The game keeps its picture until you start it again.").color(GOLD)); }
        ui.spacing_mut().scroll = egui::style::ScrollStyle::solid();
        egui::ScrollArea::vertical().max_height((ui.available_height() - 62.).max(60.)).auto_shrink([false, true]).show(ui, |ui| {
            egui::Grid::new("picture").num_columns(3).spacing([12., 5.]).show(ui, |ui| {
                for (i, (_, name, hint, all)) in PICTURE.iter().enumerate() {
                    ui.label(RichText::new(*name).strong());
                    ui.horizontal(|ui| {
                        for (n, (_, choice)) in all.iter().enumerate() {
                            if ui.add(mark(self.picture.chosen[i] == n, choice)).clicked() { self.picture.chosen[i] = n; }
                        }
                    });
                    note(ui, hint);
                    ui.end_row();
                }
                for (i, (_, name, hint, lo, hi, _)) in LEVELS.iter().enumerate() {
                    ui.label(RichText::new(*name).strong());
                    ui.add(egui::Slider::new(&mut self.picture.level[i], *lo..=*hi));
                    note(ui, hint);
                    ui.end_row();
                }
            });
        });
        ui.add_space(6.);
        ui.horizontal(|ui| {
            if ui.button("Back").clicked() { self.picture_open = false; }
            if ui.add_enabled(self.picture != Picture::default(), egui::Button::new("Original PS3 picture")).clicked() {
                self.picture = Picture::default();
            }
        });
        if self.picture != before {
            let dir = self.root.join("run");
            let _ = fs::create_dir_all(&dir);
            self.status = match fs::write(dir.join("picture.txt"), self.picture.text()) {
                Ok(()) => String::new(),
                Err(e) => format!("The picture options could not be saved: {e}"),
            };
        }
        if !self.status.is_empty() { ui.label(&self.status); }
    }

    fn open(&mut self, folder: &str) {
        let p = self.root.join(folder);
        let _ = fs::create_dir_all(&p);
        let _ = Command::new("explorer.exe").arg(p.as_os_str()).spawn();
    }
}

fn row(ui: &mut egui::Ui, label: &str, hint: &str, value: &mut String, pick: impl FnOnce(&str) -> Option<PathBuf>) {
    ui.horizontal(|ui| {
        ui.label(RichText::new(label).strong());
        ui.label(RichText::new(hint).small().color(GREY));
    });
    ui.horizontal(|ui| {
        let w = ui.available_width() - 90.;
        ui.add(egui::TextEdit::singleline(value).desired_width(w).text_color(Color32::WHITE));
        if ui.add_sized([72., 22.], egui::Button::new("Choose…")).clicked() {
            if let Some(p) = pick(value) { *value = p.to_string_lossy().into_owned(); }
        }
    });
}

fn folder(title: &str, now: &str) -> Option<PathBuf> {
    let d = rfd::FileDialog::new().set_title(title);
    if Path::new(now).is_dir() { d.set_directory(now) } else { d }.pick_folder()
}

impl eframe::App for Launcher {
    fn on_exit(&mut self, _: Option<&eframe::glow::Context>) {
        self.save_paths();
        self.stop_setup();
    }

    fn update(&mut self, ctx: &egui::Context, _: &mut eframe::Frame) {
        self.poll_setup();
        if let Some(child) = self.game.as_mut() {
            if let Ok(Some(code)) = child.try_wait() {
                self.status = if code.success() { "The game was closed.".into() }
                    else { "The game ended with an error. See run\\last-start.log.".into() };
                self.game = None;
            }
        }
        if self.game.is_some() || self.setup.is_some() {
            ctx.request_repaint_after(Duration::from_millis(250));
        }
        egui::CentralPanel::default().frame(egui::Frame::NONE).show(ctx, |ui| {
            let rect = ui.max_rect();
            /* Fill the window and keep the shape: a wider or taller window cuts the edges off. */
            let (tex, win) = (self.backdrop.size_vec2(), rect.size());
            let part = win / (win.x / tex.x).max(win.y / tex.y) / tex;
            ui.painter().image(self.backdrop.id(), rect,
                egui::Rect::from_center_size(egui::pos2(0.5, 0.5), part), Color32::WHITE);
            let mut panel = rect;
            panel.set_width((rect.width() * 0.5).max(460.));
            let free = egui::Rect::from_min_max(egui::pos2(panel.right(), rect.top()), rect.max);
            ui.painter().image(self.logo.id(),
                egui::Rect::from_center_size(free.center(), Vec2::splat(free.width().min(free.height()))),
                egui::Rect::from_min_max(egui::pos2(0., 0.), egui::pos2(1., 1.)), Color32::WHITE);
            ui.painter().rect_filled(panel, 0., Color32::from_rgba_unmultiplied(8, 8, 9, 205));
            ui.scope_builder(egui::UiBuilder::new().max_rect(panel.shrink(28.)), |ui| {
                ui.visuals_mut().override_text_color = Some(Color32::WHITE);
                ui.spacing_mut().item_spacing.y = 7.;
                ui.label(RichText::new("PC RECOMPILATION  ·  PERFTEST-DEV").color(GOLD).strong());
                ui.label(RichText::new("NCAA Football 14").size(30.).strong());
                ui.add_space(6.);
                let busy = self.setup.is_some() || self.game.is_some();
                if self.saves.is_some() { return self.saves_screen(ui, busy); }
                if self.picture_open { return self.picture_screen(ui, self.game.is_some()); }
                ui.add_enabled_ui(!busy, |ui| {
                    row(ui, "Disc folder", "the folder that contains PS3_GAME", &mut self.disc,
                        |now| folder("Disc folder of BLUS31159", now).map(disc_folder));
                    row(ui, "Update folder", r"RPCS3: dev_hdd0\game\BLUS31159", &mut self.update,
                        |now| folder("Installed v1.02 update, BLUS31159", now).map(update_folder));
                    row(ui, "EBOOT.ELF", "the v1.02 EBOOT.BIN, decrypted with RPCS3", &mut self.elf, |now| {
                        let d = rfd::FileDialog::new().set_title("Decrypted v1.02 EBOOT.ELF").add_filter("Decrypted program", &["elf"]);
                        match Path::new(now).parent() { Some(p) if p.is_dir() => d.set_directory(p), _ => d }.pick_file()
                    });
                });
                ui.add_space(8.);
                let big = [ui.available_width(), 46.];
                let gold = |t: &str| egui::Button::new(RichText::new(t).strong().size(19.).color(Color32::BLACK)).fill(GOLD);
                let mut cancel = false;
                if let Some((_, _, s)) = &self.setup {
                    ui.label(RichText::new(&s.step).strong());
                    ui.add(egui::ProgressBar::new(s.part).fill(GOLD));
                    ui.horizontal(|ui| {
                        cancel = ui.button("Stop").clicked();
                        ui.label(format!("{:.0}%", s.part * 100.));
                        ui.label(RichText::new(minutes(s.left)).color(GREY));
                    });
                    ui.label(RichText::new("You can use the PC meanwhile. This is needed once.").small().color(GREY));
                } else if self.ready {
                    if ui.add_enabled_ui(!busy, |ui| ui.add_sized(big, gold("PLAY"))).inner.clicked() { self.play(); }
                } else if ui.add_sized(big, gold("SET UP")).clicked() {
                    self.start_setup();
                }
                if cancel { self.stop_setup(); }
                if !self.status.is_empty() {
                    ui.label(&self.status);
                }
                if !self.problems.is_empty() {
                    egui::ScrollArea::vertical().max_height((ui.available_height() - 40.).max(60.)).auto_shrink([false, true]).show(ui, |ui| {
                        for p in &self.problems {
                            ui.label(RichText::new(p).small().color(if p.starts_with("Fix: ") { GREY } else { RED }));
                        }
                    });
                }
                if !busy && !self.ready && self.status.is_empty() {
                    ui.label(RichText::new("Setup turns your own copy of the game into a PC version. It takes 10 to 60 minutes, once, and needs 5 GB for that time.")
                        .small().color(GREY));
                }
                ui.with_layout(egui::Layout::bottom_up(egui::Align::Min), |ui| {
                    ui.horizontal(|ui| {
                        if ui.button("Picture").clicked() { self.picture_open = true; self.status.clear(); self.problems.clear(); }
                        if ui.button("Saves").clicked() { self.list_saves(None); self.status.clear(); self.problems.clear(); }
                        if ui.button("Performance logs").clicked() { self.open(r"run\perf"); }
                        if ui.button("Crash reports").clicked() { self.open(r"run\reports"); }
                        if self.ready && !busy && ui.button("Set up again").clicked() { self.start_setup(); }
                    });
                });
            });
        });
    }
}

fn main() -> eframe::Result {
    let opts = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size(Vec2::new(1088., 612.))
            .with_min_inner_size(Vec2::new(880., 560.)),
        ..Default::default()
    };
    eframe::run_native("NCAA Football 14", opts, Box::new(|cc| {
        let root = project().ok_or("Keep this program in its folder: it needs the files beside it. Extract the whole ZIP first.")?;
        let saved = fs::read_to_string(root.join("run/launcher.txt")).unwrap_or_default();
        let mut lines = saved.lines().map(str::to_owned);
        let mut next = |var: &str| lines.next().filter(|s| !s.is_empty()).or_else(|| env::var(var).ok()).unwrap_or_default();
        let (disc, elf, update) = (next("NCAA14_DISC"), next("NCAA_ELF"), next("NCAA14_GAME"));
        let picture = |name: &str, png: &[u8]| -> Result<egui::TextureHandle, image::ImageError> {
            let img = image::load_from_memory(png)?.to_rgba8();
            let pixels = egui::ColorImage::from_rgba_unmultiplied([img.width() as usize, img.height() as usize], &img);
            Ok(cc.egui_ctx.load_texture(name, pixels, Default::default()))
        };
        let backdrop = picture("backdrop", include_bytes!("../assets/backdrop.png"))?;
        let logo = picture("logo", include_bytes!("../assets/logo.png"))?;
        let home = saves::home(&root);
        let picture = Picture::read(&fs::read_to_string(root.join("run/picture.txt")).unwrap_or_default());
        let mut l = Launcher { home, picture, picture_open: false, root, disc, elf, update, ready: false, status: String::new(), problems: vec![],
            game: None, setup: None, saves: None, backdrop, logo };
        l.check_ready();
        Ok(Box::new(l))
    }))
}

#[cfg(test)]
mod tests {
    use super::Picture;

    #[test]
    fn picture_options() {
        // A file of the release that had four options.
        let p = Picture::read("RSX_SCALE=1440p\r\nRSX_AA=smaa\nRSX_ANISO=16\nRSX_SHARPEN=30\n");
        assert_eq!(p, Picture { chosen: [2, 0, 2, 1, 0, 0, 0, 0], level: [30, 0, 0, 100, 100, 100, 100, 100, 100, 200] });
        assert!(Picture::read(&p.text()) == p);
        let p = Picture::read("RSX_UPSCALE=fsr\nRSX_SHADOWS=4\nRSX_GRASS=on\nRSX_HDR=on\nRSX_BLOOM=0\nRSX_VOLUMETRIC=70\nRSX_CONTRAST=900\nRSX_HDR_WHITE=1\nRSX_FPS=display\n");
        assert_eq!(p, Picture { chosen: [0, 1, 0, 0, 2, 2, 1, 1], level: [0, 0, 70, 0, 100, 100, 100, 150, 100, 80] });
        assert!(Picture::read(&p.text()) == p);
        assert!(Picture::read("RSX_SCALE=9000p\nRSX_SHARPEN=lots\nPATH=x\n") == Picture::default());
        assert_eq!(Picture::default().text(), "RSX_SCALE=1\nRSX_UPSCALE=cubic\nRSX_AA=off\nRSX_ANISO=1\nRSX_SHADOWS=1\nRSX_GRASS=off\nRSX_HDR=off\nRSX_FPS=0\n\
            RSX_SHARPEN=0\nRSX_AO=0\nRSX_VOLUMETRIC=0\nRSX_BLOOM=100\nRSX_GLARE=100\nRSX_DOF=100\nRSX_BRIGHTNESS=100\nRSX_CONTRAST=100\n\
            RSX_SATURATION=100\nRSX_HDR_WHITE=200\n");
    }
}
