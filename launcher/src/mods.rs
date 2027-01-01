//! The mods: what is installed, in which order, and the installer for .cfbrmod packages (docs/mods.md).
//!
//! A mod is a folder in `mods`, with mod.json and the files it brings below `assets`, `disc`, `update` and `saves`. The game
//! takes them from there (game/mods.cpp), so the player's game files are never changed. `mods/mods.txt` names the
//! mods, one per line, "on <id>" or "off <id>", and the last one in the list wins. A package is a ZIP of such a
//! folder. It is unpacked beside its final place and moved there when it was read to its end and every checksum fits.

use flate2::{read::DeflateDecoder, Crc};
use std::{
    collections::{HashMap, HashSet},
    fs,
    io::{self, BufReader, Read, Seek, SeekFrom, Write},
    os::windows::ffi::OsStrExt,
    path::{Path, PathBuf},
    sync::atomic::{AtomicBool, AtomicU64, Ordering::Relaxed},
};

const FORMAT: u64 = 1;
const GAME: &str = "BLUS31159 01.02";
const STOPPED: &str = "Stopped. Nothing was changed.";
const DAMAGED: &str = "The mod package is damaged. Download or copy it again.";

#[derive(Debug, Clone, Default, PartialEq)]
pub struct About { pub id: String, pub name: String, pub version: String, pub author: String, pub needs: Vec<String> }

impl About {
    fn read(text: &[u8]) -> Result<About, String> {
        let v: serde_json::Value = serde_json::from_slice(text).map_err(|e| format!("Its mod.json cannot be read: {e}"))?;
        let s = |k: &str| v.get(k).and_then(|x| x.as_str()).unwrap_or_default().trim().to_owned();
        match v.get("format").and_then(|f| f.as_u64()) {
            Some(FORMAT) => {}
            Some(n) if n > FORMAT => return Err("This mod needs a newer version of this program.".into()),
            _ => return Err("Its mod.json does not name the format.".into()),
        }
        if s("game") != GAME { return Err(format!("This mod is for another game or version ({}), not for {GAME}.", s("game"))); }
        let a = About { id: s("id"), name: s("name"), version: s("version"), author: s("author"),
            needs: v.get("needs").and_then(|n| n.as_array()).into_iter().flatten().filter_map(|n| n.as_str()).map(str::to_owned).collect() };
        if !good_id(&a.id) || a.name.is_empty() { return Err("Its mod.json needs a name, and an id of small letters, digits, - and dots.".into()); }
        Ok(a)
    }
    pub fn title(&self) -> String { format!("{} {}", self.name, self.version).trim().to_owned() }
}

/// An id is a folder name too.
fn good_id(id: &str) -> bool {
    id.starts_with(|c: char| c.is_ascii_lowercase() || c.is_ascii_digit()) && id.len() <= 60 && safe(id)
        && id.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-' || c == '.')
        && ![".part", ".old", ".txt"].iter().any(|e| id.ends_with(e))
}

/// Names that Windows takes as they are, and that stay below the folder they are put in.
fn safe(path: &str) -> bool {
    const DEVICES: [&str; 22] = ["CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"];
    path.split('/').all(|p| {
        let stem = p.split('.').next().unwrap_or("").to_ascii_uppercase();
        !p.is_empty() && !p.chars().any(|c| c.is_control() || "<>:\"|?*\\".contains(c)) && !p.ends_with(['.', ' ']) && !DEVICES.contains(&stem.as_str())
    })
}

/// Setup makes the PC program from the player's own EBOOT.ELF. A program in a mod would do nothing, or make trouble.
fn program(path: &str) -> bool {
    let p = path.to_ascii_lowercase();
    p.ends_with("/eboot.bin") || [".elf", ".self", ".sprx", ".exe", ".dll"].iter().any(|e| p.ends_with(e))
}

fn wanted(path: &str) -> bool {
    let p = path.to_ascii_lowercase();
    (["disc/ps3_game/", "update/", "assets/"].iter().any(|t| p.starts_with(t)) || (p.starts_with("saves/blus31159") && p.matches('/').count() > 1)) && !program(path)
}

/// What a mod's file replaces. A single file of the game goes by a number made from its name (game/mods.cpp), whether the
/// mod has it in assets or in a folder of DLC. Every other file goes by its place. `path` is in small letters.
fn replaces(path: &str) -> String {
    let p = path.strip_suffix(".edat").unwrap_or(path);
    let name = p.rsplit('/').next().unwrap_or(p);
    let single = p.starts_with("assets/") || (p.ends_with(".ast") && p.strip_prefix("update/usrdir/dlc/").is_some_and(|r| r.contains('/')));
    if !single { return path.into(); }
    let stem = name.rsplit_once('.').map_or(name, |n| n.0).to_ascii_uppercase();
    let known = stem.strip_prefix("__ASSET__").filter(|h| h.len() == 16).and_then(|h| u64::from_str_radix(h, 16).ok());
    format!("#{:016x}", known.unwrap_or_else(|| stem.bytes().fold(0xCBF2_9CE4_8422_2325, |h, c| (h ^ c as u64).wrapping_mul(0x0100_0000_01B3))))
}

