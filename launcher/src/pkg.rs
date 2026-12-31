//! Installs a PS3 package of mod files (such as the CFBR installers) the way RPCS3
//! does into its dev_hdd0, but into a folder of the launcher's own. Nothing is
//! written into the player's disc folder or update folder: what the package does
//! not bring is copied from there. Copied, not linked: a file replaced by hand
//! later would be written through a link into the player's own copy.
//!
//! Only packages without the console's encryption are read (revision 0, what mod
//! installers are). Their data is XORed with SHA-1 of a counter; no key is involved.
//! The files are unpacked beside their final place and moved there when the whole
//! package has been read, so a stopped or damaged one changes nothing.

use std::{
    fs,
    io::{self, Read, Seek, SeekFrom, Write},
    os::windows::ffi::OsStrExt,
    path::{Path, PathBuf},
    sync::atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering::Relaxed},
    thread,
};

pub const TITLE: &str = "BLUS31159";
pub const STEPS: [&str; 4] = ["Unpacking the package", "Putting the files in place", "Copying the rest of your own files", "Clearing the old copy of the update folder"];
const STOPPED: &str = "Stopped. Nothing was changed.";
const DAMAGED: &str = "The package is damaged. Download or copy it again.";

pub struct File {
    /// Inside dev_hdd0, with `/`: `disc/<folder>/PS3_GAME/...`, `game/BLUS31159/...` or a save's file.
    pub path: String,
    offset: u64,
    pub size: u64,
}

pub struct Package {
    pub file: PathBuf,
    pub files: Vec<File>,
    folders: Vec<String>,
    /// Entries for other titles or other places: left out.
    pub skipped: usize,
    data: u64,
    data_size: u64,
    total: u64,
    digest: [u8; 16],
}

#[derive(Default)]
pub struct Progress {
    pub done: AtomicU64,
    pub total: AtomicU64,
    pub step: AtomicUsize,
    pub stop: AtomicBool,
}

#[derive(Debug, Default)]
pub struct Done {
    pub disc: Option<PathBuf>,
    pub update: Option<PathBuf>,
    pub saves: Option<PathBuf>,
    pub files: usize,
    pub copied: usize,
    pub notes: Vec<String>,
}

const IV: [u32; 5] = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0];

fn schedule(block: &[u32; 16]) -> [u32; 80] {
    let mut w = [0u32; 80];
    w[..16].copy_from_slice(block);
    for i in 16..80 { w[i] = (w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]).rotate_left(1); }
    w
}

/// One block of SHA-1.
fn rounds(h: &mut [u32; 5], w: &[u32; 80]) {
    let [mut a, mut b, mut c, mut d, mut e] = *h;
    macro_rules! twenty {
        ($from:expr, $k:expr, $f:expr) => {
            for i in $from..$from + 20 {
                let t = a.rotate_left(5).wrapping_add($f).wrapping_add(e).wrapping_add($k).wrapping_add(w[i]);
                e = d; d = c; c = b.rotate_left(30); b = a; a = t;
            }
        };
    }
    twenty!(0, 0x5A827999u32, (b & c) | (!b & d));
    twenty!(20, 0x6ED9EBA1u32, b ^ c ^ d);
    twenty!(40, 0x8F1BBCDCu32, (b & c) | (b & d) | (c & d));
    twenty!(60, 0xCA62C1D6u32, b ^ c ^ d);
    for (x, y) in h.iter_mut().zip([a, b, c, d, e]) { *x = x.wrapping_add(y); }
}

fn words(block: &[u8]) -> [u32; 16] {
    std::array::from_fn(|i| u32::from_be_bytes([block[4 * i], block[4 * i + 1], block[4 * i + 2], block[4 * i + 3]]))
}

/// SHA-1 of a stream, for the checksum at a package's end.
struct Sha1 {
    h: [u32; 5],
    rest: Vec<u8>,
    len: u64,
}

impl Sha1 {
    fn new() -> Sha1 { Sha1 { h: IV, rest: Vec::with_capacity(64), len: 0 } }

    fn update(&mut self, mut data: &[u8]) {
        self.len += data.len() as u64;
        if !self.rest.is_empty() {
            let n = data.len().min(64 - self.rest.len());
            self.rest.extend_from_slice(&data[..n]);
            data = &data[n..];
            if self.rest.len() < 64 { return; }
            rounds(&mut self.h, &schedule(&words(&self.rest)));
            self.rest.clear();
        }
        let mut blocks = data.chunks_exact(64);
        for b in &mut blocks { rounds(&mut self.h, &schedule(&words(b))); }
        self.rest.extend_from_slice(blocks.remainder());
    }

