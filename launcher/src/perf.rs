//! The performance screen's work: what this PC is, what the last game's performance log says, and what to choose from that
//! (docs/older-pcs.md). Nothing here starts the game or leaves the PC: the log is the text file the game wrote to run\perf.
use std::{fs, path::Path, time::Instant};

type Choices = &'static [(&'static str, &'static str)];
/// The options: variable, name, hint, choices (value, name). run_game.bat reads them from run\performance.txt.
/// The first choice is what the game does by itself.
pub const OPTIONS: [(&str, &str, &str, Choices); 2] = [
    ("NCAA_PLAY_FPS", "Plays", "30 is steadier than an uneven 40 to 55",
        &[("60", "60 (original)"), ("auto", "Automatic"), ("30", "Steady 30")]),
    ("NCAA_PRIORITY", "Priority", "for a PC with other programs open",
        &[("normal", "Normal"), ("high", "Ahead of other programs")]),
];
pub const PLAYS: usize = 0;
pub const PRIORITY: usize = 1;

#[derive(Clone, Debug, PartialEq)]
pub struct Options {
    pub chosen: [usize; OPTIONS.len()],
}

/// What a new copy starts with: 60 until the PC shows it cannot hold it, then a steady 30.
impl Default for Options {
    fn default() -> Options { Options { chosen: [1, 0] } }
}

impl Options {
    /// Anything not understood stays at the default.
    pub fn read(text: &str) -> Options {
        let mut o = Options::default();
        for (name, value) in text.lines().filter_map(|l| l.trim().split_once('=')) {
            for (i, (var, _, _, all)) in OPTIONS.iter().enumerate() {
                if *var == name { o.chosen[i] = all.iter().position(|c| c.0 == value).unwrap_or(o.chosen[i]); }
            }
        }
        o
    }

    pub fn text(&self) -> String {
        OPTIONS.iter().zip(self.chosen).map(|((var, _, _, all), i)| format!("{var}={}\n", all[i].0)).collect()
    }
}

/* ---- this PC ---- */

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Card {
    pub name: String,
    pub memory_mb: u64,     // its own; a chip built into the processor has next to none
}

#[derive(Clone, Debug, Default)]
pub struct Pc {
    pub cpu: String,
    pub cores: u32,
    pub threads: u32,
    pub avx2: bool,
    pub memory_mb: u64,
    pub cards: Vec<Card>,
    pub speed: u32,         // of one core, in percent of the PC the game is developed on (SPEED_REFERENCE)
    pub screen: u32,        // the main display's height in pixels, 0 if not known
}

#[repr(C)]
struct MemoryStatus { length: u32, load: u32, total: u64, free: u64, page_total: u64, page_free: u64, virt_total: u64, virt_free: u64, ext: u64 }

#[repr(C)]
struct AdapterDesc { name: [u16; 128], vendor: u32, device: u32, subsys: u32, revision: u32, video: usize, system: usize, shared: usize, luid: [u32; 2], flags: u32 }

#[link(name = "kernel32")]
extern "system" {
    fn GetLogicalProcessorInformationEx(relation: u32, buffer: *mut u8, length: *mut u32) -> i32;
    fn GlobalMemoryStatusEx(status: *mut MemoryStatus) -> i32;
}
#[link(name = "user32")]
extern "system" {
    fn GetSystemMetrics(index: i32) -> i32;
}
#[link(name = "dxgi")]
extern "system" {
    fn CreateDXGIFactory1(iid: *const [u8; 16], factory: *mut *mut *const usize) -> i32;
}

/// Calls entry `n` of a COM object's table: `f(this, a, b)`.
unsafe fn com(this: *mut *const usize, n: usize, a: usize, b: usize) -> i32 {
    let f: unsafe extern "system" fn(*mut *const usize, usize, usize) -> i32 = std::mem::transmute(*(*this).add(n));
    f(this, a, b)
}

fn cores() -> u32 {
    let mut size = 0u32;
    unsafe { GetLogicalProcessorInformationEx(0, std::ptr::null_mut(), &mut size); }
    let mut room = vec![0u8; size as usize];
    if size == 0 || unsafe { GetLogicalProcessorInformationEx(0, room.as_mut_ptr(), &mut size) } == 0 { return 0; }
    /* One record per core: its relationship and its size come first, four bytes each. */
    let (mut at, mut n) = (0usize, 0);
    while at + 8 <= size as usize {
        let len = u32::from_le_bytes(room[at + 4..at + 8].try_into().unwrap()) as usize;
        if len == 0 { break; }
        n += 1;
        at += len;
    }
    n
}