struct Entry { path: String, at: u64, packed: u64, size: u64, method: u16, crc: u32 }

pub struct Package { pub about: About, pub file: PathBuf, files: Vec<Entry>, json: Vec<u8>, pub skipped: usize }

#[derive(Default)]
pub struct Progress { pub done: AtomicU64, pub total: AtomicU64, pub stop: AtomicBool }

pub fn size(bytes: u64) -> String {
    if bytes >= 1 << 30 { format!("{:.1} GB", bytes as f64 / (1u64 << 30) as f64) } else { format!("{} MB", bytes.div_ceil(1 << 20)) }
}

fn told(what: &str, at: &Path, e: io::Error) -> String { format!("{what} {}: {e}", at.display()) }
fn unread(e: io::Error) -> String { if e.kind() == io::ErrorKind::UnexpectedEof { DAMAGED.into() } else { format!("The mod package could not be read: {e}") } }

#[link(name = "kernel32")]
extern "system" {
    fn GetDiskFreeSpaceExW(dir: *const u16, free: *mut u64, total: *mut u64, all: *mut u64) -> i32;
}

fn free_space(dir: &Path) -> Option<u64> {
    let wide: Vec<u16> = dir.as_os_str().encode_wide().chain([0]).collect();
    let mut free = 0u64;
    (unsafe { GetDiskFreeSpaceExW(wide.as_ptr(), &mut free, std::ptr::null_mut(), std::ptr::null_mut()) } != 0).then_some(free)
}

fn n16(b: &[u8], i: usize) -> u64 { u16::from_le_bytes(b[i..i + 2].try_into().unwrap()) as u64 }
fn n32(b: &[u8], i: usize) -> u64 { u32::from_le_bytes(b[i..i + 4].try_into().unwrap()) as u64 }
fn n64(b: &[u8], i: usize) -> u64 { u64::from_le_bytes(b[i..i + 8].try_into().unwrap()) }

/// The ZIP's list of files, also of one larger than 4 GB.
fn list_zip(f: &mut fs::File) -> Result<Vec<Entry>, String> {
    let not = || "This file is not a mod package (.cfbrmod). A PS3 package (.pkg) becomes one with tools\\make_mod.py.".to_owned();
    let len = f.metadata().map_err(unread)?.len();
    let mut read = |at: u64, n: u64| -> Result<Vec<u8>, String> {
        if at.checked_add(n).is_none_or(|e| e > len) { return Err(DAMAGED.into()); }
        let mut b = vec![0u8; n as usize];
        f.seek(SeekFrom::Start(at)).and_then(|_| f.read_exact(&mut b)).map_err(unread)?;
        Ok(b)
    };
    if len < 22 || read(0, 4)? != b"PK\x03\x04" { return Err(not()); }
    let n = len.min(66_000);
    let tail = read(len - n, n)?;
    let end = (0..=tail.len() - 22).rev().find(|&i| &tail[i..i + 4] == b"PK\x05\x06").ok_or(DAMAGED)?;
    let (mut count, mut bytes, mut at) = (n16(&tail, end + 10), n32(&tail, end + 12), n32(&tail, end + 16));
    if end >= 20 && &tail[end - 20..end - 16] == b"PK\x06\x07" {
        let e = read(n64(&tail, end - 12), 56)?;
        if &e[..4] != b"PK\x06\x06" { return Err(DAMAGED.into()); }
        (count, bytes, at) = (n64(&e, 32), n64(&e, 40), n64(&e, 48));
    }
    if bytes > 256 << 20 { return Err(DAMAGED.into()); }
    let dir = read(at, bytes)?;
    let (mut all, mut i) = (vec![], 0);
    for _ in 0..count {
        if i + 46 > dir.len() || &dir[i..i + 4] != b"PK\x01\x02" { return Err(DAMAGED.into()); }
        let (name, extra, note) = (n16(&dir, i + 28) as usize, n16(&dir, i + 30) as usize, n16(&dir, i + 32) as usize);
        let next = i + 46 + name + extra + note;
        if next > dir.len() { return Err(DAMAGED.into()); }
        if n16(&dir, i + 8) & 1 != 0 { return Err("This mod package has a password.".into()); }
        let (mut packed, mut size, mut at) = (n32(&dir, i + 20), n32(&dir, i + 24), n32(&dir, i + 42));
        let mut x = &dir[i + 46 + name..i + 46 + name + extra];
        while x.len() >= 4 {
            let n = n16(x, 2) as usize;
            if 4 + n > x.len() { break; }
            if n16(x, 0) == 1 {
                let mut big = x[4..4 + n].chunks_exact(8);
                for v in [&mut size, &mut packed, &mut at] {
                    if *v == u32::MAX as u64 { *v = n64(big.next().ok_or(DAMAGED)?, 0); }
                }
            }
            x = &x[4 + n..];
        }
        let path = String::from_utf8_lossy(&dir[i + 46..i + 46 + name]).replace('\\', "/");
        if at.checked_add(packed).is_none_or(|e| e > len) { return Err(DAMAGED.into()); }
        if !path.ends_with('/') { all.push(Entry { path, at, packed, size, method: n16(&dir, i + 10) as u16, crc: n32(&dir, i + 16) as u32 }); }
        i = next;
    }
    Ok(all)
}

