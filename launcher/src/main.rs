//! The setup program and launcher. It holds no game code: it makes game.dll
//! from the player's own copy (tools/setup_game.py), then starts the game.
#![windows_subsystem = "windows"]
mod mods;
mod perf;
mod saves;
use eframe::egui::{self, Color32, RichText, Vec2};
use std::{
    env, fs,
    io::{BufRead, BufReader, Write},
    os::windows::process::CommandExt,
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::{atomic::Ordering::Relaxed, mpsc::{channel, Receiver}, Arc},
    time::{Duration, Instant},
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
    folders: Vec<(String, String)>,     // where the game files are after a copy: disc, update, elf
    ready: Option<(usize, bool)>,
    job: Job,
}

/// The picture options: variable, name, hint, choices (value, name). The first choice is the original PS3 picture.
/// run_game.bat reads them from run\picture.txt.
type Choices = &'static [(&'static str, &'static str)];
const PICTURE: [(&str, &str, &str, Choices); 10] = [
    ("RSX_SCALE", "Resolution", "",
        &[("1", "720p (original)"), ("1080p", "1080p"), ("1440p", "1440p"), ("2160p", "4K"), ("2880p", "5K"), ("4320p", "8K")]),
    ("RSX_ASPECT", "Shape", "wider shows more of the field, nothing is stretched",
        &[("16:9", "16:9 (original)"), ("auto", "As the display"), ("21:9", "21:9"), ("32:9", "32:9")]),
    ("RSX_FULLSCREEN", "Window", "Alt+Enter switches while you play",
        &[("0", "Window"), ("1", "Full screen")]),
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
    ("RSX_FPS", "Frame rate", "a limit, or none; the game's own speed stays the same",
        &[("0", "Original (60)"), ("120", "120"), ("144", "144"), ("165", "165"), ("240", "240"), ("display", "As the display"), ("max", "Uncapped")]),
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
    /// What a new copy starts with: the original PS3 picture, without a limit on the frame rate.
    fn default() -> Picture { let mut p = Picture::original(); p.set("RSX_FPS", "max"); p }
}

impl Picture {
    /// The first choice of everything: the PS3's picture at the PS3's rate.
    fn original() -> Picture { Picture { chosen: [0; PICTURE.len()], level: LEVELS.map(|l| l.5) } }