    fn finish(mut self) -> [u8; 20] {
        let bits = self.len * 8;
        self.update(&[0x80]);
        while self.rest.len() != 56 { self.update(&[0]); }
        self.update(&bits.to_be_bytes());
        let mut out = [0u8; 20];
        for (o, x) in out.chunks_mut(4).zip(self.h) { o.copy_from_slice(&x.to_be_bytes()); }
        out
    }
}

/// XORs `bytes` with the key stream. They start `offset` bytes into the package's data, a multiple of 16.
/// Each 16 bytes are the start of SHA-1 over the header's digest, laid out twice, and the block's number.
fn crypt(digest: &[u8; 16], offset: u64, bytes: &mut [u8]) {
    let q = words(&[*digest, [0; 16], [0; 16], [0; 16]].concat());
    let mut key = [q[0], q[1], q[0], q[1], q[2], q[3], q[2], q[3], 0, 0, 0, 0, 0, 0, 0, 0];
    let mut end = [0u32; 16];       /* the padding of a 64-byte message is a block of its own, always the same */
    (end[0], end[15]) = (0x8000_0000, 512);
    let end = schedule(&end);
    for (i, block) in bytes.chunks_mut(16).enumerate() {
        let n = offset / 16 + i as u64;
        (key[14], key[15]) = ((n >> 32) as u32, n as u32);
        let mut h = IV;
        rounds(&mut h, &schedule(&key));
        rounds(&mut h, &end);
        for (j, b) in block.iter_mut().enumerate() { *b ^= (h[j / 4] >> (24 - 8 * (j % 4))) as u8; }
    }
}

pub fn size(bytes: u64) -> String {
    if bytes >= 1 << 30 { format!("{:.1} GB", bytes as f64 / (1u64 << 30) as f64) } else { format!("{} MB", bytes.div_ceil(1 << 20)) }
}

/// Where RPCS3 would put an entry, inside dev_hdd0. A package installs to game/<its title>, and its
/// names may climb out of there with `..` to reach the disc folder and the saves. None: outside dev_hdd0,
/// or a name Windows does not take as it is.
fn resolve(title: &str, name: &str) -> Option<String> {
    const DEVICES: [&str; 22] = ["CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"];
    let mut at = vec!["game", title];
    for part in name.split(['/', '\\']) {
        match part {
            "" | "." => {}
            ".." => { at.pop()?; }
            p => {
                let stem = p.split('.').next().unwrap_or("").to_ascii_uppercase();
                if p.chars().any(|c| c.is_control() || "<>:\"|?*".contains(c)) || p.ends_with(['.', ' ']) || DEVICES.contains(&stem.as_str()) { return None; }
                at.push(p);
            }
        }
    }
    Some(at.join("/"))
}

/// The game's files only: its disc folder, its update folder and its saves.
fn wanted(path: &str) -> bool {
    let mut p = path.split('/');
    match (p.next(), p.next(), p.next(), p.next()) {
        (Some("disc"), Some(_), Some(_), _) => true,
        (Some("game"), Some(TITLE), Some(_), _) => true,
        (Some("home"), Some(_), Some("savedata"), Some(save)) => save.starts_with(TITLE),
        _ => false,
    }
}

fn read_data(f: &mut fs::File, digest: &[u8; 16], data: u64, offset: u64, len: usize) -> io::Result<Vec<u8>> {
    let start = offset & !15;
    let mut b = vec![0u8; (offset - start) as usize + len];
    f.seek(SeekFrom::Start(data + start))?;
    f.read_exact(&mut b)?;
    crypt(digest, start, &mut b);
    Ok(b.split_off((offset - start) as usize))
}