fn cards() -> Vec<Card> {
    const FACTORY1: [u8; 16] = [0x78, 0xae, 0x0a, 0x77, 0x6f, 0xf2, 0xba, 0x4d, 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87];
    let mut all = vec![];
    unsafe {
        let mut factory = std::ptr::null_mut();
        if CreateDXGIFactory1(&FACTORY1, &mut factory) < 0 || factory.is_null() { return all; }
        for i in 0..16 {
            let mut adapter: *mut *const usize = std::ptr::null_mut();
            if com(factory, 12, i, &mut adapter as *mut _ as usize) != 0 || adapter.is_null() { break; }      /* EnumAdapters1 */
            let mut d: AdapterDesc = std::mem::zeroed();
            if com(adapter, 10, &mut d as *mut _ as usize, 0) == 0 && d.flags & 2 == 0 {       /* GetDesc1; 2: Windows' own software one */
                let len = d.name.iter().position(|c| *c == 0).unwrap_or(d.name.len());
                all.push(Card { name: String::from_utf16_lossy(&d.name[..len]).trim().to_owned(), memory_mb: (d.video >> 20) as u64 });
            }
            com(adapter, 2, 0, 0);      /* Release */
        }
        com(factory, 2, 0, 0);
    }
    all
}

fn cpu_name() -> String {
    #[cfg(target_arch = "x86_64")]
    {
        use std::arch::x86_64::__cpuid;
        if __cpuid(0x8000_0000).eax >= 0x8000_0004 {
            let mut name = vec![];
            for leaf in 0x8000_0002u32..=0x8000_0004 {
                let r = __cpuid(leaf);
                for v in [r.eax, r.ebx, r.ecx, r.edx] { name.extend_from_slice(&v.to_le_bytes()); }
            }
            let text = String::from_utf8_lossy(&name).replace('\0', " ");
            return text.split_whitespace().collect::<Vec<_>>().join(" ");
        }
    }
    String::new()
}

/// What core_speed gives on a Ryzen 9 9900X, the PC the game is developed on: three runs of the release build, 2026-12-29,
/// gave 9,973 to 10,100. Measure again after any change to the loop (docs/older-pcs.md).
pub const SPEED_REFERENCE: f64 = 10_100.0;

/// How fast one core is: the game needs a few fast cores more than many. Branches, multiplies, memory, as the game's code.
/// The best of three short rounds, so that a core that was asleep does not count.
fn core_speed() -> f64 {
    let mut table = [0u32; 4096];
    let mut best = 0f64;
    for _ in 0..3 {
        let (start, mut x, mut sum, mut rounds) = (Instant::now(), 0x9E37_79B9u32, 0f64, 0u64);
        while start.elapsed().as_micros() < 40_000 {
            for _ in 0..1000 {
                x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                let i = (x >> 20) as usize;
                table[i] = table[i].wrapping_add(x);
                if table[i] & 1 == 0 { sum += (x as f64).sqrt() * 1.0001; } else { sum -= f64::from(table[(i * 7 + 1) & 4095]) * 0.5; }
            }
            rounds += 1;
        }
        std::hint::black_box(sum);
        best = best.max(rounds as f64 * 40_000.0 / start.elapsed().as_micros() as f64);
    }
    best
}

pub fn pc() -> Pc {
    let mut m: MemoryStatus = unsafe { std::mem::zeroed() };
    m.length = std::mem::size_of::<MemoryStatus>() as u32;
    unsafe { GlobalMemoryStatusEx(&mut m); }
    let threads = std::thread::available_parallelism().map_or(0, |n| n.get() as u32);
    Pc {
        cpu: cpu_name(),
        cores: match cores() { 0 => threads, n => n },
        threads,
        avx2: is_x86_feature_detected!("avx2") && is_x86_feature_detected!("fma"),
        memory_mb: m.total >> 20,
        cards: cards(),
        speed: (core_speed() / SPEED_REFERENCE * 100.0).round() as u32,
        screen: unsafe { GetSystemMetrics(1) }.max(0) as u32,       // SM_CYSCREEN
    }
}