/// Copies one file out of the package. Its length and checksum must be the ones in the list.
fn copy_out(f: &mut fs::File, e: &Entry, to: &mut dyn Write, buf: &mut [u8], pr: &Progress) -> Result<(), String> {
    let mut h = [0u8; 30];
    f.seek(SeekFrom::Start(e.at)).and_then(|_| f.read_exact(&mut h)).map_err(unread)?;
    if &h[..4] != b"PK\x03\x04" { return Err(DAMAGED.into()); }
    f.seek(SeekFrom::Current((n16(&h, 26) + n16(&h, 28)) as i64)).map_err(unread)?;
    let raw = f.take(e.packed);
    let mut from: Box<dyn Read> = match e.method {
        0 => Box::new(raw),
        8 => Box::new(DeflateDecoder::new(BufReader::with_capacity(1 << 20, raw))),
        _ => return Err("The mod package uses a compression this program does not read. Pack it as a plain ZIP.".into()),
    };
    let (mut crc, mut done) = (Crc::new(), 0u64);
    loop {
        if pr.stop.load(Relaxed) { return Err(STOPPED.into()); }
        let n = match from.read(buf) { Ok(n) => n, Err(x) if e.method == 8 && x.kind() != io::ErrorKind::Other => return Err(format!("{DAMAGED} ({})", e.path)), Err(x) => return Err(unread(x)) };
        if n == 0 { break; }
        done += n as u64;
        if done > e.size { return Err(DAMAGED.into()); }
        crc.update(&buf[..n]);
        to.write_all(&buf[..n]).map_err(|x| format!("Could not write {}: {x}", e.path))?;
        pr.done.fetch_add(n as u64, Relaxed);
    }
    if done != e.size || crc.sum() != e.crc { return Err(format!("{DAMAGED} ({})", e.path)); }
    Ok(())
}

/// Reads mod.json and the list of files.
pub fn open(file: &Path) -> Result<Package, String> {
    let mut f = fs::File::open(file).map_err(unread)?;
    let mut files = list_zip(&mut f)?;
    let i = files.iter().position(|e| e.path == "mod.json").ok_or("This ZIP is not a mod: it has no mod.json.")?;
    let about = files.remove(i);
    if about.size > 1 << 20 { return Err(DAMAGED.into()); }
    let mut json = vec![];
    copy_out(&mut f, &about, &mut json, &mut vec![0; 1 << 16], &Progress::default())?;
    let about = About::read(&json)?;
    if let Some(e) = files.iter().find(|e| !safe(&e.path)) { return Err(format!("The mod has a file name that cannot be used here: {}", e.path)); }
    let all = files.len();
    files.retain(|e| wanted(&e.path));
    let mut seen = HashSet::new();
    if let Some(e) = files.iter().find(|e| !seen.insert(e.path.to_ascii_lowercase())) { return Err(format!("The mod has a file twice: {}", e.path)); }
    if files.is_empty() { return Err("The mod brings no files for the game.".into()); }
    files.sort_by_key(|e| e.at);
    Ok(Package { about, file: file.into(), skipped: all - files.len(), files, json })
}

impl Package {
    pub fn bytes(&self) -> u64 { self.files.iter().map(|f| f.size).sum() }
    pub fn count(&self) -> usize { self.files.len() }
    /// Brings whole archives of the game, as College Football Revamped does. Mods of single files go on top of such a one.
    fn whole(&self) -> bool { self.files.iter().any(|f| f.path.to_ascii_lowercase().contains("/usrdir/qkl_") || f.path.to_ascii_lowercase().contains("/dlc/qkl_")) }
}

/// The longest path of a file that the game can open (Windows' own limit, less the ending of the copies that the game makes).
const LONGEST: usize = 250;