/// Reads the list of files. Fast: the header and the table only.
pub fn open(file: &Path) -> Result<Package, String> {
    let say = |e: io::Error| format!("The package could not be read: {e}");
    let mut f = fs::File::open(file).map_err(say)?;
    let len = f.metadata().map_err(say)?.len();
    let mut h = [0u8; 0x80];
    let not = "This file is not a PS3 package (.pkg).";
    f.read_exact(&mut h).map_err(|_| not)?;
    let u32_at = |b: &[u8], i: usize| u32::from_be_bytes(b[i..i + 4].try_into().unwrap());
    let u64_at = |b: &[u8], i: usize| u64::from_be_bytes(b[i..i + 8].try_into().unwrap());
    if &h[..4] != b"\x7fPKG" || h[7] != 1 { return Err(not.into()); }
    if h[4] & 0x80 != 0 {
        return Err("This package is encrypted for the console: an official update or a download from the store. Only mod packages can be installed here.".into());
    }
    let (items, total, data, data_size) = (u32_at(&h, 0x14) as u64, u64_at(&h, 0x18), u64_at(&h, 0x20), u64_at(&h, 0x28));
    if total > len { return Err(format!("The package file is not whole: {} of {}. Download or copy it again.", size(len), size(total))); }
    if total != len || data % 16 != 0 || data < 0x80 || data.checked_add(data_size).is_none_or(|e| e > total)
        || items == 0 || items > 1_000_000 || items * 32 > data_size {
        return Err(DAMAGED.into());
    }
    let digest: [u8; 16] = h[0x60..0x70].try_into().unwrap();
    let id = &h[0x37..0x40];
    let title = if id.iter().all(u8::is_ascii_alphanumeric) { String::from_utf8_lossy(id).into_owned() } else { "UNKNOWN".into() };
    let table = read_data(&mut f, &digest, data, 0, items as usize * 32).map_err(say)?;
    let rows: Vec<(u64, u64, u64, u64, u32)> = table.chunks(32)
        .map(|r| (u32_at(r, 0) as u64, u32_at(r, 4) as u64, u64_at(r, 8), u64_at(r, 16), u32_at(r, 24))).collect();
    let (lo, hi) = rows.iter().fold((u64::MAX, 0), |(lo, hi), r| (lo.min(r.0), hi.max(r.0 + r.1)));
    if rows.iter().any(|r| r.1 == 0 || r.1 > 1024) || hi > data_size || hi - lo > 64 << 20 { return Err(DAMAGED.into()); }
    let names = read_data(&mut f, &digest, data, lo, (hi - lo) as usize).map_err(say)?;
    let mut p = Package { file: file.into(), files: vec![], folders: vec![], skipped: 0, data, data_size, total, digest };
    for (name, n, offset, bytes, flags) in rows {
        let name = String::from_utf8_lossy(&names[(name - lo) as usize..(name - lo + n) as usize]).into_owned();
        let folder = flags & 0xff == 4;
        if !folder && offset.checked_add(bytes).is_none_or(|e| e > data_size) { return Err(DAMAGED.into()); }
        match resolve(&title, &name) {
            Some(path) if wanted(&path) => if folder { p.folders.push(path) } else { p.files.push(File { path, offset, size: bytes }) },
            _ => if !folder { p.skipped += 1 },
        }
    }
    p.files.sort_by_key(|f| (f.offset, f.size));
    let stream: Vec<&File> = p.files.iter().filter(|f| f.size > 0).collect();
    if stream.windows(2).any(|w| w[0].offset + w[0].size > w[1].offset) {
        return Err("This package shares data between its files, which this installer does not read.".into());
    }
    if p.files.is_empty() { return Err(format!("This package holds no files for NCAA Football 14 ({TITLE}).")); }
    Ok(p)
}

impl Package {
    pub fn name(&self) -> String { self.file.file_name().unwrap_or_default().to_string_lossy().into_owned() }
    pub fn bytes(&self) -> u64 { self.files.iter().map(|f| f.size).sum() }
    /// How many of its files go below `top`: "disc", "game" or "home".
    pub fn count(&self, top: &str) -> usize { self.files.iter().filter(|f| f.path.split('/').next() == Some(top)).count() }
    pub fn saves(&self) -> usize {
        let mut all: Vec<&str> = self.files.iter().filter(|f| f.path.starts_with("home/")).filter_map(|f| f.path.split('/').nth(3)).collect();
        all.sort(); all.dedup();
        all.len()
    }
}

#[link(name = "kernel32")]
extern "system" {
    fn GetDiskFreeSpaceExW(dir: *const u16, free: *mut u64, total: *mut u64, all: *mut u64) -> i32;
}

fn free_space(dir: &Path) -> Option<u64> {
    let wide: Vec<u16> = dir.as_os_str().encode_wide().chain([0]).collect();
    let mut free = 0u64;
    (unsafe { GetDiskFreeSpaceExW(wide.as_ptr(), &mut free, std::ptr::null_mut(), std::ptr::null_mut()) } != 0).then_some(free)
}

fn told(what: &str, at: &Path, e: io::Error) -> String { format!("{what} {}: {e}", at.display()) }