    /// Anything not understood, and anything a file of an older release does not name, stays at the original.
    fn read(text: &str) -> Picture {
        let mut p = Picture::original();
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

    /// One option by its variable, as the performance screen's advice names it. False: no such option or value.
    fn set(&mut self, name: &str, value: &str) -> bool {
        if let Some((i, n)) = PICTURE.iter().enumerate().find_map(|(i, o)| Some((i, o.3.iter().position(|c| o.0 == name && c.0 == value)?))) {
            self.chosen[i] = n;
            return true;
        }
        match (LEVELS.iter().position(|l| l.0 == name), value.parse::<u32>()) {
            (Some(i), Ok(v)) => { self.level[i] = v.clamp(LEVELS[i].3, LEVELS[i].4); true }
            _ => false,
        }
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

/// A mod package (mods.rs): chosen and waiting for a yes, or being installed.
enum Mod {
    Ask(mods::Package),
    Run { name: String, progress: Arc<mods::Progress>, work: std::thread::JoinHandle<Result<Vec<String>, String>>, since: Instant },
}

/// What setup's progress bar is showing.
#[derive(Clone, Copy, Default, PartialEq)]
enum Job { #[default] Setup, Copy, Cfbr, Download, Update }

impl Job {
    /// Runs tools/setup_game.py, which continues where it was when it was stopped.
    fn of_setup(self) -> bool { matches!(self, Job::Setup | Job::Copy | Job::Cfbr) }
}

/// A newer release on GitHub (tools/update.py). `ready`: downloaded, with the number of files it changes and whether setup must run again.
struct Update { tag: String, bytes: u64, ready: Option<(usize, bool)> }

/// Whether the game files are the original game or have College Football Revamped in them: tools/check_setup.py writes it at
/// setup and at every start of the game.
#[derive(Default, Debug, PartialEq)]
struct Edition { kind: String, version: String, text: String }

impl Edition {
    fn read(root: &Path) -> Edition {
        let t = fs::read_to_string(root.join("run/edition.txt")).unwrap_or_default();
        let of = |name: &str| t.lines().find_map(|l| l.strip_prefix(name)).unwrap_or_default().trim().to_owned();
        Edition { kind: of("kind="), version: of("version="), text: of("text=") }
    }
    /// What to say about it beside these mods. The original game with the mod on it needs no words.
    fn says(&self, mods: &[mods::Mod]) -> &str {
        if self.kind == "base" && mods.iter().any(|m| m.about.id == "cfbr") { "" } else { &self.text }
    }
}

struct Launcher {
    root: PathBuf,
    disc: String,
    elf: String,
    game_update: String,
    copy: bool,            // setup copies the game files into the folder game beside this program
    cfbr: String,          // the file of College Football Revamped that was chosen last
    without: bool,         // Play without it was pressed: it is not asked for again
    ready: bool,
    status: String,
    problems: Vec<String>,
    game: Option<Child>,
    setup: Option<(Child, Receiver<String>, Setup)>,
    package: Option<Mod>,
    mods: Vec<mods::Mod>,           // the installed ones, in their order
    mods_open: bool,
    removing: Option<String>,       // the mod whose Remove was pressed once
    edition: Edition,
    tag: Option<String>,            // which release this is; none in a copy that was built here
    update: Option<Update>,
    asked: Option<(Receiver<String>, bool)>,    // update.py is looking; true: a person pressed the button
    restart: bool,                  // the new launcher is in place: start it and end this one
    home: PathBuf,         // the folder of the saves
    saves: Option<Saves>,  // the saves screen, while it is open
    picture: Picture,
    picture_open: bool,
    perf: perf::Options,
    perf_open: bool,
    pc: Option<perf::Pc>,           // looked at when the performance screen first opens
    last: Option<perf::Game>,       // the newest performance log with a match in it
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

/// Names a file or folder that is not inside `root`.
fn elsewhere(root: &Path, path: &str) -> bool {
    let full = |p: &Path| fs::canonicalize(p).ok().map(|p| p.to_string_lossy().to_lowercase());
    match (full(root), full(Path::new(path))) {
        (Some(root), Some(path)) => !Path::new(&path).starts_with(root),
        _ => false,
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
        self.edition = Edition::read(&self.root);
    }

    fn save_paths(&self) {
        let dir = self.root.join("run");
        let _ = fs::create_dir_all(&dir);
        let _ = fs::write(dir.join("launcher.txt"), format!("{}\n{}\n{}\ncopy={}\ncfbr={}\nwithout-cfbr={}\n", self.disc, self.elf, self.game_update, self.copy as u8, self.cfbr, self.without as u8));
    }

    fn command(&self, program: PathBuf) -> Command {
        let mut c = Command::new(program);
        c.current_dir(&self.root)
            .creation_flags(NO_WINDOW)
            .env("NCAA14_DISC", self.disc.trim())
            .env("NCAA14_GAME", self.game_update.trim())
            .env("NCAA_ELF", self.elf.trim())
            .env("NCAA_COPY_GAME", if self.copy { "1" } else { "0" })
            .env("PS3_GAMEDATA_ROOT", &self.home)
            .env("PYTHONUTF8", "1");
        c
    }

    /// One of the game files is outside this program's folder, where a copy of it would go.
    fn files_elsewhere(&self) -> bool {
        [&self.disc, &self.game_update, &self.elf].iter().any(|p| elsewhere(&self.root, p.trim()))
    }

    /// Runs setup, or only its copy of the game files.
    fn start_setup(&mut self, job: Job) {
        self.save_paths();
        self.problems.clear();
        for (value, what) in [
            (&self.disc, "Choose the disc folder first."),
            (&self.elf, "Choose the decrypted EBOOT.ELF first."),
            (&self.game_update, "Choose the update folder first."),
        ] {
            if value.trim().is_empty() || !Path::new(value.trim()).exists() {
                self.status = what.into();
                return;
            }
        }
        let file = self.cfbr.clone();
        let args: &[&str] = match job {
            Job::Copy => &[r"tools\setup_game.py", "--copy-only"],
            Job::Cfbr => &[r"tools\setup_game.py", "--copy-only", "--cfbr", &file],
            _ => &[r"tools\setup_game.py"],
        };
        self.start_job(job, args, "setup.log");
    }

    /// The game is set up, and College Football Revamped is neither in its files nor switched on as a mod.
    fn lacks_cfbr(&self) -> bool { self.ready && self.edition.kind != "cfbr" && !self.mods.iter().any(|m| m.on && m.about.id == "cfbr") }

    /// Its install was stopped: some of the files in the folder game are its own, others still the original (tools/install_cfbr.py).
    fn cfbr_unfinished(&self) -> bool {
        let own = self.root.join("game/built-in");
        own.join("files.txt").is_file() && !own.join("mod.json").is_file() && !elsewhere(&self.root, self.disc.trim())
    }

    /// Asks for the file of College Football Revamped. What is found goes over the copy of the game files at once.
    fn find_cfbr(&mut self) {
        let d = rfd::FileDialog::new().set_title("Find cfbr-v21.cfbrmod").add_filter("College Football Revamped (.cfbrmod)", &["cfbrmod"]);
        let Some(file) = match Path::new(&self.cfbr).parent() { Some(p) if p.is_dir() => d.set_directory(p), _ => d }.pick_file() else { return };
        self.problems.clear();
        match mods::open(&file) {
            Ok(p) if p.about.id == "cfbr" => self.install_cfbr(&file),
            Ok(p) => self.status = format!("This is {}, not College Football Revamped. Other mods are installed with the button Mods.", p.about.title()),
            Err(e) => self.status = e,
        }
    }

    fn install_cfbr(&mut self, file: &Path) {
        self.cfbr = file.to_string_lossy().into_owned();
        self.without = false;
        self.start_setup(Job::Cfbr);
    }

    /// Runs a script that tells its steps and its progress in lines that begin with @.
    fn start_job(&mut self, job: Job, args: &[&str], log: &str) {
        self.problems.clear();
        let _ = fs::create_dir_all(self.root.join("build"));
        let mut log = fs::File::create(self.root.join("build").join(log)).ok();
        let child = self
            .command(self.python())
            .args(["-I", "-u"])
            .args(args)
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn();
        let mut child = match child {
            Ok(c) => c,
            Err(e) => {
                self.status = format!("{} could not start: {e}", if job.of_setup() { "Setup" } else { "The update" });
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
        self.setup = Some((child, rx, Setup { left: -1, step: "Starting".into(), job, ..Default::default() }));
    }

    /// Setup starts a compiler per processor core: end the whole tree.
    fn stop_setup(&mut self) {
        if let Some((mut child, _, s)) = self.setup.take() {
            let _ = Command::new("taskkill")
                .args(["/T", "/F", "/PID", &child.id().to_string()])
                .creation_flags(NO_WINDOW)
                .status();
            let _ = child.wait();
            self.status = if s.job.of_setup() { "Setup stopped. It continues where it was when you start it again." } else { "The download was stopped. Nothing was changed." }.into();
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
            else if let Some(t) = l.strip_prefix("@ready ") {
                let t: Vec<&str> = t.split(' ').collect();
                s.ready = t.get(1).and_then(|n| n.parse().ok()).map(|n| (n, t.get(2) == Some(&"1")));
            }
            else if let Some(t) = l.strip_prefix("@failed ") { s.failed = Some(t.into()); }
            else if let Some((kind, path)) = l.strip_prefix("@folder ").and_then(|t| t.split_once(' ')) { s.folders.push((kind.into(), path.into())); }
            else if l == "@done" { s.done = true; }
            else if !l.trim().is_empty() { s.lines.push(l); }
        };
        while let Ok(l) = rx.try_recv() { take(l, s); }
        if let Ok(Some(code)) = child.try_wait() {
            while let Ok(l) = rx.recv_timeout(Duration::from_millis(200)) { take(l, s); }
            /* The copy comes first and is whole when setup names it, also when a later step fails. */
            let before = (self.disc.clone(), self.game_update.clone(), self.elf.clone());
            for (kind, path) in std::mem::take(&mut s.folders) {
                match kind.as_str() { "disc" => self.disc = path, "update" => self.game_update = path, "elf" => self.elf = path, _ => {} }
            }
            let moved = before != (self.disc.clone(), self.game_update.clone(), self.elf.clone());
            if s.done && s.job == Job::Download {
                if let Some(u) = self.update.as_mut() { u.ready = s.ready; }
            } else if s.done && s.job == Job::Update {
                self.restart = true;
            } else if s.done {
                let here = if moved { " The game files are in the folder game now, and the game reads them there. It no longer needs your own folders." } else { "" };
                let found = Edition::read(&self.root);
                self.status = match s.job {
                    Job::Copy => here.trim_start().into(),
                    Job::Cfbr => format!("College Football Revamped {} is in your game files now. Keep your own disc and update folders: only they bring the original game back.{here}", found.version).replace("  ", " "),
                    _ => format!("Setup is complete.{here}"),
                };
                /* The original game needs no words: the screen asks for College Football Revamped next. */
                if s.job == Job::Setup && found.kind != "base" && !found.text.is_empty() { self.status += &format!("\n{}", found.text); }
                /* The rosters that it brings, once: then they are the player's. */
                let brought = self.root.join("game/built-in/saves");
                if brought.is_dir() {
                    let all = saves::bring_in(&saves::root(&self.home), &brought);
                    if all.iter().all(|r| r.is_ok()) { let _ = fs::remove_dir_all(&brought); }
                    for line in all { self.status += &format!("\n{}", line.unwrap_or_else(|e| e)); }
                }
            } else {
                self.status = s.failed.clone().unwrap_or(format!("{} ended early ({code}).", if s.job.of_setup() { "Setup" } else { "The update" }));
                let bad: Vec<String> = s.lines.iter()
                    .filter(|l| l.contains("  BAD ") || l.contains("Fix: "))
                    .map(|l| l.replace("  BAD  ", "").trim().to_owned()).collect();
                self.problems = if bad.is_empty() { s.lines.iter().rev().take(8).rev().cloned().collect() } else { bad };
            }
            self.setup = None;
            self.save_paths();
            self.check_ready();
            self.mods = mods::list(&self.mods_dir());       /* setup switches off a mod that is in the game files now */
        }
    }

    fn mods_dir(&self) -> PathBuf { self.root.join("mods") }

    fn choose_package(&mut self) {
        /* The picker opens where the last package was. */
        let d = rfd::FileDialog::new().set_title("Mod").add_filter("Mod (.cfbrmod)", &["cfbrmod"]);
        let last = match &self.package { Some(Mod::Ask(p)) => p.file.parent().map(Path::to_owned), _ => None };
        let Some(file) = match last { Some(dir) if dir.is_dir() => d.set_directory(dir), _ => d }.pick_file() else { return };
        self.open_package(&file);
    }

    fn open_package(&mut self, file: &Path) {
        self.problems.clear();
        self.mods_open = true;
        match mods::open(file) {
            Ok(p) => { self.status.clear(); self.package = Some(Mod::Ask(p)); }
            Err(e) => self.status = e,
        }
    }

    /// The mod goes to its own folder in `mods`, and the saves it brings to the saves.
    fn install_package(&mut self, p: mods::Package) {
        let (dir, saves) = (self.mods_dir(), saves::root(&self.home));
        let progress = Arc::new(mods::Progress::default());
        let (name, theirs) = (p.about.title(), progress.clone());
        let work = std::thread::spawn(move || {
            let from = mods::install(&p, &dir, &theirs)?.join("saves");
            Ok(if from.is_dir() { saves::bring_in(&saves, &from).into_iter().map(|r| r.unwrap_or_else(|e| e)).collect() } else { vec![] })
        });
        self.status.clear();
        self.package = Some(Mod::Run { name, progress, work, since: Instant::now() });
    }

    fn poll_package(&mut self) {
        if !matches!(&self.package, Some(Mod::Run { work, .. }) if work.is_finished()) { return; }
        let Some(Mod::Run { name, work, .. }) = self.package.take() else { return };
        match work.join().unwrap_or_else(|_| Err("The install stopped with an error in the launcher.".into())) {
            Err(e) => self.status = e,
            Ok(saves) => {
                self.status = format!("{name} is installed and switched on.");
                for line in &saves { self.status += &format!("\n{line}"); }
            }
        }
        self.mods = mods::list(&self.mods_dir());
    }

    fn mods_screen(&mut self, ui: &mut egui::Ui, busy: bool) {
        let note = |ui: &mut egui::Ui, t: &str| { ui.label(RichText::new(t).small().color(GREY)); };
        ui.label(RichText::new("Mods").strong().size(19.));
        if let Some(Mod::Run { name, progress, since, .. }) = &self.package {
            let part = progress.done.load(Relaxed) as f32 / progress.total.load(Relaxed).max(1) as f32;
            ui.label(RichText::new(format!("Installing {name}")).strong());
            ui.add(egui::ProgressBar::new(part).fill(GOLD));
            ui.horizontal(|ui| {
                if ui.button("Stop").clicked() { progress.stop.store(true, Relaxed); }
                ui.label(format!("{:.0}%", part * 100.));
                let gone = since.elapsed().as_secs_f32();
                ui.label(RichText::new(minutes(if part > 0.02 && gone > 5. { (gone * (1. - part) / part) as i64 } else { -1 })).color(GREY));
            });
            return;
        }
        if let Some(Mod::Ask(p)) = &self.package {
            let (mut go, mut another, mut cancel) = (false, false, false);
            let by = if p.about.author.is_empty() { String::new() } else { format!(" by {}", p.about.author) };
            ui.label(RichText::new(p.about.title()).strong());
            note(ui, &format!("{} files, {}{by}.", p.count(), mods::size(p.bytes())));
            let over = p.about.id == "cfbr";       /* it becomes a part of the game files, as at setup */
            note(ui, if over { "It goes over the copy of your game files in the folder game and is always on from then. Your own folders are not changed." }
                else { "It goes to the folder mods beside this program. Your game files are not changed, and you can switch it off or remove it at any time." });
            if p.skipped > 0 { note(ui, &format!("{} of its files are programs or do not belong to the game. They are left out.", p.skipped)); }
            if over && self.edition.kind == "cfbr" { note(ui, &self.edition.text); }
            if !over && self.mods.iter().any(|m| m.about.id == p.about.id) { note(ui, "You have this mod already. The new one takes its place."); }
            for need in &p.about.needs {
                if self.mods.iter().any(|m| m.on && m.about.id == *need) || (need == "cfbr" && self.edition.kind == "cfbr") { continue; }
                let name = self.mods.iter().find(|m| m.about.id == *need).map_or(if need == "cfbr" { "College Football Revamped" } else { need }, |m| &m.about.name);
                ui.label(RichText::new(format!("It is made for {name}, which is not switched on.")).small().color(GOLD));
            }
            ui.horizontal(|ui| {
                go = ui.add(egui::Button::new(RichText::new("INSTALL").strong().size(19.).color(Color32::BLACK)).fill(GOLD)).clicked();
                another = ui.button("Choose another...").clicked();
                cancel = ui.button("Cancel").clicked();
            });
            if !self.status.is_empty() { ui.label(&self.status); }
            if go { if let Some(Mod::Ask(p)) = self.package.take() {
                if over { self.mods_open = false; self.install_cfbr(&p.file); } else { self.install_package(p); }
            } }
            if another { self.choose_package(); }
            if cancel { self.package = None; }
            return;
        }
        note(ui, "When two mods change the same thing, the one higher up wins. Your own game files stay as they are.");
        if busy { ui.label(RichText::new("Close the game to change mods.").color(GOLD)); }
        let (mut change, mut swap, mut remove) = (false, None, None);
        let n = self.mods.len();
        egui::ScrollArea::vertical().max_height((ui.available_height() - 150.).max(80.)).auto_shrink([false, true]).show(ui, |ui| {
            if n == 0 { ui.label("There are none yet. A mod is one file that ends in .cfbrmod."); }
            let locked = |ui: &mut egui::Ui, name: &str, what: &str| ui.horizontal(|ui| {       /* as in the game's list (game/menus.cpp) */
                ui.label("\u{1F512}");
                ui.label(RichText::new(name).strong());
                ui.label(RichText::new(what).small().color(GREY));
            });
            for (i, m) in self.mods.iter_mut().enumerate().rev() {       /* as in the game: the one that wins, the last in the file, is on top */
                ui.add_enabled_ui(!busy, |ui| ui.horizontal(|ui| {
                    change |= ui.add_enabled(m.problem.is_none(), egui::Checkbox::new(&mut m.on, "")).changed();
                    if ui.add_enabled(i + 1 < n, egui::Button::new("Up")).clicked() { swap = Some(i); }
                    if ui.add_enabled(i > 0, egui::Button::new("Down")).clicked() { swap = Some(i - 1); }
                    let sure = self.removing.as_deref() == Some(m.about.id.as_str());
                    let b = egui::Button::new(if sure { RichText::new("Delete it?").color(RED) } else { RichText::new("Remove") });
                    if ui.add(b).clicked() { if sure { remove = Some(m.about.clone()); } else { self.removing = Some(m.about.id.clone()); } }
                    ui.label(RichText::new(m.about.title()).strong());
                    ui.label(RichText::new(format!("{} files, {}", m.count(), mods::size(m.bytes))).small().color(GREY));
                }));
                if let Some(p) = &m.problem { ui.label(RichText::new(p).small().color(RED)); }
                for n in &m.notes { ui.label(RichText::new(format!("Last start: {}.", n.text)).small().color(if n.bad { RED } else { GREY })); }
            }
            if self.edition.kind == "cfbr" {
                locked(ui, format!("College Football Revamped {}", self.edition.version).trim(), "Part of your game files. It cannot be switched off.");
            }
            locked(ui, "Native Options", "Mods, PC Settings and Quit in the game's menus. Built in, always on.");
            if self.edition.kind != "cfbr" && !self.edition.says(&self.mods).is_empty() { note(ui, self.edition.says(&self.mods)); }
            for c in mods::clashes(&self.mods) { ui.label(RichText::new(c).small().color(GOLD)); }
        });
        if let Some(i) = swap { self.mods.swap(i, i + 1); change = true; }
        let dir = self.mods_dir();
        if change {
            self.removing = None;
            self.status = mods::save(&dir, &self.mods).err().unwrap_or_default();
        }
        if let Some(a) = remove {
            self.removing = None;
            self.status = match mods::remove(&dir, &a.id) { Ok(()) => format!("{} is removed.", a.title()), Err(e) => e };
            self.mods = mods::list(&dir);
        }
        ui.horizontal(|ui| {
            if ui.button("Back").clicked() { self.mods_open = false; self.removing = None; self.status.clear(); }
            if ui.add_enabled(!busy, egui::Button::new("Install mod…")).clicked() { self.choose_package(); }
            if ui.button("Open folder").clicked() { self.open("mods"); }
        });
        if !self.status.is_empty() { ui.label(&self.status); }
    }

    /// Asks GitHub for a newer release, without holding anything up.
    fn look_for_update(&mut self, pressed: bool) {
        if self.tag.is_none() || self.asked.is_some() { return; }
        let mut c = self.command(self.python());
        c.args(["-I", r"tools\update.py", "check"]).stdin(Stdio::null());
        let (tx, rx) = channel();
        std::thread::spawn(move || { let _ = tx.send(c.output().map(|o| String::from_utf8_lossy(&o.stdout).into_owned()).unwrap_or_else(|e| format!("@failed {e}"))); });
        self.asked = Some((rx, pressed));
    }

    fn poll_update(&mut self) {
        let Some((rx, pressed)) = &self.asked else { return };
        let (Ok(said), pressed) = (rx.try_recv(), *pressed) else { return };
        self.asked = None;
        for l in said.lines() {
            if let Some((tag, bytes)) = l.strip_prefix("@update ").and_then(|t| t.split_once(' ')) {
                self.update = Some(Update { tag: tag.into(), bytes: bytes.parse().unwrap_or(0), ready: None });
                if pressed { self.status.clear(); }
            } else if pressed && l.starts_with("@current ") { self.status = "You have the newest version.".into(); }
            else if let Some(e) = l.strip_prefix("@failed ").filter(|_| pressed) { self.status = e.into(); }
        }
    }

    /// The line at the top: which version this is, and the way to a newer one.
    fn version_line(&mut self, ui: &mut egui::Ui, busy: bool) {
        let (mut look, mut get, mut apply, mut later) = (false, false, false, false);
        ui.horizontal(|ui| {
            let tag = self.tag.as_deref().unwrap_or("ModTest-Alpha-2").to_uppercase();
            ui.label(RichText::new(format!("PC RECOMPILATION  ·  {tag}")).color(GOLD).strong());
            if self.tag.is_none() || busy { return; }
            match &self.update {
                None if self.asked.is_some() => { ui.label(RichText::new("looking for updates").small().color(GREY)); }
                None => look = ui.small_button("Check for updates").clicked(),
                Some(u) if u.ready.is_none() => get = ui.add(egui::Button::new(RichText::new(format!("Update to {} ({})", u.tag, mods::size(u.bytes))).color(Color32::BLACK)).fill(GOLD)).clicked(),
                _ => {}
            }
        });
        if let (Some(Update { tag, ready: Some((files, setup)), .. }), false) = (&self.update, busy) {
            let more = if *setup { " Setup has to run again afterwards: 7 to 60 minutes." } else { " You can play right after it." };
            ui.label(format!("{tag} is downloaded. It changes {files} files of this program, not your game files, mods, settings or saves.{more}"));
            ui.horizontal(|ui| {
                apply = ui.add(egui::Button::new(RichText::new("Install and restart").color(Color32::BLACK)).fill(GOLD)).clicked();
                later = ui.button("Later").clicked();
            });
        }
        if look { self.look_for_update(true); }
        if get { if let Some(tag) = self.update.as_ref().map(|u| u.tag.clone()) { self.start_job(Job::Download, &[r"tools\update.py", "get", &tag], "update.log"); } }
        if apply { self.start_job(Job::Update, &[r"tools\update.py", "apply"], "update.log"); }
        if later { self.update = None; }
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
        note(ui, "Frame rate: the game makes 60 pictures a second in plays and 30 in cutscenes. Above that the pictures in between are drawn, up to the limit you choose.");
        note(ui, "If the game slows down, choose a lower one. One larger than the window makes edges smoother. 5K and 8K are for the strongest cards.");
        note(ui, "Rest the pointer on a name to read what the option does.");
        if busy { ui.label(RichText::new("The game keeps its picture until you start it again.").color(GOLD)); }
        ui.spacing_mut().scroll = egui::style::ScrollStyle::solid();
        egui::ScrollArea::vertical().max_height((ui.available_height() - 62.).max(60.)).auto_shrink([false, true]).show(ui, |ui| {
            /* Two columns: the hint of a row shows when the pointer rests on its name. A third column was pushed off the panel by the longest row. */
            egui::Grid::new("picture").num_columns(2).spacing([12., 5.]).show(ui, |ui| {
                let name_of = |ui: &mut egui::Ui, name: &str, hint: &str| {
                    let l = ui.label(RichText::new(name).strong());
                    if !hint.is_empty() { l.on_hover_text(hint); }
                };
                for (i, (_, name, hint, all)) in PICTURE.iter().enumerate() {
                    name_of(ui, name, hint);
                    ui.horizontal(|ui| {
                        for (n, (_, choice)) in all.iter().enumerate() {
                            if ui.add(mark(self.picture.chosen[i] == n, choice)).clicked() { self.picture.chosen[i] = n; }
                        }
                    });
                    ui.end_row();
                }
                for (i, (_, name, hint, lo, hi, _)) in LEVELS.iter().enumerate() {
                    name_of(ui, name, hint);
                    ui.add(egui::Slider::new(&mut self.picture.level[i], *lo..=*hi)).on_hover_text(*hint);
                    ui.end_row();
                }
            });
        });
        ui.add_space(6.);
        ui.horizontal(|ui| {
            if ui.button("Back").clicked() { self.picture_open = false; }
            if ui.add_enabled(self.picture != Picture::original(), egui::Button::new("Original PS3 picture")).clicked() {
                self.picture = Picture::original();
            }
        });
        if self.picture != before { self.status = self.save("picture.txt", self.picture.text()).err().unwrap_or_default(); }
        if !self.status.is_empty() { ui.label(&self.status); }
    }

    /// run\picture.txt and run\performance.txt: what tools\run_game.bat reads at the next start.
    fn save(&self, name: &str, text: String) -> Result<(), String> {
        let dir = self.root.join("run");
        let _ = fs::create_dir_all(&dir);
        fs::write(dir.join(name), text).map_err(|e| format!("The options could not be saved: {e}"))
    }

    fn open_performance(&mut self) {
        if self.pc.is_none() { self.pc = Some(perf::pc()); }
        self.last = perf::last_game(&self.root.join("run/perf"));
        self.perf_open = true;
    }

    fn performance_screen(&mut self, ui: &mut egui::Ui, busy: bool) {
        let (before, picture_before) = (self.perf.clone(), self.picture.clone());
        let note = |ui: &mut egui::Ui, t: &str| { ui.label(RichText::new(t).small().color(GREY)); };
        let mark = |on: bool, t: &str| {
            let b = egui::Button::new(if on { RichText::new(t).strong().color(Color32::BLACK) } else { RichText::new(t) });
            if on { b.fill(GOLD) } else { b }
        };
        let pc = self.pc.clone().unwrap_or_default();
        ui.label(RichText::new("Performance").strong().size(19.));
        note(ui, "Changes take effect the next time you press PLAY. Nothing here changes how fast the game itself runs.");
        if busy { ui.label(RichText::new("The game keeps its settings until you start it again.").color(GOLD)); }
        ui.spacing_mut().scroll = egui::style::ScrollStyle::solid();
        egui::ScrollArea::vertical().max_height((ui.available_height() - 96.).max(60.)).auto_shrink([false, true]).show(ui, |ui| {
            ui.label(RichText::new("This PC").strong().color(GOLD));
            for l in pc.lines() { ui.label(l); }
            note(ui, &format!("One processor core does about {}% of the work of the PC the game is developed on.", pc.speed));
            for p in pc.problems() { ui.label(RichText::new(p).small().color(RED)); }
            ui.add_space(4.);
            ui.label(RichText::new("The last game").strong().color(GOLD));
            match &self.last {
                Some(g) => for l in g.lines() { ui.label(l); },
                None => note(ui, "None has been measured yet. Play a few minutes of a match, then look here again."),
            }
            ui.add_space(4.);
            egui::Grid::new("performance").num_columns(3).spacing([12., 5.]).show(ui, |ui| {
                for (i, (_, name, hint, all)) in perf::OPTIONS.iter().enumerate() {
                    ui.label(RichText::new(*name).strong());
                    ui.horizontal(|ui| {
                        for (n, (_, choice)) in all.iter().enumerate() {
                            if ui.add(mark(self.perf.chosen[i] == n, choice)).clicked() { self.perf.chosen[i] = n; }
                        }
                    });
                    note(ui, hint);
                    ui.end_row();
                }
            });
            note(ui, "Automatic plays at 60 and goes to a steady 30 only when this PC keeps missing 60. Cutscenes are 30 on every PC.");
            note(ui, "For smooth motion at 30, Frame rate on the Picture screen can draw the pictures in between. They are shown one picture (1/30 s) later.");
            note(ui, "If the graphics card is the limit, leave the picture options at their original: 720p is the smallest picture the game draws.");
        });
        ui.add_space(6.);
        ui.horizontal(|ui| {
            if ui.button("Back").clicked() { self.perf_open = false; self.status.clear(); }
            if ui.button("Best for this PC").on_hover_text("From the last game's measurements, or from the processor if there are none").clicked() {
                let a = perf::advice(&pc, self.last.as_ref());
                self.perf = a.options;
                for (name, value) in a.picture { self.picture.set(name, value); }
                self.status = a.why;
            }
            if ui.button("Picture").clicked() { self.perf_open = false; self.picture_open = true; self.status.clear(); }
        });
        let mut saved = Ok(());
        if self.perf != before { saved = self.save("performance.txt", self.perf.text()); }
        if self.picture != picture_before { saved = saved.and(self.save("picture.txt", self.picture.text())); }
        if let Err(e) = saved { self.status = e; }
        if !self.status.is_empty() { ui.label(RichText::new(&self.status).small()); }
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
        self.poll_package();
        self.poll_update();
        if self.restart {
            self.restart = false;
            match Command::new(self.root.join("NCAA14-Launcher.exe")).current_dir(&self.root).spawn() {
                Ok(_) => ctx.send_viewport_cmd(egui::ViewportCommand::Close),
                Err(e) => self.status = format!("The update is in place, but the new launcher could not start: {e}. Start NCAA14-Launcher.exe yourself."),
            }
        }
        if let Some(child) = self.game.as_mut() {
            if let Ok(Some(code)) = child.try_wait() {
                self.status = if code.success() { "The game was closed.".into() }
                    else { "The game ended with an error. See run\\last-start.log.".into() };
                self.game = None;
                self.mods = mods::list(&self.mods_dir());       /* the game's own Mods screen may have changed it, and it wrote a new report */
            }
        }
        if self.game.is_some() || self.setup.is_some() || self.asked.is_some() || matches!(self.package, Some(Mod::Run { .. })) {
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
                let busy = self.setup.is_some() || self.game.is_some() || matches!(self.package, Some(Mod::Run { .. }));
                self.version_line(ui, busy);
                ui.label(RichText::new("NCAA Football 14").size(30.).strong());
                ui.add_space(6.);
                if self.saves.is_some() { return self.saves_screen(ui, busy); }
                if self.mods_open { return self.mods_screen(ui, self.game.is_some() || self.setup.is_some()); }
                if self.picture_open { return self.picture_screen(ui, self.game.is_some()); }
                if self.perf_open { return self.performance_screen(ui, self.game.is_some()); }
                ui.add_enabled_ui(!busy, |ui| {
                    row(ui, "Disc folder", "the folder that contains PS3_GAME", &mut self.disc,
                        |now| folder("Disc folder of BLUS31159", now).map(disc_folder));
                    row(ui, "Update folder", r"RPCS3: dev_hdd0\game\BLUS31159", &mut self.game_update,
                        |now| folder("Installed v1.02 update, BLUS31159", now).map(update_folder));
                    row(ui, "EBOOT.ELF", "the v1.02 EBOOT.BIN, decrypted with RPCS3", &mut self.elf, |now| {
                        let d = rfd::FileDialog::new().set_title("Decrypted v1.02 EBOOT.ELF").add_filter("Decrypted program", &["elf"]);
                        match Path::new(now).parent() { Some(p) if p.is_dir() => d.set_directory(p), _ => d }.pick_file()
                    });
                });
                if !busy && self.files_elsewhere() {
                    if self.ready {
                        if ui.button("Copy the game files here").on_hover_text("Into the folder game beside this program. The game then reads them there and no longer needs your own folders.").clicked() {
                            self.start_setup(Job::Copy);
                        }
                    } else {
                        ui.checkbox(&mut self.copy, "Copy the game files into the folder game beside this program");
                    }
                }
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
                    if s.job == Job::Setup { ui.label(RichText::new("You can use the PC meanwhile. This is needed once.").small().color(GREY)); }
                } else if self.cfbr_unfinished() {
                    ui.label("The install of College Football Revamped was stopped halfway.");
                    if ui.add_sized(big, gold("CONTINUE")).clicked() {
                        if Path::new(&self.cfbr).is_file() { self.start_setup(Job::Cfbr); } else { self.find_cfbr(); }
                    }
                } else if self.lacks_cfbr() && !self.without && self.game.is_none() {
                    ui.label(RichText::new("Next: College Football Revamped").strong());
                    ui.label(RichText::new("Find the file cfbr-v21.cfbrmod. It is then unpacked over the copy of your game files and is always on. Your own folders are not changed.").small().color(GREY));
                    if ui.add_sized(big, gold("FIND cfbr-v21.cfbrmod")).clicked() { self.find_cfbr(); }
                    if ui.button("Play without it").on_hover_text("The original game. You can still add it later.").clicked() { self.without = true; self.status.clear(); self.save_paths(); }
                } else if self.ready {
                    if ui.add_enabled_ui(!busy, |ui| ui.add_sized(big, gold("PLAY"))).inner.clicked() { self.play(); }
                    if !busy && self.lacks_cfbr() && ui.button("Add College Football Revamped…").clicked() { self.find_cfbr(); }
                    ui.label(RichText::new("Road to Glory was only tried for one game. Online and Ultimate Team are not available.").small().color(GREY));
                } else if ui.add_sized(big, gold("SET UP")).clicked() {
                    self.start_setup(Job::Setup);
                }
                if cancel { self.stop_setup(); }
                let on: Vec<String> = self.mods.iter().filter(|m| m.on).map(|m| m.about.title()).collect();
                if self.setup.is_none() && !on.is_empty() { ui.label(RichText::new(format!("With {}", on.join(", "))).small().color(GREY)); }
                if !busy && self.mods.iter().any(|m| m.trouble()) { ui.label(RichText::new("Something is wrong with a mod. Mods says what.").small().color(GOLD)); }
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
                    ui.label(RichText::new("Setup turns your own copy of the game into a PC version. It takes 7 to 60 minutes, once, and needs 5 GB for that time. A copy of the game files takes 7 to 10 GB more, and a few minutes.")
                        .small().color(GREY));
                }
                ui.with_layout(egui::Layout::bottom_up(egui::Align::Min), |ui| {
                    ui.horizontal(|ui| {
                        if ui.button("Mods").clicked() { self.mods = mods::list(&self.mods_dir()); self.mods_open = true; self.status.clear(); self.problems.clear(); }
                        if ui.button("Picture").clicked() { self.picture_open = true; self.status.clear(); self.problems.clear(); }
                        if ui.button("Performance").clicked() { self.open_performance(); self.status.clear(); self.problems.clear(); }
                        if ui.button("Saves").clicked() { self.list_saves(None); self.status.clear(); self.problems.clear(); }
                        if ui.button("Performance logs").clicked() { self.open(r"run\perf"); }
                        if ui.button("Crash reports").clicked() { self.open(r"run\reports"); }
                        if self.ready && !busy && ui.button("Set up again").clicked() { self.start_setup(Job::Setup); }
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
        let (disc, elf, game_update) = (next("NCAA14_DISC"), next("NCAA_ELF"), next("NCAA14_GAME"));
        let copy = !saved.lines().any(|l| l == "copy=0");
        let cfbr = saved.lines().find_map(|l| l.strip_prefix("cfbr=")).unwrap_or_default().to_owned();
        let without = saved.lines().any(|l| l == "without-cfbr=1");
        let tag = fs::read(root.join("release.json")).ok().and_then(|b| serde_json::from_slice::<serde_json::Value>(&b).ok())
            .and_then(|v| v.get("tag").and_then(|t| t.as_str()).map(str::to_owned));
        let picture = |name: &str, png: &[u8]| -> Result<egui::TextureHandle, image::ImageError> {
            let img = image::load_from_memory(png)?.to_rgba8();
            let pixels = egui::ColorImage::from_rgba_unmultiplied([img.width() as usize, img.height() as usize], &img);
            Ok(cc.egui_ctx.load_texture(name, pixels, Default::default()))
        };
        let backdrop = picture("backdrop", include_bytes!("../assets/backdrop.png"))?;
        let logo = picture("logo", include_bytes!("../assets/logo.png"))?;
        let home = saves::home(&root);
        /* A copy without the file is a new one: its picture is chosen from this PC (perf::first_picture: the card's memory, the
         * display's height, and the original picture and rate on a slow processor). After the first game the Performance
         * screen goes by what was measured. */
        let mut pc = None;
        let picture = match fs::read_to_string(root.join("run/picture.txt")) {
            Ok(text) => Picture::read(&text),
            Err(_) => {
                let this = perf::pc();
                let mut p = Picture::original();
                for (name, value) in perf::first_picture(&this) { p.set(name, value); }
                let _ = fs::create_dir_all(root.join("run"));
                let _ = fs::write(root.join("run/picture.txt"), p.text());
                pc = Some(this);
                p
            }
        };
        /* A copy without the file is a new one: it gets the defaults, written down so that the game reads them too. */
        let perf = match fs::read_to_string(root.join("run/performance.txt")) {
            Ok(text) => perf::Options::read(&text),
            Err(_) => {
                let this = pc.take().unwrap_or_else(perf::pc);
                let o = perf::advice(&this, None).options;      /* a higher priority on four threads or fewer */
                let _ = fs::create_dir_all(root.join("run"));
                let _ = fs::write(root.join("run/performance.txt"), o.text());
                pc = Some(this);
                o
            }
        };
        let mut l = Launcher { home, picture, picture_open: false, perf, perf_open: false, pc, last: None, root, disc, elf, game_update, copy, cfbr, without, ready: false, status: String::new(), problems: vec![],
            game: None, setup: None, package: None, mods: vec![], mods_open: false, removing: None, edition: Edition::default(), tag, update: None, asked: None, restart: false, saves: None, backdrop, logo };
        l.check_ready();
        mods::tidy(&l.mods_dir());
        l.mods = mods::list(&l.mods_dir());
        /* What the last update replaced: this program was running then, and is not now. NCAA_UPDATE_CHECK=0: ask GitHub only when the button is pressed. */
        let old = l.root.join("update");
        if old.is_dir() { std::thread::spawn(move || { std::thread::sleep(Duration::from_secs(3)); let _ = fs::remove_dir_all(old); }); }
        if env::var("NCAA_UPDATE_CHECK").map_or(true, |v| v != "0") { l.look_for_update(false); }
        if env::args().any(|a| a == "--performance") { l.open_performance(); }     /* straight to that screen, for a shortcut or a test */
        if env::args().any(|a| a == "--picture") { l.picture_open = true; }
        if env::args().any(|a| a == "--mods") { l.mods_open = true; }
        /* A package dropped on the program in Explorer arrives as its first argument. */
        if let Some(file) = env::args().skip(1).find(|a| [".cfbrmod", ".pkg"].iter().any(|e| a.to_ascii_lowercase().ends_with(e))) { l.open_package(Path::new(&file)); }
        Ok(Box::new(l))
    }))
}

#[cfg(test)]
mod tests {
    use super::{elsewhere, Picture, LEVELS, PICTURE};

    #[test]
    fn first_picture_names_only_what_the_picture_screen_knows() {
        for memory in [0u64, 2017, 4096, 6144, 8192, 12010, 24000] {
            for (threads, speed) in [(4u32, 100u32), (12, 45), (12, 100)] {
                for screen in [0u32, 768, 1080, 1440, 2160] {
                    let pc = crate::perf::Pc { threads, cores: threads, speed, screen, cards: vec![crate::perf::Card { name: "card".into(), memory_mb: memory }], ..crate::perf::Pc::default() };
                    let mut p = Picture::original();
                    for (name, value) in crate::perf::first_picture(&pc) { assert!(p.set(name, value), "{name}={value}"); }
                    for (name, value) in crate::perf::advice(&pc, None).picture { assert!(p.set(name, value), "{name}={value}"); }
                    assert_eq!(Picture::read(&p.text()), p);
                }
            }
        }
    }

    #[test]
    fn files_inside_this_folder_are_not_elsewhere() {
        let t = std::env::temp_dir().join(format!("ncaa14-elsewhere-{}", std::process::id()));
        for d in ["copy/game/disc", "copy2"] { std::fs::create_dir_all(t.join(d)).unwrap(); }
        let (root, at) = (t.join("copy"), |p: &str| t.join(p).to_string_lossy().into_owned());
        assert!(!elsewhere(&root, &at("copy/game/disc")) && !elsewhere(&root, &at("COPY/GAME")));
        assert!(elsewhere(&root, &at("copy2")));                 /* a name that only begins like it */
        assert!(!elsewhere(&root, "") && !elsewhere(&root, &at("nothing here")));
        std::fs::remove_dir_all(&t).unwrap();
    }

    /// run/edition.txt as tools/check_setup.py writes it.
    #[test]
    fn says_which_edition_the_files_are() {
        use std::{env, fs};
        use super::Edition;
        let root = env::temp_dir().join(format!("ncaa14-edition-{}", std::process::id()));
        assert_eq!(Edition::read(&root), Edition::default());       /* before the first setup */
        fs::create_dir_all(root.join("run")).unwrap();
        fs::write(root.join("run/edition.txt"), "kind=base\r\nversion=\r\ntext=The original. Kind=x\r\n").unwrap();
        let e = Edition::read(&root);
        fs::remove_dir_all(&root).unwrap();
        assert_eq!((e.kind.as_str(), e.version.as_str(), e.says(&[])), ("base", "", "The original. Kind=x"));
    }

    /// The PC Settings screen in the game has its own list (game/menus/options.inc): the same options, names, values and originals as here.
    #[test]
    fn the_game_has_the_same_options() {
        let ours = PICTURE.iter().chain(crate::perf::OPTIONS.iter())
            .map(|(var, name, _, all)| (var.to_string(), name.to_string(), all.iter().map(|c| format!("{}={}", c.0, c.1)).collect::<Vec<_>>().join("; ")))
            .chain(LEVELS.iter().map(|(var, name, _, lo, hi, original)| (var.to_string(), name.to_string(), format!("{lo} to {hi} original {original}"))));
        let (mut ours, mut file): (Vec<_>, _) = (ours.collect(), "");
        let mut game = Vec::new();
        for l in include_str!("../../game/menus/options.inc").lines().map(str::trim) {
            if let Some(f) = l.strip_prefix("file ") { file = f; }
            let p: Vec<&str> = l.split('|').map(str::trim).collect();
            if l.starts_with('#') || p.len() < 4 { continue; }
            assert_eq!(file, if crate::perf::OPTIONS.iter().any(|o| o.0 == p[0]) { "performance.txt" } else { "picture.txt" }, "{l}");
            let what = p.get(4).map_or(p[3].to_string(), |original| format!("{} original {original}", p[3].split(" step ").next().unwrap()));
            game.push((p[0].to_string(), p[1].to_string(), what));
        }
        ours.sort();
        game.sort();
        assert_eq!(ours, game);
    }

    #[test]
    fn picture_options() {
        // A file of the release that had four options.
        let p = Picture::read("RSX_SCALE=1440p\r\nRSX_AA=smaa\nRSX_ANISO=16\nRSX_SHARPEN=30\n");
        assert_eq!(p, Picture { chosen: [2, 0, 0, 0, 2, 1, 0, 0, 0, 0], level: [30, 0, 0, 100, 100, 100, 100, 100, 100, 200] });
        assert!(Picture::read(&p.text()) == p);
        let p = Picture::read("RSX_ASPECT=21:9\nRSX_FULLSCREEN=1\nRSX_UPSCALE=fsr\nRSX_SHADOWS=4\nRSX_GRASS=on\nRSX_HDR=on\nRSX_BLOOM=0\nRSX_VOLUMETRIC=70\nRSX_CONTRAST=900\nRSX_HDR_WHITE=1\nRSX_FPS=display\n");
        assert_eq!(p, Picture { chosen: [0, 2, 1, 1, 0, 0, 2, 2, 1, 5], level: [0, 0, 70, 0, 100, 100, 100, 150, 100, 80] });
        assert!(Picture::read(&p.text()) == p);
        assert!(Picture::read("RSX_SCALE=9000p\nRSX_SHARPEN=lots\nPATH=x\n") == Picture::original());
        let mut p = Picture::original();
        assert!(p.set("RSX_SCALE", "4320p") && p.set("RSX_FPS", "display") && p.set("RSX_AO", "40") && !p.set("RSX_SCALE", "8k") && !p.set("PATH", "x"));
        assert_eq!((p.chosen[0], p.chosen[9], p.level[1]), (5, 5, 40));
        assert!(p.set("RSX_FPS", "144") && p.chosen[9] == 2 && Picture::read(&p.text()) == p && !p.set("RSX_FPS", "1000"));
        assert!(Picture::read(&p.text()) == p);
        assert_eq!(Picture::default().text().replace("RSX_FPS=max", "RSX_FPS=0"), Picture::original().text());
        assert!(Picture::default().text().contains("RSX_FPS=max\n") && Picture::read(&Picture::default().text()) == Picture::default());
        assert_eq!(Picture::original().text(), "RSX_SCALE=1\nRSX_ASPECT=16:9\nRSX_FULLSCREEN=0\nRSX_UPSCALE=cubic\nRSX_AA=off\nRSX_ANISO=1\nRSX_SHADOWS=1\nRSX_GRASS=off\nRSX_HDR=off\nRSX_FPS=0\n\
            RSX_SHARPEN=0\nRSX_AO=0\nRSX_VOLUMETRIC=0\nRSX_BLOOM=100\nRSX_GLARE=100\nRSX_DOF=100\nRSX_BRIGHTNESS=100\nRSX_CONTRAST=100\n\
            RSX_SATURATION=100\nRSX_HDR_WHITE=200\n");
    }
}