/// What an install or a removal left behind that broke off: the PC was switched off, or this program was closed.
/// Every step moves a whole folder, so either the old version is still whole, or the new one is in place.
pub fn tidy(dir: &Path) {
    for d in fs::read_dir(dir).into_iter().flatten().flatten() {
        let (at, name) = (d.path(), d.file_name().to_string_lossy().into_owned());
        if let Some(id) = name.strip_suffix(".old").filter(|i| good_id(i)) {
            if !dir.join(id).exists() && at.join("mod.json").is_file() { let _ = fs::rename(&at, dir.join(id)); } else { let _ = fs::remove_dir_all(&at); }
        }
        /* An hour: another launcher may be at work on it. */
        let left = d.metadata().and_then(|m| m.modified()).ok().and_then(|t| t.elapsed().ok()).is_some_and(|t| t.as_secs() > 3600);
        if left && name.strip_suffix(".part").is_some_and(good_id) { let _ = fs::remove_dir_all(&at); }
    }
}

/// Unpacks the mod to `dir`/<id> and switches it on. A version that is there gives way, and keeps its place in the list.
/// A new one comes on top of the others, and one with whole archives below them: it would hide what they change.
pub fn install(p: &Package, dir: &Path, pr: &Progress) -> Result<PathBuf, String> {
    let (to, part, old) = (dir.join(&p.about.id), dir.join(format!("{}.part", p.about.id)), dir.join(format!("{}.old", p.about.id)));
    if let Some(f) = p.files.iter().find(|f| to.join(&f.path).as_os_str().encode_wide().count() > LONGEST) {
        return Err(format!("The folder {} lies too deep: with {} the path is longer than Windows allows. Move this program to a shorter place, such as C:\\Games\\NCAA14.", dir.display(), f.path));
    }
    if old.exists() && !to.exists() { let _ = fs::rename(&old, &to); }
    for d in [&part, &old] { if d.exists() { fs::remove_dir_all(d).map_err(|e| told("Could not remove", d, e))?; } }
    fs::create_dir_all(&part).map_err(|e| told("Could not make the folder", &part, e))?;
    let need = p.bytes() + (64 << 20);
    pr.total.store(p.bytes().max(1), Relaxed);
    let work = || -> Result<(), String> {
        if let Some(free) = free_space(dir).filter(|f| *f < need) { return Err(format!("{} are free on the drive of {}. The mod needs {}.", size(free), dir.display(), size(need))); }
        let mut f = fs::File::open(&p.file).map_err(unread)?;
        /* Large pieces: on a hard drive that holds the package too, every switch from reading to writing is a seek. */
        let mut buf = vec![0u8; 32 << 20];
        for e in &p.files {
            let at = part.join(&e.path);
            if let Some(up) = at.parent() { fs::create_dir_all(up).map_err(|e| told("Could not make the folder", up, e))?; }
            let mut out = fs::File::create(&at).map_err(|x| told("Could not write", &at, x))?;
            copy_out(&mut f, e, &mut out, &mut buf, pr)?;
        }
        fs::write(part.join("mod.json"), &p.json).map_err(|x| told("Could not write", &part, x))?;
        if to.exists() { fs::rename(&to, &old).map_err(|e| told("Could not replace", &to, e))?; }
        fs::rename(&part, &to).map_err(|e| { let _ = fs::rename(&old, &to); told("Could not write", &to, e) })
    };
    if let Err(e) = work() { let _ = fs::remove_dir_all(&part); return Err(e); }
    let _ = fs::remove_dir_all(&old);
    let had = names(dir).iter().any(|n| n.0 == p.about.id);
    let mut now = list(dir);
    if let Some(i) = now.iter().position(|m| m.about.id == p.about.id) {
        now[i].on = true;
        if !had { let m = now.remove(i); if p.whole() { now.insert(0, m); } else { now.push(m); } }
    }
    save(dir, &now)?;
    Ok(to)
}

/// `files`: what it replaces, and the name to show for that. `notes`: what the game said about it at its last start.
pub struct Mod { pub about: About, pub on: bool, files: HashMap<String, String>, count: usize, pub bytes: u64, pub problem: Option<String>, pub notes: Vec<Note> }
pub struct Note { pub bad: bool, pub text: String }

impl Mod {
    pub fn count(&self) -> usize { self.count }
    pub fn trouble(&self) -> bool { self.problem.is_some() || self.notes.iter().any(|n| n.bad) }
}

/// The report of the last start (game/mods.cpp): id, kind and text on each line. A mod that was installed after it has none.
fn notes(dir: &Path, id: &str) -> Vec<Note> {
    let report = dir.join(".cache").join("report.txt");
    let time = |p: &Path| fs::metadata(p).and_then(|m| m.modified()).ok();
    if time(&dir.join(id)) > time(&report) { return vec![]; }
    String::from_utf8_lossy(&fs::read(&report).unwrap_or_default()).lines().filter_map(|l| {
        let mut p = l.splitn(3, '\t');
        match (p.next(), p.next(), p.next()) { (Some(i), Some(kind @ ("bad" | "info")), Some(text)) if i == id => Some(Note { bad: kind == "bad", text: text.into() }), _ => None }
    }).collect()
}