/// Reads the package once from its start to its end, and writes its files below `stage`.
fn unpack(p: &Package, stage: &Path, pr: &Progress) -> Result<(), String> {
    /* Large pieces: on a hard drive that holds both the package and the files, every switch from reading to writing is a seek. */
    const CHUNK: usize = 64 << 20;
    let say = |e: io::Error| format!("The package could not be read: {e}");
    for d in &p.folders { fs::create_dir_all(stage.join(d)).map_err(|e| told("Could not make the folder", &stage.join(d), e))?; }
    let create = |f: &File| -> Result<fs::File, String> {
        let to = stage.join(&f.path);
        if let Some(up) = to.parent() { fs::create_dir_all(up).map_err(|e| told("Could not make the folder", up, e))?; }
        fs::File::create(&to).map_err(|e| told("Could not write", &to, e))
    };
    for f in p.files.iter().filter(|f| f.size == 0) { create(f)?; }
    let stream: Vec<&File> = p.files.iter().filter(|f| f.size > 0).collect();
    let mut f = fs::File::open(&p.file).map_err(say)?;
    /* The last 32 bytes: SHA-1 of everything before them, or zeros in a package made without one. */
    let after = p.total - p.data - p.data_size;
    let mut foot = [0u8; 32];
    if after >= 32 {
        f.seek(SeekFrom::End(-32)).map_err(say)?;
        f.read_exact(&mut foot).map_err(say)?;
        f.seek(SeekFrom::Start(0)).map_err(say)?;
    }
    let check = foot[..20].iter().any(|b| *b != 0);
    let mut sha = Sha1::new();
    let mut head = vec![0u8; p.data as usize];
    f.read_exact(&mut head).map_err(say)?;
    if check { sha.update(&head); }
    let threads = thread::available_parallelism().map_or(4, |n| n.get()).min(16);
    let (mut raw, mut out) = (vec![0u8; CHUNK], vec![0u8; CHUNK]);
    let (mut at, mut next) = (0u64, 0usize);
    let mut open: Option<(fs::File, u64)> = None;
    while at < p.data_size {
        if pr.stop.load(Relaxed) { return Err(STOPPED.into()); }
        let n = CHUNK.min((p.data_size - at) as usize);
        f.read_exact(&mut raw[..n]).map_err(say)?;
        let per = (n / threads + 16) & !15;
        thread::scope(|s| {
            if check { s.spawn(|| sha.update(&raw[..n])); }
            for (i, (from, to)) in raw[..n].chunks(per).zip(out[..n].chunks_mut(per)).enumerate() {
                let digest = &p.digest;
                s.spawn(move || { to.copy_from_slice(from); crypt(digest, at + (i * per) as u64, to); });
            }
        });
        while let Some(e) = stream.get(next) {
            if e.offset >= at + n as u64 { break; }
            if open.is_none() { open = Some((create(e)?, 0)); }
            let (file, written) = open.as_mut().unwrap();
            let (lo, hi) = ((e.offset + *written - at) as usize, (e.offset + e.size - at).min(n as u64) as usize);
            file.write_all(&out[lo..hi]).map_err(|x| told("Could not write", &stage.join(&e.path), x))?;
            *written += (hi - lo) as u64;
            if *written < e.size { break; }
            open = None;
            next += 1;
        }
        at += n as u64;
        pr.done.store(at, Relaxed);
    }
    if check {
        let mut tail = vec![0u8; (after - 32) as usize];
        f.read_exact(&mut tail).map_err(say)?;
        sha.update(&tail);
        if sha.finish() != foot[..20] { return Err(format!("{DAMAGED} Its checksum does not match. Nothing was changed.")); }
    }
    Ok(())
}

/// Moves what is below `from` to the same place below `to`, over what is there.
fn move_in(from: &Path, to: &Path) -> Result<usize, String> {
    let mut n = 0;
    fs::create_dir_all(to).map_err(|e| told("Could not make the folder", to, e))?;
    for f in fs::read_dir(from).map_err(|e| told("Could not read", from, e))?.flatten() {
        let (a, b) = (f.path(), to.join(f.file_name()));
        if f.file_type().is_ok_and(|t| t.is_dir()) { n += move_in(&a, &b)?; continue; }
        /* The file in the way may be a link to the player's own: removing it removes the link only. */
        if b.symlink_metadata().is_ok() { fs::remove_file(&b).map_err(|e| told("Could not replace", &b, e))?; }
        fs::rename(&a, &b).map_err(|e| told("Could not write", &b, e))?;
        n += 1;
    }
    Ok(n)
}

fn tree(dir: &Path, below: &Path, out: &mut Vec<(PathBuf, u64)>) {
    for f in fs::read_dir(dir).into_iter().flatten().flatten() {
        let p = f.path();
        match fs::metadata(&p) {
            Ok(m) if m.is_dir() => tree(&p, below, out),
            Ok(m) => out.push((p.strip_prefix(below).unwrap_or(&p).to_owned(), m.len())),
            Err(_) => {}
        }
    }
}

fn same(a: &Path, b: &Path) -> bool {
    matches!((fs::canonicalize(a), fs::canonicalize(b)), (Ok(x), Ok(y)) if x.to_string_lossy().eq_ignore_ascii_case(&y.to_string_lossy()))
}

/// A file of the player's disc folder that the installed one needs. Not the console's own update file, which
/// is on every disc and of no use here, and not what lies beside the archives and the program, such as backups.
fn of_the_disc(rel: &Path) -> bool {
    let parts: Vec<String> = rel.iter().map(|p| p.to_string_lossy().to_ascii_uppercase()).collect();
    match parts.as_slice() {
        [top, ..] if top == "PS3_UPDATE" => false,
        [game, usrdir, file] if game == "PS3_GAME" && usrdir == "USRDIR" => file.ends_with(".AST") || file == "EBOOT.BIN",
        _ => true,
    }
}