/// The picture a PC starts with before any game has been measured: what setup chooses for a new copy, and what
/// "Best for this PC" gives until there is a game to go by.
///
/// The one thing known about a card without a benchmark is its own memory, so the steps go by that. They are set from
/// one measured card (an RTX 4070 with 12 GB needs 5.7 ms for a 4K picture with these options, 2.5 ms at 1440p, 0.7 ms
/// for the original) with room for a card a third as fast, and no other card has been tried: after the first game
/// the measurements take over (`advice`). Never above the display's own height, never below the original 720p.
/// A slow processor changes the frame rate only: the other options cost the card time, not the processor.
pub fn first_picture(pc: &Pc) -> Vec<(&'static str, &'static str)> {
    let memory = pc.card().map_or(0, |c| c.memory_mb);
    let screen = if pc.screen >= 720 { pc.screen } else { 1440 };
    let size = |most: u32| -> &'static str {
        match most.min(screen) { h if h >= 2160 => "2160p", h if h >= 1440 => "1440p", h if h >= 1080 => "1080p", _ => "1" }
    };
    let mut p: Vec<(&'static str, &'static str)> = if memory < 3000 {
        vec![("RSX_SCALE", "1")]
    } else if memory < 5500 {
        vec![("RSX_SCALE", size(1080)), ("RSX_AA", "fxaa"), ("RSX_ANISO", "16")]
    } else if memory < 7500 {
        vec![("RSX_SCALE", size(1080)), ("RSX_AA", "smaa"), ("RSX_ANISO", "16"), ("RSX_SHADOWS", "2"), ("RSX_GRASS", "turf")]
    } else if memory < 11000 {
        vec![("RSX_SCALE", size(1440)), ("RSX_UPSCALE", "fsr"), ("RSX_AA", "smaa"), ("RSX_ANISO", "16"), ("RSX_SHADOWS", "2"), ("RSX_GRASS", "turf"),
             ("RSX_AO", "20"), ("RSX_VOLUMETRIC", "20")]
    } else {
        vec![("RSX_SCALE", size(2160)), ("RSX_UPSCALE", "fsr"), ("RSX_AA", "smaa"), ("RSX_ANISO", "16"), ("RSX_SHADOWS", "4"), ("RSX_GRASS", "on"),
             ("RSX_SHARPEN", "50"), ("RSX_AO", "20"), ("RSX_VOLUMETRIC", "20")]
    };
    /* The pictures in between take processor time, which a slow processor lacks. */
    p.push(("RSX_FPS", if pc.slow() { "0" } else { "max" }));
    p
}

impl Pc {
    /// The card the game will use: the one with the most memory of its own, as the game picks.
    pub fn card(&self) -> Option<&Card> { self.cards.iter().max_by_key(|c| c.memory_mb) }

    pub fn lines(&self) -> Vec<String> {
        let mut l = vec![format!("{}: {} cores, {} threads", if self.cpu.is_empty() { "Processor" } else { &self.cpu }, self.cores, self.threads),
            format!("{:.0} GB of memory", (self.memory_mb as f64 / 1024.0).round())];
        match self.card() {
            Some(c) if c.memory_mb >= 256 => l.push(format!("{}, {:.0} GB", c.name, (c.memory_mb as f64 / 1024.0).max(0.5).round().max(1.0))),
            Some(c) => l.push(format!("{}, built into the processor", c.name)),
            None => l.push("No graphics card was found.".into()),
        }
        if !self.avx2 { l.push("No AVX2: setup makes the version for older processors, which is a little slower.".into()); }
        l
    }

    /// A processor on the slow side for the game: four threads or fewer, or a core at under 60% of the development PC's.
    /// Such a PC starts with the game's own frame rate: the pictures in between take processor time the game needs.
    pub fn slow(&self) -> bool { (self.threads > 0 && self.threads <= 4) || (self.speed > 0 && self.speed < 60) }

    /// What stands in the way of playing at all, in words for the player.
    pub fn problems(&self) -> Vec<String> {
        let mut p = vec![];
        if self.threads > 0 && self.threads < 4 { p.push("The game needs a processor with 4 threads or more. On this one it will stutter.".into()); }
        if self.memory_mb > 0 && self.memory_mb < 3500 { p.push("The game uses about 2.6 GB of memory. Close other programs before you play.".into()); }
        p
    }
}