fn files_below(dir: &Path, at: &str, out: &mut Mod) {
    for f in fs::read_dir(dir).into_iter().flatten().flatten() {
        let path = format!("{at}/{}", f.file_name().to_string_lossy().to_ascii_lowercase());
        match f.metadata() {
            Ok(m) if m.is_dir() => files_below(&f.path(), &path, out),
            Ok(m) if !path.ends_with(".dec") => {
                out.bytes += m.len();
                out.count += 1;
                let name = path.rsplit('/').next().unwrap_or(&path).to_owned();
                out.files.insert(replaces(&path), name);
            }
            _ => {}
        }
    }
}

/// What mods.txt says, also after an editor put its mark at the beginning.
fn names(dir: &Path) -> Vec<(String, bool)> {
    let text = String::from_utf8_lossy(&fs::read(dir.join("mods.txt")).unwrap_or_default()).into_owned();
    let mut names: Vec<(String, bool)> = vec![];
    for l in text.trim_start_matches('\u{feff}').lines() {
        if let Some((on @ ("on" | "off"), id)) = l.trim().split_once(' ') { if !names.iter().any(|n| n.0 == id) { names.push((id.into(), on == "on")); } }
    }
    names
}

/// The installed mods in their order. A folder that someone put there by hand comes last, switched off.
pub fn list(dir: &Path) -> Vec<Mod> {
    let mut names = names(dir);
    let mut found: Vec<String> = fs::read_dir(dir).into_iter().flatten().flatten().filter(|d| d.path().join("mod.json").is_file())
        .map(|d| d.file_name().to_string_lossy().into_owned()).filter(|n| !n.starts_with('.') && !n.ends_with(".part") && !n.ends_with(".old")).collect();
    found.sort();
    names.retain(|n| found.contains(&n.0));
    for id in found { if !names.iter().any(|n| n.0 == id) { names.push((id, false)); } }
    names.into_iter().map(|(id, on)| {
        let at = dir.join(&id);
        let (about, problem) = match fs::read(at.join("mod.json")).map_err(|e| e.to_string()).and_then(|b| About::read(&b)) {
            Ok(a) => (About { id: id.clone(), ..a }, None),
            Err(e) => (About { name: id.clone(), id, ..About::default() }, Some(e)),
        };
        let notes = notes(dir, &about.id);
        let mut m = Mod { about, on: on && problem.is_none(), files: HashMap::new(), count: 0, bytes: 0, problem, notes };
        for top in ["disc", "update", "assets"] { files_below(&at.join(top), top, &mut m); }
        m
    }).collect()
}

/// The list as the game reads it.
pub fn save(dir: &Path, all: &[Mod]) -> Result<(), String> {
    let text: String = all.iter().map(|m| format!("{} {}\n", if m.on { "on" } else { "off" }, m.about.id)).collect();
    let (to, part) = (dir.join("mods.txt"), dir.join("mods.txt.part"));
    fs::create_dir_all(dir).and_then(|_| fs::write(&part, text)).and_then(|_| fs::rename(&part, &to)).map_err(|e| told("Could not write", &to, e))
}

pub fn remove(dir: &Path, id: &str) -> Result<(), String> {
    if !good_id(id) { return Err(format!("{id} is not a mod.")); }
    /* Out of the way first: a file in use then stops it before anything is gone. */
    let (at, old) = (dir.join(id), dir.join(format!("{id}.old")));
    let _ = fs::remove_dir_all(&old);
    fs::rename(&at, &old).map_err(|e| told("Could not remove", &at, e))?;
    let _ = fs::remove_file(old.join("mod.json"));          /* so that tidy does not take it for the version before an install */
    fs::remove_dir_all(&old).map_err(|e| told("Could not remove all of", &old, e))?;
    save(dir, &list(dir))
}