/// A file of the player's update folder. The game writes mcache for the files it finds: it must not come along.
fn of_the_update(rel: &Path) -> bool { !rel.ends_with("mcache") }

/// The files of `base` that `to` does not have, and that the package does not bring to `inside` either.
fn missing(base: &Path, to: &Path, inside: &str, p: &Package, keep: fn(&Path) -> bool) -> Vec<(PathBuf, u64)> {
    let brings: Vec<String> = p.files.iter().filter_map(|f| f.path.strip_prefix(inside)).map(|r| r.to_ascii_lowercase()).collect();
    let mut all = vec![];
    tree(base, base, &mut all);
    all.retain(|(rel, _)| keep(rel) && to.join(rel).symlink_metadata().is_err() && !brings.contains(&rel.to_string_lossy().replace('\\', "/").to_ascii_lowercase()));
    all
}

fn fill(base: &Path, to: &Path, files: Vec<(PathBuf, u64)>, pr: &Progress, done: &mut Done) -> Result<(), String> {
    pr.total.store(files.iter().map(|f| f.1).sum::<u64>().max(1), Relaxed);
    pr.done.store(0, Relaxed);
    for (rel, bytes) in files {
        let (from, at) = (base.join(&rel), to.join(&rel));
        if let Some(up) = at.parent() { fs::create_dir_all(up).map_err(|e| told("Could not make the folder", up, e))?; }
        fs::copy(&from, &at).map_err(|e| told("Could not copy", &from, e))?;
        done.copied += 1;
        pr.done.fetch_add(bytes, Relaxed);
    }
    Ok(())
}