/* ---- the last game ---- */

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Scene {
    pub frames: f64,
    pub fps: f64,
    pub low1: f64,
    pub render: f64,    // the graphics thread's own work per frame, ms
    pub gpu: f64,       // the card's work per frame, ms
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Game {
    pub play: Scene,
    pub cutscene: Scene,
    pub steady30: bool,     // plays were held to 30 all along
    pub turned30: bool,     // "Automatic" went to 30 during this game
    pub stops: u32,         // frames of more than 100 ms in plays and cutscenes
    pub shader_stops: u32,  // ... of them, waiting for a picture's shaders
    pub hard_disk: bool,
    pub battery: bool,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Limit { None, Card, Processor }

fn fields(rest: &str) -> impl Iterator<Item = (&str, &str)> { rest.split_whitespace().filter_map(|f| f.split_once('=')) }

/// Reads a performance log (game/perf_log.cpp). None when it holds no minute of a match.
pub fn read_log(text: &str) -> Option<Game> {
    let mut g = Game::default();
    let (mut play, mut cut) = ([0f64; 6], [0f64; 6]);       /* frames, seconds, render, gpu, and the worst "slowest 1%" with its frames */
    for line in text.lines() {
        let (kind, rest) = line.split_once(' ').unwrap_or((line, ""));
        match kind {
            "frames" => {
                let (mut scene, mut v) = ("", [0f64; 7]);
                for (k, x) in fields(rest) {
                    let n = x.parse().unwrap_or(0.0);
                    match k { "scene" => scene = x, "frames" => v[0] = n, "fps" => v[1] = n, "low1" => v[2] = n, "render" => v[3] = n,
                              "gpuwait" => v[4] = n, "present" => v[5] = n, "gpu" => v[6] = n, "over100" => if scene != "menu" { g.stops += n as u32 }, _ => {} }
                }
                let sum = match scene { "play" => &mut play, "cutscene" => &mut cut, _ => continue };
                if v[0] < 1.0 || v[1] <= 0.0 { continue; }
                sum[0] += v[0]; sum[1] += v[0] / v[1]; sum[2] += v[0] * (v[3] - v[4] - v[5]).max(0.0); sum[3] += v[0] * v[6];
                if v[0] >= 200.0 { sum[4] += v[0] * v[2]; sum[5] += v[0]; }
            }
            "slow" => {
                let (mut ms, mut shader, mut menu) = (0f64, 0f64, false);
                for (k, x) in fields(rest) { match k { "ms" => ms = x.parse().unwrap_or(0.0), "shader_ms" => shader = x.parse().unwrap_or(0.0), "scene" => menu = x == "menu", _ => {} } }
                if !menu && ms > 100.0 && shader > ms * 0.5 { g.shader_stops += 1; }
            }
            "settings:" => g.steady30 = rest.split_whitespace().any(|s| s == "NCAA_PLAY_FPS=30"),
            "event" => g.turned30 |= rest.starts_with("play_fps=30"),
            "game" if rest.starts_with("files on: hard disk") => g.hard_disk = true,
            "power:" => g.battery = rest.starts_with("on battery"),
            _ => {}
        }
    }
    let scene = |s: [f64; 6]| if s[0] < 1.0 { Scene::default() } else {
        Scene { frames: s[0], fps: s[0] / s[1], low1: if s[5] > 0.0 { s[4] / s[5] } else { 0.0 }, render: s[2] / s[0], gpu: s[3] / s[0] } };
    (g.play, g.cutscene) = (scene(play), scene(cut));
    (g.play.frames + g.cutscene.frames >= 1800.0).then_some(g)
}

/// The newest log in run\perf that holds a match.
pub fn last_game(dir: &Path) -> Option<Game> {
    let mut logs: Vec<_> = fs::read_dir(dir).ok()?.flatten().map(|e| e.path())
        .filter(|p| p.file_name().and_then(|n| n.to_str()).is_some_and(|n| n.starts_with("perf-") && n.ends_with(".txt"))).collect();
    logs.sort();
    logs.iter().rev().take(5).find_map(|p| read_log(&String::from_utf8_lossy(&fs::read(p).ok()?)))
}

impl Game {
    /// The rate plays were asked to run at.
    pub fn target(&self) -> f64 { if self.steady30 { 30.0 } else { 60.0 } }

    /// What an average play frame waited for, as tools/perf_report.py says it.
    pub fn limit(&self) -> Limit {
        let (s, target) = if self.play.frames >= 600.0 { (&self.play, self.target()) } else { (&self.cutscene, 30.0) };
        if s.frames < 600.0 || s.fps >= target * 0.97 { return Limit::None; }
        if s.gpu > 1000.0 / target * 0.85 { Limit::Card } else { Limit::Processor }
    }

    pub fn lines(&self) -> Vec<String> {
        let mut l = vec![];
        let part = |name: &str, s: &Scene| format!("{name} ran at {:.0} FPS, the slowest moments at {:.0}", s.fps, s.low1);
        if self.play.frames >= 600.0 { l.push(part("Plays", &self.play)); }
        if self.cutscene.frames >= 600.0 { l.push(part("Cutscenes", &self.cutscene)); }
        if self.turned30 { l.push("Automatic went to a steady 30 in plays: the PC did not keep 60.".into()); }
        l.push(match self.limit() {
            Limit::None => "This PC keeps up with the game.".to_owned(),
            Limit::Card => "The graphics card was the limit.".to_owned(),
            Limit::Processor => "The processor was the limit.".to_owned(),
        });
        if self.shader_stops > 3 { l.push(format!("{} stops came from preparing pictures for the first time. They do not come back.", self.shader_stops)); }
        if self.battery { l.push("The PC ran on its battery, which slows most laptops down.".into()); }
        if self.hard_disk && self.stops > 30 { l.push("The game's files are on a hard disk. On an SSD the pauses when a scene loads are shorter.".into()); }
        l
    }
}

/* ---- what to choose ---- */

/// The settings that suit this PC. `picture` lists changes to the Picture screen's options: (variable, value).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Advice {
    pub options: Options,
    pub picture: Vec<(&'static str, &'static str)>,
    pub why: String,
}

/// From the last game where there is one: it is a measurement. Otherwise from the processor, which is a guess.
/// A slow PC gets the game's original picture, and the options that cost the card time are set back.
pub fn advice(pc: &Pc, game: Option<&Game>) -> Advice {
    const PLAIN: [(&str, &str); 6] = [("RSX_SCALE", "1"), ("RSX_AA", "off"), ("RSX_SHADOWS", "1"), ("RSX_GRASS", "off"), ("RSX_AO", "0"), ("RSX_VOLUMETRIC", "0")];
    let mut a = Advice::default();
    let few = pc.threads > 0 && pc.threads <= 4;
    a.options.chosen[PRIORITY] = usize::from(few);
    match game.map(|g| (g, g.limit())) {
        Some((g, Limit::None)) if g.target() == 60.0 && !g.turned30 => {
            a.options.chosen[PLAYS] = 0;
            a.why = "The last game held 60 in plays, so nothing needs to change.".into();
        }
        Some((_, Limit::Card)) => {
            a.options.chosen[PLAYS] = 1;
            a.picture = PLAIN.to_vec();
            a.why = "The graphics card was the limit in the last game: the original 720p picture without extras costs it the least.".into();
        }
        Some((g, _)) => {
            a.options.chosen[PLAYS] = if g.turned30 || g.steady30 || g.play.fps < 50.0 { 2 } else { 1 };
            a.picture = vec![("RSX_FPS", "0")];
            a.why = "The processor was the limit in the last game, so plays are held to a steady 30 where 60 did not hold, and the frame rate goes back to the original: the pictures in between take processor time. The other picture options cost the processor nothing and stay as they are.".into();
        }
        None => {
            a.options.chosen[PLAYS] = 1;
            a.picture = PLAIN.to_vec(); a.picture.extend(first_picture(pc));       /* the plain picture first, so that every option has a value */
            a.why = if pc.slow() {
                "No game has been measured yet. This processor is on the slow side for the game, so it starts at the original frame rate and switches to a steady 30 by itself if 60 does not hold. The picture is chosen from the graphics card's memory and the display.".into()
            } else {
                "No game has been measured yet, so the picture is chosen from the graphics card's memory and the display. Play one game, then look here again: the measurements say more.".into()
            };
        }
    }
    a
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pc_with(card_mb: u64, threads: u32, speed: u32, screen: u32) -> Pc {
        Pc { threads, cores: threads, speed, screen, cards: vec![Card { name: "card".into(), memory_mb: card_mb }], ..Pc::default() }
    }
    fn value(p: &[(&'static str, &'static str)], name: &str) -> Option<&'static str> { p.iter().rev().find(|x| x.0 == name).map(|x| x.1) }

    #[test]
    fn first_picture_goes_by_the_card_and_the_display() {
        /* a strong card on a 4K display, on a 1440p display, on a display of unknown height */
        assert_eq!(value(&first_picture(&pc_with(12010, 24, 100, 2160)), "RSX_SCALE"), Some("2160p"));
        assert_eq!(value(&first_picture(&pc_with(12010, 24, 100, 1440)), "RSX_SCALE"), Some("1440p"));
        assert_eq!(value(&first_picture(&pc_with(12010, 24, 100, 0)), "RSX_SCALE"), Some("1440p"));
        /* 8 GB: 1440p at most; 6 GB and 4 GB: 1080p; 2 GB and a chip in the processor: the original */
        assert_eq!(value(&first_picture(&pc_with(8192, 12, 80, 2160)), "RSX_SCALE"), Some("1440p"));
        assert_eq!(value(&first_picture(&pc_with(6144, 12, 80, 2160)), "RSX_SCALE"), Some("1080p"));
        assert_eq!(value(&first_picture(&pc_with(4096, 8, 70, 1080)), "RSX_AA"), Some("fxaa"));
        assert_eq!(first_picture(&pc_with(2017, 8, 70, 1080)), vec![("RSX_SCALE", "1"), ("RSX_FPS", "max")]);
        assert_eq!(first_picture(&pc_with(128, 8, 70, 1080)), vec![("RSX_SCALE", "1"), ("RSX_FPS", "max")]);
        /* never above the display: a 6 GB card on a 768-line laptop panel stays at the original */
        assert_eq!(value(&first_picture(&pc_with(6144, 8, 70, 768)), "RSX_SCALE"), Some("1"));
        /* a slow processor: the original rate, and the picture the card allows */
        assert_eq!(value(&first_picture(&pc_with(12010, 4, 100, 2160)), "RSX_FPS"), Some("0"));
        assert_eq!(value(&first_picture(&pc_with(12010, 4, 100, 2160)), "RSX_SCALE"), Some("2160p"));
        assert_eq!(first_picture(&pc_with(2017, 12, 45, 2160)), vec![("RSX_SCALE", "1"), ("RSX_FPS", "0")]);
        /* every name and value is one the Picture screen knows is checked in main.rs */
    }

    const HEAD: &str = "NCAA Football 14 recompilation, performance log 1\r\ncpu: Intel(R) Core(TM) i5-4670K CPU @ 3.40GHz, 4 cores, 4 threads, usable 4, avx2 yes\r\n\
        gpu in use: NVIDIA GeForce GTX 760, 2017 MB, driver 30.0.14.7514, vendor 10DE device 1187\r\npower: plugged in, battery none\r\n\
        game files on: hard disk, shader cache on: hard disk\r\nsettings: GCM_SEMA_ACQUIRE=1 RSX_FPS=0\r\n";

    fn rows(scene: &str, fps: f64, low1: f64, render: f64, gpu: f64, n: usize) -> String {
        (0..n).map(|i| format!("frames at={} scene={scene} frames={:.0} fps={fps} low1={low1} p50=1 worst=90 over25=3 over38=2 over50=1 over100=1 draws=1500 \
            render={render} gpuwait=0.50 present=0.20 hold=2.00 gpu={gpu} shaders=0 shader_ms=0\r\n", i * 10, fps * 10.0)).collect()
    }

    #[test]
    fn options() {
        assert_eq!(Options::default().text(), "NCAA_PLAY_FPS=auto\nNCAA_PRIORITY=normal\n");
        let o = Options::read("NCAA_PLAY_FPS=30\r\nNCAA_PRIORITY=high\nPATH=x\n");
        assert_eq!(o.chosen, [2, 1]);
        assert!(Options::read(&o.text()) == o);
        assert!(Options::read("NCAA_PLAY_FPS=900\nNCAA_PRIORITY=\n") == Options::default());
    }

    #[test]
    fn logs() {
        assert!(read_log(HEAD).is_none());
        assert!(read_log(&(HEAD.to_owned() + &rows("play", 60.0, 50.0, 4.0, 3.0, 2))).is_none(), "20 seconds are no measurement");
        /* A slow processor: 41 FPS in plays, the card far from its limit. */
        let g = read_log(&(HEAD.to_owned() + &rows("play", 41.0, 22.0, 9.0, 6.0, 30) + &rows("cutscene", 29.0, 17.0, 8.0, 7.0, 8)
            + "slow at=31.0 scene=play ms=400 render=390.0 gpuwait=0.0 hold=0.0 shaders=3 shader_ms=380.0 disk_ms=0.0 draws=1700\r\n")).unwrap();
        assert!((g.play.fps - 41.0).abs() < 0.01 && (g.play.low1 - 22.0).abs() < 0.01 && (g.play.render - 8.3).abs() < 0.01);
        assert!(g.hard_disk && !g.battery && !g.steady30 && g.stops == 38 && g.shader_stops == 1);
        assert_eq!(g.limit(), Limit::Processor);
        let pc = Pc { threads: 4, cores: 4, speed: 45, ..Default::default() };
        let a = advice(&pc, Some(&g));
        assert_eq!((a.options.chosen, a.picture.as_slice()), ([2, 1], &[("RSX_FPS", "0")][..]));
        /* The card: 15 ms of a 16.7 ms frame. */
        let g = read_log(&(HEAD.to_owned() + &rows("play", 44.0, 30.0, 3.0, 15.0, 30))).unwrap();
        assert_eq!(g.limit(), Limit::Card);
        assert_eq!(advice(&pc, Some(&g)).picture[0], ("RSX_SCALE", "1"));
        /* Held to 30 and reaching it, and a fast PC at 60. */
        let g = read_log(&(HEAD.replace("RSX_FPS=0", "NCAA_PLAY_FPS=30") + &rows("play", 29.9, 27.0, 9.0, 6.0, 30))).unwrap();
        assert!(g.steady30 && g.limit() == Limit::None && advice(&pc, Some(&g)).options.chosen[PLAYS] == 2);
        let g = read_log(&(HEAD.to_owned() + &rows("play", 59.9, 51.0, 2.0, 3.0, 30) + "event play_fps=30 at=200 too many late frames at 60\r\n")).unwrap();
        assert!(g.turned30 && advice(&pc, Some(&g)).options.chosen[PLAYS] == 2);
        let g = read_log(&(HEAD.to_owned() + &rows("play", 59.9, 51.0, 2.0, 3.0, 30))).unwrap();
        let fast = Pc { threads: 24, cores: 12, speed: 100, ..Default::default() };
        assert_eq!((advice(&fast, Some(&g)).options.chosen, advice(&fast, None).options.chosen), ([0, 0], [1, 0]));
        assert!(advice(&pc, None).picture.contains(&("RSX_SCALE", "1")) && advice(&pc, None).picture.contains(&("RSX_FPS", "0")) && value(&advice(&fast, None).picture, "RSX_FPS") == Some("max")      /* a fast PC with no game yet: the first picture (first_picture) */);
        assert!(pc.slow() && !fast.slow() && Pc { threads: 8, speed: 45, ..Default::default() }.slow() && !Pc::default().slow());
    }

    #[test]
    fn this_pc() {
        { let pc = pc(); println!("this PC: {:?}, display {} lines; first picture: {:?}; options: {:?}", pc.lines(), pc.screen, first_picture(&pc), advice(&pc, None).options); }
        let p = pc();
        assert!(p.threads >= 1 && p.cores >= 1 && p.cores <= p.threads && p.memory_mb > 512 && p.speed > 0, "{p:?}");
        assert!(!p.cpu.is_empty() && !p.cpu.contains("  "), "{p:?}");
        assert!(p.lines().len() == 3 + usize::from(!p.avx2));
        eprintln!("core speed {:.1}, {}% of the reference; {:?}", core_speed(), p.speed, p.cards);
    }
}