/// Mods that are on and bring the same files, one line per pair. The game puts lists of uniform parts together (game/mods.cpp).
pub fn clashes(all: &[Mod]) -> Vec<String> {
    let on: Vec<&Mod> = all.iter().filter(|m| m.on).collect();
    let mut out = vec![];
    for (i, a) in on.iter().enumerate() {
        for b in &on[i + 1..] {
            let mut same: Vec<&str> = b.files.iter().filter(|f| a.files.contains_key(f.0) && !(f.0.starts_with('#') && f.1.contains("_mixandmatch."))).map(|f| f.1.as_str()).collect();
            if same.is_empty() { continue; }
            same.sort();
            let what = if same.len() > 3 { format!("{} files", same.len()) } else { same.join(", ") };
            out.push(format!("{} and {} both change {what}. The game uses {}, because it is higher in the list.", a.about.name, b.about.name, b.about.name));
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A ZIP as tools write it. `big`: with the fields for files over 4 GB, as Python writes them for every large file.
    fn zip(files: &[(&str, &[u8])], deflate: bool, big: bool) -> Vec<u8> {
        let (mut out, mut dir) = (vec![], vec![]);
        for (name, data) in files {
            let mut crc = Crc::new();
            crc.update(data);
            let body = if deflate {
                let mut e = flate2::write::DeflateEncoder::new(vec![], flate2::Compression::fast());
                e.write_all(data).unwrap();
                e.finish().unwrap()
            } else { data.to_vec() };
            let at = out.len() as u64;
            let sizes = |v: &mut Vec<u8>| {
                if big { v.extend([0xff; 8]) } else { v.extend((body.len() as u32).to_le_bytes()); v.extend((data.len() as u32).to_le_bytes()); }
            };
            let method = if deflate { [8, 0] } else { [0, 0] };
            out.extend(b"PK\x03\x04\x2d\0\0\0"); out.extend(method); out.extend([0; 4]); out.extend(crc.sum().to_le_bytes()); sizes(&mut out);
            out.extend((name.len() as u16).to_le_bytes()); out.extend(3u16.to_le_bytes()); out.extend(name.as_bytes()); out.extend(b"abc"); out.extend(&body);
            dir.extend(b"PK\x01\x02\x2d\0\x2d\0\0\0"); dir.extend(method); dir.extend([0; 4]); dir.extend(crc.sum().to_le_bytes()); sizes(&mut dir);
            let mut extra = vec![];
            if big { extra.extend(1u16.to_le_bytes()); extra.extend(24u16.to_le_bytes()); for v in [data.len() as u64, body.len() as u64, at] { extra.extend(v.to_le_bytes()); } }
            dir.extend((name.len() as u16).to_le_bytes()); dir.extend((extra.len() as u16).to_le_bytes()); dir.extend([0; 10]);
            dir.extend(if big { u32::MAX } else { at as u32 }.to_le_bytes()); dir.extend(name.as_bytes()); dir.extend(&extra);
        }
        let (at, n) = (out.len() as u64, files.len() as u64);
        out.extend(&dir);
        if big {
            let end = out.len() as u64;
            out.extend(b"PK\x06\x06"); out.extend(44u64.to_le_bytes()); out.extend([0; 12]);
            for v in [n, n, dir.len() as u64, at] { out.extend(v.to_le_bytes()); }
            out.extend(b"PK\x06\x07"); out.extend([0; 4]); out.extend(end.to_le_bytes()); out.extend(1u32.to_le_bytes());
        }
        out.extend(b"PK\x05\x06"); out.extend([0; 4]);
        for _ in 0..2 { out.extend(if big { u16::MAX } else { n as u16 }.to_le_bytes()); }
        out.extend(if big { u32::MAX } else { dir.len() as u32 }.to_le_bytes()); out.extend(if big { u32::MAX } else { at as u32 }.to_le_bytes()); out.extend([0; 2]);
        out
    }

    fn json(id: &str, more: &str) -> Vec<u8> { format!("{{\"format\":1,\"game\":\"{GAME}\",\"id\":\"{id}\",\"name\":\"Mod {id}\",\"version\":\"2\"{more}}}").into_bytes() }

    #[test]
    fn names() {
        for id in ["cfbr", "example.helmets-off", "7up"] { assert!(good_id(id), "{id}"); }
        for id in ["", "..", "a/b", "a\\b", "Cfbr", "nul", "a.", "x.part", "mods.txt", "-a"] { assert!(!good_id(id), "{id}"); }
        for p in ["disc/PS3_GAME/USRDIR/qkl_boot.ast", "update/USRDIR/hdcache/__dataversion", "saves/BLUS31159-ROSTER-X/USR-DATA"] { assert!(safe(p) && wanted(p), "{p}"); }
        for p in ["../x", "disc/../x", "/x", "C:/x", "update/a\\..\\b", "update/con", "update/x.", "update//x"] { assert!(!safe(p), "{p}"); }
        for p in ["update/USRDIR/EBOOT.BIN", "disc/PS3_GAME/USRDIR/x.self", "disc/PS3_UPDATE/PS3UPDAT.PUP", "readme.txt", "saves/OTHER/x", "update/x.dll"] { assert!(!wanted(p), "{p}"); }
    }

    #[test]
    fn a_whole_life() {
        let t = std::env::temp_dir().join(format!("ncaa14-mods-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&t);
        let (dir, file) = (t.join("mods"), t.join("a.cfbrmod"));
        fs::create_dir_all(&t).unwrap();
        let big: Vec<u8> = (0..300_000u32).map(|i| (i * 31 % 251) as u8).collect();
        let j = json("cfbr", "");
        let files: [(&str, &[u8]); 6] = [("mod.json", &j), ("disc/PS3_GAME/USRDIR/qkl_boot.ast", &big), ("update/USRDIR/hdcache/__v", b""),
            ("update/USRDIR/EBOOT.BIN", b"program"), ("update/USRDIR/DLC/A.edat", b"edat"), ("saves/BLUS31159-ROSTER-X/USR-DATA", b"roster")];
        for (deflate, large) in [(false, true), (true, false), (false, false)] {
            fs::write(&file, zip(&files, deflate, large)).unwrap();
            let p = open(&file).unwrap();
            assert_eq!((p.about.title().as_str(), p.count(), p.skipped, p.bytes()), ("Mod cfbr 2", 4, 1, 300_010));
            let at = install(&p, &dir, &Progress::default()).unwrap();
            assert_eq!(fs::read(at.join("disc/PS3_GAME/USRDIR/qkl_boot.ast")).unwrap(), big);
            assert_eq!(fs::read(at.join("saves/BLUS31159-ROSTER-X/USR-DATA")).unwrap(), b"roster");
            assert!(!at.join("update/USRDIR/EBOOT.BIN").exists() && !dir.join("cfbr.part").exists() && !dir.join("cfbr.old").exists());
            assert_eq!(fs::read_to_string(dir.join("mods.txt")).unwrap(), "on cfbr\n");
        }
        /* A second mod comes after it and wins. One put there by hand is off, a broken one cannot be switched on. */
        let j = json("grass", "");
        fs::write(&file, zip(&[("mod.json", &j), ("update/USRDIR/dlc/a.EDAT", b"x"), ("update/USRDIR/b", b"y")], true, false)).unwrap();
        install(&open(&file).unwrap(), &dir, &Progress::default()).unwrap();
        for (id, text) in [("byhand", json("byhand", "")), ("broken", b"{".to_vec())] { fs::create_dir_all(dir.join(id)).unwrap(); fs::write(dir.join(id).join("mod.json"), text).unwrap(); }
        let mut all = list(&dir);
        assert_eq!(all.iter().map(|m| (m.about.id.as_str(), m.on, m.count())).collect::<Vec<_>>(), [("cfbr", true, 3), ("grass", true, 2), ("broken", false, 0), ("byhand", false, 0)]);
        assert!(all[2].problem.is_some() && all[3].problem.is_none());
        let c = clashes(&all);
        assert!(c.len() == 1 && c[0].contains("both change a.edat.") && c[0].contains("uses Mod grass"), "{c:?}");
        /* A single file replaces the same one of an earlier mod, whatever folder that has it in. */
        let j = json("jersey", "");
        fs::write(&file, zip(&[("mod.json", &j), ("assets/uga/Uga_Jersey_2016_big.ast", b"x"), ("assets/readme.exe", b"x")], false, false)).unwrap();
        let p = open(&file).unwrap();
        assert_eq!((p.count(), p.skipped), (1, 1));
        install(&p, &dir, &Progress::default()).unwrap();
        fs::create_dir_all(dir.join("cfbr/update/USRDIR/DLC/PACK")).unwrap();
        fs::write(dir.join("cfbr/update/USRDIR/DLC/PACK/UGA_JERSEY_2016_BIG.ast.edat"), b"x").unwrap();
        let c = clashes(&list(&dir));
        assert!(c.len() == 2 && c.iter().any(|c| c.contains("Mod cfbr and Mod jersey both change uga_jersey_2016_big.ast.")), "{c:?}");
        remove(&dir, "jersey").unwrap();
        /* Whole archives go below the mods that are there. A version that is there keeps its place. Two lists of uniform parts do not clash. */
        let whole = json("whole", ",\"needs\":[\"cfbr\"]");
        for _ in 0..2 {
            fs::write(&file, zip(&[("mod.json", &whole), ("disc/PS3_GAME/USRDIR/qkl_misc.ast", b"x"), ("assets/uga_mixandmatch.xml", b"x")], false, false)).unwrap();
            let p = open(&file).unwrap();
            assert_eq!(p.about.needs, ["cfbr"]);
            install(&p, &dir, &Progress::default()).unwrap();
            assert!(fs::read_to_string(dir.join("mods.txt")).unwrap().starts_with("on whole\non cfbr\non grass\n"));
        }
        fs::create_dir_all(dir.join("grass/assets")).unwrap();
        fs::write(dir.join("grass/assets/UGA_MixAndMatch.xml"), b"x").unwrap();
        assert_eq!(clashes(&list(&dir)).len(), 1);
        fs::remove_dir_all(dir.join("grass/assets")).unwrap();
        /* What the game said about them at its last start, and a mark that an editor put in. */
        fs::create_dir_all(dir.join(".cache")).unwrap();
        fs::write(dir.join(".cache/report.txt"), "grass\tok\t2 files\ngrass\tbad\tIt is cut off\nwhole\tinfo\tfine\n").unwrap();
        fs::write(dir.join("mods.txt"), "\u{feff}on whole \r\non cfbr\r\non grass\r\n").unwrap();
        let now = list(&dir);
        assert!(now[0].on && !now[0].trouble() && now[0].notes.len() == 1 && !now[1].trouble() && now[1].notes.is_empty() && now[2].trouble() && now[2].notes[0].text == "It is cut off");
        /* An install that broke off between its two moves, and a removal that broke off. */
        fs::rename(dir.join("whole"), dir.join("whole.old")).unwrap();
        fs::create_dir_all(dir.join("gone.old/disc")).unwrap();
        fs::create_dir_all(dir.join("new.part")).unwrap();
        tidy(&dir);
        assert!(dir.join("whole/mod.json").exists() && !dir.join("whole.old").exists() && !dir.join("gone.old").exists() && dir.join("new.part").exists());
        fs::remove_dir(dir.join("new.part")).unwrap();
        remove(&dir, "whole").unwrap();
        /* A folder that lies too deep is said before anything is written. */
        let deep = t.join("d".repeat(200));
        let e = install(&open(&file).unwrap(), &deep, &Progress::default()).unwrap_err();
        assert!(e.contains("too deep") && !deep.exists(), "{e}");
        assert_eq!(replaces("assets/main_menu.ast"), replaces(&format!("assets/x/__asset__{}.ast", &replaces("assets/main_menu.ast")[1..])));
        assert_eq!(replaces("update/usrdir/dlc/qkl_patch.ast.edat"), "update/usrdir/dlc/qkl_patch.ast.edat");
        all.swap(0, 1);
        all[0].on = false;
        save(&dir, &all).unwrap();
        assert!(clashes(&list(&dir)).is_empty());
        remove(&dir, "broken").unwrap();
        assert!(remove(&dir, "..").is_err() && remove(&dir, "not-there").is_err());
        assert_eq!(fs::read_to_string(dir.join("mods.txt")).unwrap(), "off grass\non cfbr\noff byhand\n");

        /* A damaged, cut-off, foreign or stopped package changes nothing. */
        let j = json("cfbr", "");
        let good = zip(&[("mod.json", &j), ("update/USRDIR/b", &big)], false, false);
        let mut bad = good.clone();
        let n = bad.len() / 2;
        bad[n] ^= 1;
        fs::write(&file, &bad).unwrap();
        let e = install(&open(&file).unwrap(), &dir, &Progress::default()).unwrap_err();
        assert!(e.contains("damaged") && !dir.join("cfbr.part").exists() && dir.join("cfbr/disc").exists(), "{e}");
        fs::write(&file, &good).unwrap();
        let stop = Progress::default();
        stop.stop.store(true, Relaxed);
        assert_eq!(install(&open(&file).unwrap(), &dir, &stop).unwrap_err(), STOPPED);
        assert!(!dir.join("cfbr.part").exists() && dir.join("cfbr/disc").exists());
        for (bytes, why) in [(good[..good.len() - 30].to_vec(), "damaged"), (b"\x7fPKG and some more bytes than a header".to_vec(), "make_mod.py"),
            (zip(&[("a", b"x")], false, false), "no mod.json"), (zip(&[("mod.json", b"{\"format\":2}")], false, false), "newer version"),
            (zip(&[("mod.json", br#"{"format":1,"game":"BLES0"}"#)], false, false), "another game"), (zip(&[("mod.json", &j), ("update/../../x", b"x")], false, false), "file name"),
            (zip(&[("mod.json", &j), ("update/a", b"x"), ("update/A", b"x")], false, false), "twice"), (zip(&[("mod.json", &j), ("update/EBOOT.BIN", b"x")], false, false), "no files")] {
            fs::write(&file, bytes).unwrap();
            let e = open(&file).err().unwrap();
            assert!(e.contains(why), "{why}: {e}");
        }
        fs::remove_dir_all(&t).unwrap();
    }
}

/// A real package, for its time: set NCAA14_TEST_MOD and NCAA14_TEST_MODS (the folder), then
/// `cargo test --release real_mod -- --ignored --nocapture`.
#[cfg(test)]
#[test]
#[ignore]
fn real_mod() {
    let var = |n: &str| PathBuf::from(std::env::var_os(n).unwrap_or_else(|| panic!("set {n}")));
    let t = std::time::Instant::now();
    let p = open(&var("NCAA14_TEST_MOD")).unwrap();
    println!("{}: {} files, {}, {} left out; listed in {:.2} s", p.about.title(), p.count(), size(p.bytes()), p.skipped, t.elapsed().as_secs_f32());
    let at = install(&p, &var("NCAA14_TEST_MODS"), &Progress::default()).unwrap();
    println!("{} after {:.0} s", at.display(), t.elapsed().as_secs_f32());
}