/// Installs the package below `dest`, the launcher's own dev_hdd0. `disc` and `update` are the player's
/// folders, for the files the package does not bring. `view` is the game's working copy of the update
/// folder (tools/make_hdd0_view.py): it never refreshes a file, so it is removed and the next start makes it anew.
pub fn install(p: &Package, dest: &Path, disc: Option<&Path>, update: Option<&Path>, view: &Path, pr: &Progress) -> Result<Done, String> {
    let stage = dest.with_file_name(format!("{}.part", dest.file_name().unwrap_or_default().to_string_lossy()));
    let up = dest.parent().unwrap_or(dest);
    if stage.exists() { fs::remove_dir_all(&stage).map_err(|e| told("Could not remove", &stage, e))?; }
    /* The package's disc folder, and what it still needs from the player's. */
    let ours = p.files.iter().find_map(|f| f.path.strip_prefix("disc/")?.split_once("/PS3_GAME/")).map(|(name, _)| name.to_owned());
    let game = dest.join("game").join(TITLE);
    let whole = p.files.iter().any(|f| f.path.eq_ignore_ascii_case(&format!("game/{TITLE}/PARAM.SFO"))) || game.join("PARAM.SFO").is_file();
    let from_disc = match (&ours, disc.filter(|b| b.join("PS3_GAME").is_dir())) {
        (Some(name), Some(base)) if !same(base, &dest.join("disc").join(name)) =>
            Some((base, missing(base, &dest.join("disc").join(name), &format!("disc/{name}/"), p, of_the_disc))),
        _ => None,
    };
    let from_update = match update.filter(|b| b.join("USRDIR").is_dir() && !same(b, &game)) {
        Some(base) if !whole && p.count("game") > 0 => Some((base, missing(base, &game, &format!("game/{TITLE}/"), p, of_the_update))),
        _ => None,
    };
    let need = p.bytes() + [&from_disc, &from_update].iter().filter_map(|f| f.as_ref()).flat_map(|f| &f.1).map(|f| f.1).sum::<u64>() + (64 << 20);
    if let Some(free) = free_space(up).filter(|f| *f < need) {
        return Err(format!("{} are free on the drive of {}. The install needs {}.", size(free), up.display(), size(need)));
    }
    pr.total.store(p.data_size, Relaxed);
    if let Err(e) = unpack(p, &stage, pr) {
        let _ = fs::remove_dir_all(&stage);
        return Err(e);
    }
    pr.step.store(1, Relaxed);
    let mut done = Done { files: move_in(&stage, dest)?, ..Done::default() };
    let _ = fs::remove_dir_all(&stage);

    pr.step.store(2, Relaxed);
    if let Some(name) = &ours {
        let to = dest.join("disc").join(name);
        if let Some((base, files)) = from_disc { fill(base, &to, files, pr, &mut done)?; }
        done.disc = Some(to);
    }
    if let Some((base, files)) = from_update { fill(base, &game, files, pr, &mut done)?; }
    if game.join("USRDIR").is_dir() && p.count("game") > 0 {
        if game.join("PARAM.SFO").is_file() {
            pr.step.store(3, Relaxed);
            if view.exists() {
                let old = view.with_file_name(format!("{TITLE}.old"));
                let _ = fs::remove_dir_all(&old);
                if fs::rename(view, &old).is_err() || fs::remove_dir_all(&old).is_err() {
                    done.notes.push(format!("{} could not be removed. Delete it before you play, or the game uses its old files.", if view.exists() { view } else { &old }.display()));
                }
            }
            done.update = Some(game);
        } else {
            done.notes.push("The package holds only a part of the update folder. Choose your update folder above and install it again.".into());
        }
    }
    done.saves = fs::read_dir(dest.join("home")).into_iter().flatten().flatten().map(|d| d.path().join("savedata")).find(|d| d.is_dir());
    Ok(done)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex(b: &[u8]) -> String { b.iter().map(|x| format!("{x:02x}")).collect() }

    fn sha1(b: &[u8]) -> String {
        let mut s = Sha1::new();
        for part in b.chunks(37) { s.update(part); }
        hex(&s.finish())
    }

    /// A package as mod tools make them: header, table, names, the files, each on a 16-byte line, then 64 bytes and the checksum.
    fn package(id: &str, files: &[(&str, Option<&[u8]>)], checksum: bool) -> Vec<u8> {
        let digest: [u8; 16] = std::array::from_fn(|i| (i * 7 + 3) as u8);
        let mut names = vec![];
        let mut body = vec![];
        let mut table = vec![];
        let start = (files.len() * 32 + files.iter().map(|f| (f.0.len() + 15) & !15).sum::<usize>()) as u64;
        for (name, bytes) in files {
            table.extend(((files.len() * 32 + names.len()) as u32).to_be_bytes());
            table.extend((name.len() as u32).to_be_bytes());
            table.extend((start + body.len() as u64).to_be_bytes());
            table.extend((bytes.map_or(0, |b| b.len()) as u64).to_be_bytes());
            table.extend((if bytes.is_some() { 0x8000_0003u32 } else { 0x8000_0004 }).to_be_bytes());
            table.extend([0; 4]);
            names.extend(name.as_bytes());
            names.resize((names.len() + 15) & !15, 0);
            body.extend(bytes.unwrap_or(&[]));
            body.resize((body.len() + 15) & !15, 0);
        }
        let mut data = [table, names, body].concat();
        crypt(&digest, 0, &mut data);
        let mut h = vec![0u8; 0x140];
        h[..8].copy_from_slice(b"\x7fPKG\0\0\0\x01");
        h[0x14..0x18].copy_from_slice(&(files.len() as u32).to_be_bytes());
        h[0x18..0x20].copy_from_slice(&(0x140 + data.len() as u64 + 96).to_be_bytes());
        h[0x20..0x28].copy_from_slice(&0x140u64.to_be_bytes());
        h[0x28..0x30].copy_from_slice(&(data.len() as u64).to_be_bytes());
        h[0x30..0x30 + id.len()].copy_from_slice(id.as_bytes());
        h[0x60..0x70].copy_from_slice(&digest);
        let mut all = [h, data, vec![9u8; 64]].concat();
        let mut s = Sha1::new();
        s.update(&all);
        all.extend(if checksum { s.finish() } else { [0; 20] });
        all.extend([0; 12]);
        all
    }

    #[test]
    fn sha1_and_the_key_stream() {
        assert_eq!(sha1(b"abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
        assert_eq!(sha1(b""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
        assert_eq!(sha1(&[b'a'; 1000]), "291e9a6c66994949b57ba5e650361e98fc36b1ba");
        /* The key stream is SHA-1 of the 64-byte key, and the same wherever a piece starts. */
        let digest: [u8; 16] = std::array::from_fn(|i| i as u8 + 1);
        let mut key = [&digest[..8], &digest[..8], &digest[8..], &digest[8..], &[0u8; 32][..]].concat();
        key[56..].copy_from_slice(&5u64.to_be_bytes());
        let mut whole = [0u8; 160];
        crypt(&digest, 0, &mut whole);
        assert_eq!(hex(&whole[80..96]), sha1(&key)[..32]);
        let mut piece = [0u8; 48];
        crypt(&digest, 64, &mut piece);
        assert_eq!(piece, whole[64..112]);
    }

    #[test]
    fn names() {
        assert_eq!(resolve("INSTALLER", "../../disc/BLUS31159-[NCAA Football 14]/PS3_GAME/USRDIR/qkl_boot.ast").as_deref(),
            Some("disc/BLUS31159-[NCAA Football 14]/PS3_GAME/USRDIR/qkl_boot.ast"));
        assert_eq!(resolve(TITLE, "USRDIR/DLC/a.edat").as_deref(), Some("game/BLUS31159/USRDIR/DLC/a.edat"));
        for bad in ["../../../x", "../../disc/a/C:/x", "USRDIR/NUL", "USRDIR/a.", "USRDIR/con.txt", "USRDIR/a?b"] { assert_eq!(resolve(TITLE, bad), None, "{bad}"); }
        assert!(wanted("disc/any/PS3_GAME/x") && wanted("game/BLUS31159/PARAM.SFO") && wanted("home/00000001/savedata/BLUS31159-ROSTER-A/USR-DATA"));
        assert!(!wanted("game/NPUB12345/USRDIR/x") && !wanted("home/00000001/savedata/OTHER/x") && !wanted("dev_flash/x") && !wanted("disc/x"));
    }

    #[test]
    fn a_whole_install() {
        let dir = std::env::temp_dir().join(format!("ncaa14-pkg-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        /* The player's own folders: a disc with a file the package replaces and two it does not. */
        let disc = dir.join("mine/PS3_GAME");
        fs::create_dir_all(disc.join("USRDIR")).unwrap();
        fs::create_dir_all(dir.join("mine/PS3_UPDATE")).unwrap();
        fs::write(disc.join("USRDIR/qkl_boot.AST"), b"original").unwrap();
        fs::create_dir_all(disc.join("USRDIR/data")).unwrap();
        fs::write(disc.join("USRDIR/data/sound.sbs"), b"sound").unwrap();
        fs::write(disc.join("USRDIR/qkl_boot.AST.og"), b"a backup of the player's").unwrap();
        fs::write(disc.join("USRDIR/qkl_patch.ast"), b"patch").unwrap();
        fs::write(disc.join("PARAM.SFO"), b"sfo").unwrap();
        fs::write(dir.join("mine/PS3_UPDATE/PS3UPDAT.PUP"), b"firmware").unwrap();
        let view = dir.join("run/dev_hdd0/game").join(TITLE);
        fs::create_dir_all(view.join("USRDIR")).unwrap();
        fs::write(view.join("USRDIR/stale"), b"old").unwrap();
        let big: Vec<u8> = (0..100_000u32).map(|i| (i * 31 % 251) as u8).collect();
        let files: [(&str, Option<&[u8]>); 9] = [
            ("../../disc", None), ("../../disc/BLUS31159-[NCAA Football 14]/PS3_GAME/USRDIR", None),
            ("../../disc/BLUS31159-[NCAA Football 14]/PS3_GAME/USRDIR/qkl_boot.ast", Some(&big)),
            ("../../game/BLUS31159/PARAM.SFO", Some(b"update")), ("../../game/BLUS31159/USRDIR/hdcache/__dataversion", Some(b"")),
            ("../../game/BLUS31159/USRDIR/DLC/a.edat", Some(b"seventeen bytes!!")),
            ("../../home/00000001/savedata/BLUS31159-ROSTER-X/USR-DATA", Some(b"roster")),
            ("../../game/NPUB00000/USRDIR/other", Some(b"another game")), ("../../../outside", Some(b"no")),
        ];
        let dest = dir.join("installed");
        for checksum in [true, false] {
            let file = dir.join("mod.pkg");
            fs::write(&file, package("CUSTOM-INSTALLER_00-0000000000000000", &files, checksum)).unwrap();
            let p = open(&file).unwrap();
            assert_eq!((p.files.len(), p.skipped, p.count("disc"), p.count("game"), p.saves()), (5, 2, 1, 3, 1));
            let done = install(&p, &dest, Some(&dir.join("mine")), None, &view, &Progress::default()).unwrap();
            let ours = dest.join("disc/BLUS31159-[NCAA Football 14]");
            assert_eq!(done.disc.as_deref(), Some(ours.as_path()));
            assert_eq!(done.update.as_deref(), Some(dest.join("game").join(TITLE).as_path()));
            assert_eq!(done.saves.as_deref(), Some(dest.join("home/00000001/savedata").as_path()));
            assert_eq!(fs::read(ours.join("PS3_GAME/USRDIR/qkl_boot.ast")).unwrap(), big);
            assert_eq!(fs::read(ours.join("PS3_GAME/USRDIR/data/sound.sbs")).unwrap(), b"sound");
            assert_eq!(fs::read(ours.join("PS3_GAME/USRDIR/qkl_patch.ast")).unwrap(), b"patch");
            assert!(!ours.join("PS3_GAME/USRDIR/qkl_boot.AST.og").exists());
            assert_eq!(fs::read(ours.join("PS3_GAME/PARAM.SFO")).unwrap(), b"sfo");
            assert_eq!(fs::read(dest.join("game/BLUS31159/USRDIR/DLC/a.edat")).unwrap(), b"seventeen bytes!!");
            assert_eq!(fs::read(dest.join("game/BLUS31159/USRDIR/hdcache/__dataversion")).unwrap(), b"");
            assert!(!ours.join("PS3_UPDATE").exists() && !dest.join("game/NPUB00000").exists() && !dir.join("outside").exists() && !view.exists());
            assert!(!dir.join("installed.part").exists() && done.notes.is_empty(), "{:?}", done.notes);
            /* The first time three files come from the player's disc; the second time they are there. */
            assert_eq!((done.files, done.copied), (5, if checksum { 3 } else { 0 }));
        }
        /* The player's own files are as they were. */
        assert_eq!(fs::read(disc.join("USRDIR/qkl_boot.AST")).unwrap(), b"original");
        assert_eq!(fs::read(disc.join("USRDIR/data/sound.sbs")).unwrap(), b"sound");
        /* A file replaced by hand in the installed folder does not reach the player's own. */
        fs::write(dest.join("disc/BLUS31159-[NCAA Football 14]/PS3_GAME/USRDIR/qkl_patch.ast"), b"modded").unwrap();
        assert_eq!(fs::read(disc.join("USRDIR/qkl_patch.ast")).unwrap(), b"patch");

        /* A damaged package, a cut-off one, an official one and a stopped install change nothing. */
        let file = dir.join("bad.pkg");
        let good = package("CUSTOM-INSTALLER_00-0000000000000000", &files, true);
        let mut bad = good.clone();
        let n = bad.len();
        bad[n - 200] ^= 1;
        fs::write(&file, &bad).unwrap();
        let before = fs::read(dest.join("game/BLUS31159/PARAM.SFO")).unwrap();
        let e = install(&open(&file).unwrap(), &dest, None, None, &view, &Progress::default()).unwrap_err();
        assert!(e.contains("checksum") && !dir.join("installed.part").exists(), "{e}");
        assert_eq!(fs::read(dest.join("game/BLUS31159/PARAM.SFO")).unwrap(), before);
        fs::write(&file, &good[..n - 50]).unwrap();
        assert!(open(&file).err().unwrap().contains("not whole"));
        let mut official = good.clone();
        official[4] = 0x80;
        fs::write(&file, &official).unwrap();
        assert!(open(&file).err().unwrap().contains("encrypted for the console"));
        fs::write(&file, b"not a package at all, but long enough to hold a header of 128 bytes: 0123456789012345678901234567890123456789012345678901234567890123456789").unwrap();
        assert!(open(&file).err().unwrap().contains("not a PS3 package"));
        fs::write(&file, &good).unwrap();
        let stop = Progress::default();
        stop.stop.store(true, Relaxed);
        assert_eq!(install(&open(&file).unwrap(), &dest, None, None, &view, &stop).unwrap_err(), STOPPED);
        assert!(!dir.join("installed.part").exists());
        let _ = fs::remove_dir_all(&dir);
    }
}

/// A real package, for a look at the time it takes: set NCAA14_TEST_PKG, NCAA14_TEST_DEST and NCAA14_TEST_DISC, then
/// `cargo test --release real_package -- --ignored --nocapture`. Everything it writes is below NCAA14_TEST_DEST.
#[cfg(test)]
#[test]
#[ignore]
fn real_package() {
    let var = |n: &str| PathBuf::from(std::env::var_os(n).unwrap_or_else(|| panic!("set {n}")));
    let (file, dest, disc) = (var("NCAA14_TEST_PKG"), var("NCAA14_TEST_DEST"), var("NCAA14_TEST_DISC"));
    let t = std::time::Instant::now();
    let p = open(&file).unwrap();
    println!("{}: {} files, {}, {} disc, {} update, {} saves, {} left out; listed in {:.2} s", p.name(), p.files.len(), size(p.bytes()),
        p.count("disc"), p.count("game"), p.saves(), p.skipped, t.elapsed().as_secs_f32());
    let pr = Progress::default();
    let done = thread::scope(|s| {
        let work = s.spawn(|| install(&p, &dest.join("installed"), Some(&disc), None, &dest.join("run/dev_hdd0/game").join(TITLE), &pr));
        let mut step = 9;
        while !work.is_finished() {
            thread::sleep(std::time::Duration::from_secs(1));
            let now = pr.step.load(Relaxed);
            if now != step || t.elapsed().as_secs() % 15 == 0 {
                step = now;
                println!("{:6.1} s  {}: {:.0}%", t.elapsed().as_secs_f32(), STEPS[now], 100. * pr.done.load(Relaxed) as f64 / pr.total.load(Relaxed).max(1) as f64);
            }
        }
        work.join().unwrap()
    }).unwrap();
    println!("{:6.1} s  done: {done:?}", t.elapsed().as_secs_f32());
}
