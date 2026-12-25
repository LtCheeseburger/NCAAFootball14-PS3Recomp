//! The saves screen's work: list, restore, delete, copy out and bring in.
//! Everything lives in <home>/dev_hdd0/home/00000001: savedata holds the saves,
//! savedata_backup and savedata_deleted hold older versions, <name>.<time>-<n>
//! (patches 0071 and 0074). Nothing here erases a save.
use std::{
    fs, io,
    path::{Path, PathBuf},
    time::{Duration, SystemTime, UNIX_EPOCH},
};

const TITLE: &str = "BLUS31159-";
const PS3_PFD: &[u8] = b"\0\0\0\0PFDB";      /* how a PARAM.PFD made by a PS3 starts */
const NOT_SECURE: [&str; 6] = ["ICON0.PNG", "ICON1.PAM", "PIC1.PNG", "SND0.AT3", "PARAM.SFO", "PARAM.PFD"];

pub struct Kept {
    pub path: PathBuf,
    pub name: String,
    pub deleted: bool,
    pub saved: SystemTime,
}

pub struct Save {
    pub name: String,
    pub saved: SystemTime,
    pub size: u64,
    pub problem: Option<String>,
}

/// One place for every release, as in tools/run_game.bat. Saves of an older
/// release, in its own folder, are copied there once.
pub fn home(program: &Path) -> PathBuf {
    let own = program.join("gamedata");
    if let Some(p) = std::env::var_os("PS3_GAMEDATA_ROOT") { return p.into(); }
    let Some(user) = std::env::var_os("USERPROFILE") else { return own };
    let home = PathBuf::from(user).join("Saved Games").join("NCAA Football 14 Recompiled");
    let _ = settle(&own, &home);
    home
}

fn settle(from: &Path, home: &Path) -> io::Result<()> {
    if home.join("dev_hdd0").exists() || !from.join("dev_hdd0").is_dir() { return Ok(()); }
    copy_tree(from, home, Some("dev_hdd0"))?;
    copy_tree(&from.join("dev_hdd0"), &home.join("dev_hdd0.part"), None)?;
    fs::rename(home.join("dev_hdd0.part"), home.join("dev_hdd0"))
}

fn copy_tree(from: &Path, to: &Path, but: Option<&str>) -> io::Result<()> {
    fs::create_dir_all(to)?;
    for f in fs::read_dir(from)? {
        let f = f?;
        if but.is_some_and(|b| f.file_name() == b) { continue; }
        let to = to.join(f.file_name());
        if f.file_type()?.is_dir() { copy_tree(&f.path(), &to, None)?; } else { fs::copy(f.path(), to)?; }
    }
    Ok(())
}

pub fn root(gamedata: &Path) -> PathBuf {
    gamedata.join("dev_hdd0/home/00000001")
}

/// `BLUS31159-DYNASTY-Q.1798165408-0` is a version of `BLUS31159-DYNASTY-Q`.
fn split(folder: &str) -> Option<&str> {
    let (name, rest) = folder.rsplit_once('.')?;
    let (time, n) = rest.split_once('-')?;
    let digits = |s: &str| !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit());
    (!name.is_empty() && digits(time) && digits(n)).then_some(name)
}

/// When the game last wrote one of the files.
fn saved(folder: &Path) -> Option<SystemTime> {
    fs::read_dir(folder).ok()?.flatten().filter_map(|f| f.metadata().ok()?.modified().ok()).max()
}

/// The saves the game sees, newest first.
pub fn live(root: &Path) -> Vec<Save> {
    let mut all: Vec<Save> = fs::read_dir(root.join("savedata")).into_iter().flatten().flatten().filter_map(|d| {
        let path = d.path();
        Some(Save {
            saved: saved(&path)?,
            size: fs::read_dir(&path).ok()?.flatten().filter_map(|f| Some(f.metadata().ok()?.len())).sum(),
            problem: check(&path).err(),
            name: d.file_name().to_string_lossy().into_owned(),
        })
    }).collect();
    all.sort_by(|a, b| b.saved.cmp(&a.saved).then_with(|| a.name.cmp(&b.name)));
    all
}

/// Older versions and deleted saves, newest first.
pub fn list(root: &Path) -> Vec<Kept> {
    let mut all = vec![];
    for (folder, deleted) in [("savedata_backup", false), ("savedata_deleted", true)] {
        for d in fs::read_dir(root.join(folder)).into_iter().flatten().flatten() {
            let file = d.file_name().to_string_lossy().into_owned();
            let path = d.path();
            if let (Some(name), true, Some(saved)) = (split(&file), path.join("PARAM.SFO").is_file(), saved(&path)) {
                all.push(Kept { name: name.into(), path, deleted, saved });
            }
        }
    }
    all.sort_by(|a, b| b.saved.cmp(&a.saved).then_with(|| b.path.cmp(&a.path)));
    all
}

/// A free name in savedata_backup or savedata_deleted.
fn keep_as(root: &Path, folder: &str, name: &str) -> io::Result<PathBuf> {
    let dir = root.join(folder);
    fs::create_dir_all(&dir)?;
    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs();
    let start = format!("{name}.{now}-");
    let next = fs::read_dir(&dir)?.flatten()
        .filter_map(|d| d.file_name().to_string_lossy().strip_prefix(&start)?.parse::<u32>().ok())
        .max().map_or(0, |n| n + 1);
    Ok(dir.join(format!("{start}{next}")))
}

/// Makes a folder the save. The one it replaces becomes a backup, so this can be undone.
fn put(root: &Path, new: &Path, name: &str) -> io::Result<()> {
    let live = root.join("savedata").join(name);
    fs::create_dir_all(root.join("savedata"))?;
    if !live.exists() { return fs::rename(new, &live); }
    let old = keep_as(root, "savedata_backup", name)?;
    fs::rename(&live, &old)?;
    fs::rename(new, &live).inspect_err(|_| { let _ = fs::rename(&old, &live); })
}

pub fn restore(root: &Path, kept: &Kept) -> io::Result<()> {
    put(root, &kept.path, &kept.name)
}

pub fn delete(root: &Path, name: &str) -> io::Result<()> {
    fs::rename(root.join("savedata").join(name), keep_as(root, "savedata_deleted", name)?)
}

/// Copies every save to a new folder in `to`. RPCS3 can read them there too.
pub fn copy_out(root: &Path, to: &Path) -> io::Result<(usize, PathBuf)> {
    #[link(name = "kernel32")]
    extern "system" { fn GetLocalTime(t: *mut [u16; 8]); }
    let mut t = [0u16; 8];
    unsafe { GetLocalTime(&mut t) };
    let to = to.join(format!("NCAA 14 saves {:04}-{:02}-{:02} {:02}{:02}{:02}", t[0], t[1], t[3], t[4], t[5], t[6]));
    let all = live(root);
    for s in &all { copy_tree(&root.join("savedata").join(&s.name), &to.join(&s.name), None)?; }
    Ok((all.len(), to))
}

/// The save folders in what a person picks: one save, a folder of saves, or
/// the folder of RPCS3 or of an older release.
fn found(from: &Path) -> Vec<PathBuf> {
    if from.join("PARAM.SFO").is_file() { return vec![from.into()]; }
    for sub in ["", "savedata", "SAVEDATA", "PS3/SAVEDATA", "home/00000001/savedata", "dev_hdd0/home/00000001/savedata", "gamedata/dev_hdd0/home/00000001/savedata"] {
        let dir = if sub.is_empty() { from.to_owned() } else { from.join(sub) };
        let mut all: Vec<PathBuf> = fs::read_dir(dir).into_iter().flatten().flatten().map(|d| d.path())
            .filter(|p| p.join("PARAM.SFO").is_file() && folder_name(p).starts_with(TITLE)).collect();
        if !all.is_empty() { all.sort(); return all; }
    }
    vec![]
}

fn folder_name(p: &Path) -> String {
    p.file_name().unwrap_or_default().to_string_lossy().into_owned()
}

/// Brings saves in. One line for a person per save.
pub fn bring_in(root: &Path, from: &Path) -> Vec<Result<String, String>> {
    let all = found(from);
    if all.is_empty() { return vec![Err("There is no NCAA Football 14 save (BLUS31159) in that folder.".into())]; }
    all.iter().map(|p| bring_one(root, p)).collect()
}

fn bring_one(root: &Path, from: &Path) -> Result<String, String> {
    let sfo = sfo(&from.join("PARAM.SFO"));
    let file = folder_name(from);
    let name = sfo.iter().find(|(k, _)| k == "SAVEDATA_DIRECTORY").map(|(_, v)| v.clone()).filter(|n| !n.is_empty())
        .unwrap_or_else(|| split(&file).unwrap_or(&file).to_owned());
    if !name.starts_with(TITLE) || name.contains(['/', '\\', ':']) || name.contains("..") {
        return Err(format!("{file} is not a save of NCAA Football 14 (BLUS31159)."));
    }
    let what = label(&name);
    check(from).map_err(|e| format!("{what} was not brought in: {e}"))?;
    let live = root.join("savedata").join(&name);
    if same(from, &live) { return Ok(format!("{what} is here already.")); }
    let staged = root.join("savedata_new").join(format!("{name}.import"));
    let work = || -> io::Result<()> {
        if staged.exists() { fs::remove_dir_all(&staged)?; }
        copy_tree(from, &staged, None)?;
        let pfd = staged.join("PARAM.PFD");
        /* RPCS3 has none and marks the protected files in PARAM.SFO. A PS3's own holds keys, of no use here. */
        if !fs::read(&pfd).is_ok_and(|b| !b.starts_with(PS3_PFD)) {
            let marked: Vec<&str> = sfo.iter().filter(|(k, v)| k.starts_with('*') && v == "1").map(|(k, _)| &k[1..]).collect();
            let mut text = String::new();
            for f in fs::read_dir(&staged)?.flatten() {
                let f = f.file_name().to_string_lossy().into_owned();
                if if marked.is_empty() { !NOT_SECURE.contains(&f.as_str()) } else { marked.contains(&f.as_str()) } { text += &f; text.push('\n'); }
            }
            fs::write(pfd, text)?;
        }
        put(root, &staged, &name)
    };
    work().map_err(|e| format!("{what} was not brought in: {e}"))?;
    Ok(format!("{what} was brought in."))
}

fn same(a: &Path, b: &Path) -> bool {
    ["HED-DATA", "USR-DATA"].iter().all(|f| match (fs::read(a.join(f)), fs::read(b.join(f))) {
        (Ok(x), Ok(y)) => x == y,
        _ => false,
    })
}

/// The text and number entries of a PARAM.SFO.
fn sfo(file: &Path) -> Vec<(String, String)> {
    let b = fs::read(file).unwrap_or_default();
    let n16 = |at: usize| b.get(at..at + 2).map(|x| u16::from_le_bytes([x[0], x[1]]) as usize);
    let n32 = |at: usize| b.get(at..at + 4).map(|x| u32::from_le_bytes([x[0], x[1], x[2], x[3]]) as usize);
    let text = |at: usize, max: usize| b.get(at..).map(|x| {
        let x = &x[..x.len().min(max)];
        String::from_utf8_lossy(&x[..x.iter().position(|c| *c == 0).unwrap_or(x.len())]).into_owned()
    });
    let entry = |i: usize| {
        let (keys, data, e) = (n32(8)?, n32(12)?, 20 + 16 * i);
        let (kind, len, at) = (n16(e + 2)?, n32(e + 4)?, data.checked_add(n32(e + 12)?)?);
        let value = match kind { 0x204 => text(at, len)?, 0x404 => n32(at)?.to_string(), _ => return None };
        Some((text(keys.checked_add(n16(e)?)?, 64)?, value))
    };
    if !b.starts_with(b"\0PSF") { return vec![]; }
    (0..n32(16).unwrap_or(0).min(256)).filter_map(entry).collect()
}

/// Is a save folder whole? The reason, for a person, if not.
fn check(folder: &Path) -> Result<(), String> {
    let read = |f: &str| fs::read(folder.join(f)).unwrap_or_default();
    let head = read("PARAM.SFO");
    if !(head.starts_with(b"\0PSF") || head.starts_with(b"TITLE=")) { return Err("it is damaged (PARAM.SFO).".into()); }
    let pfd = read("PARAM.PFD");
    /* Unlocked on the PS3, the game's data is readable; the PS3's PARAM.PFD often stays beside it. */
    if pfd.starts_with(PS3_PFD) && !read("USR-DATA").starts_with(b"DB") {
        return Err("it comes from a real PS3, which locks its saves. Unlock it there first (Apollo Save Tool: Decrypt save game), then bring in the unlocked one.".into());
    }
    let name = folder_name(folder);
    if ["DYNASTY-", "PROFILE-", "ROSTER-"].iter().any(|k| name.strip_prefix(TITLE).is_some_and(|n| n.starts_with(k))) {
        /* HED-DATA starts with the size of both files together, USR-DATA with EA's database mark. */
        let (hed, usr) = (read("HED-DATA"), read("USR-DATA"));
        let size = hed.get(..4).map(|b| u32::from_be_bytes([b[0], b[1], b[2], b[3]]) as usize);
        if size != Some(hed.len() + usr.len()) || !usr.starts_with(b"DB") { return Err("it is damaged or not complete.".into()); }
    }
    let when = |f: &str| fs::metadata(folder.join(f)).and_then(|m| m.modified()).ok();
    let made = when("PARAM.PFD");
    for l in String::from_utf8_lossy(&pfd).lines().filter_map(|l| l.strip_prefix('#')) {
        let mut w = l.splitn(3, ' ');
        let (Some(crc), Some(size), Some(f)) = (w.next(), w.next(), w.next()) else { continue };
        if !folder.join(f).is_file() { return Err(format!("{f} is missing.")); }
        /* Written after the game made the save: edited on purpose, by a roster editor for example. */
        if when(f).zip(made).is_some_and(|(f, m)| f > m + Duration::from_secs(2)) { continue; }
        let b = read(f);
        if u32::from_str_radix(crc, 16) != Ok(crc32(&b)) || size.parse() != Ok(b.len()) { return Err(format!("{f} is damaged.")); }
    }
    Ok(())
}

fn crc32(b: &[u8]) -> u32 {
    let table: [u32; 256] = std::array::from_fn(|i| (0..8).fold(i as u32, |c, _| (c >> 1) ^ (0xEDB8_8320 & 0u32.wrapping_sub(c & 1))));
    !b.iter().fold(!0u32, |c, b| (c >> 8) ^ table[((c ^ *b as u32) & 255) as usize])
}

/// `BLUS31159-DYNASTY-Q` reads "Dynasty Q".
pub fn label(name: &str) -> String {
    let rest = name.split_once('-').map_or(name, |(_, r)| r);
    match rest.split_once('-') {
        Some(("PROFILE", _)) => "Settings and profile".into(),
        Some((kind, own)) if !kind.is_empty() => format!("{}{} {own}", &kind[..1], kind[1..].to_lowercase()),
        _ => rest.into(),
    }
}

pub fn size(bytes: u64) -> String {
    if bytes < 1_000_000 { format!("{} KB", bytes.div_ceil(1000)) } else { format!("{:.1} MB", bytes as f64 / 1e6) }
}

pub fn ago(t: SystemTime) -> String {
    let s = SystemTime::now().duration_since(t).unwrap_or(Duration::ZERO).as_secs();
    let (n, unit) = match s {
        0..=59 => return "just now".into(),
        60..=3599 => (s / 60, "minute"),
        3600..=86399 => (s / 3600, "hour"),
        _ => (s / 86400, "day"),
    };
    format!("{n} {unit}{} ago", if n == 1 { "" } else { "s" })
}

/// "Dec 25, 3:06 AM (2 hours ago)": the clock tells versions of the same hour apart.
pub fn when(t: SystemTime) -> String {
    let Some([_, month, _, day, hour, minute, ..]) = local(t) else { return ago(t) };
    let name = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
    let half = if hour < 12 { "AM" } else { "PM" };
    format!("{} {day}, {}:{minute:02} {half} ({})", name[(month as usize + 11) % 12], (hour + 11) % 12 + 1, ago(t))
}

/// Year, month, day of the week, day, hour, minute, second and millisecond on this PC's clock.
fn local(t: SystemTime) -> Option<[u16; 8]> {
    #[link(name = "kernel32")]
    extern "system" {
        fn FileTimeToSystemTime(t: *const u64, out: *mut [u16; 8]) -> i32;
        fn SystemTimeToTzSpecificLocalTime(zone: *const u8, utc: *const [u16; 8], out: *mut [u16; 8]) -> i32;
    }
    /* A FILETIME counts 100 ns from 1601. */
    let ft = t.duration_since(SystemTime::UNIX_EPOCH).ok()?.as_nanos() as u64 / 100 + 116_444_736_000_000_000;
    let (mut utc, mut here) = ([0u16; 8], [0u16; 8]);
    let ok = unsafe { FileTimeToSystemTime(&ft, &mut utc) != 0 && SystemTimeToTzSpecificLocalTime(std::ptr::null(), &utc, &mut here) != 0 };
    ok.then_some(here)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp(what: &str) -> PathBuf {
        let r = std::env::temp_dir().join(format!("ncaa14-{what}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&r);
        r
    }
    #[test]
    fn a_time_names_day_and_clock() {
        let t = SystemTime::now() - Duration::from_secs(7200);
        let (now, w) = (local(t).unwrap(), when(t));
        assert!(w.contains(&format!(" {}, ", now[3])) && w.contains(&format!(":{:02} ", now[5])) && w.ends_with("M (2 hours ago)"), "{w}");
    }

    fn put(folder: PathBuf, text: &str) {
        fs::create_dir_all(&folder).unwrap();
        fs::write(folder.join("PARAM.SFO"), "TITLE=x").unwrap();
        fs::write(folder.join("USR-DATA"), text).unwrap();
    }
    /// A save as the game writes it: the size of both files, then EA's database.
    fn real(folder: PathBuf, text: &str, sfo: &[u8]) {
        put(folder.clone(), &format!("DB{text}"));
        fs::write(folder.join("PARAM.SFO"), sfo).unwrap();
        fs::write(folder.join("HED-DATA"), (4 + 2 + text.len() as u32).to_be_bytes()).unwrap();
    }
    fn psf(items: &[(&str, Option<u32>, &str)]) -> Vec<u8> {
        let (mut index, mut keys, mut data) = (vec![], vec![], vec![]);
        for (key, n, s) in items {
            let v = n.map_or_else(|| [s.as_bytes(), b"\0"].concat(), |n| n.to_le_bytes().to_vec());
            index.extend((keys.len() as u16).to_le_bytes());
            index.extend(if n.is_some() { 0x404u16 } else { 0x204 }.to_le_bytes());
            for x in [v.len(), v.len(), data.len()] { index.extend((x as u32).to_le_bytes()); }
            keys.extend(key.as_bytes()); keys.push(0);
            data.extend(v);
        }
        let mut b = b"\0PSF\x01\x01\0\0".to_vec();
        for x in [20 + index.len(), 20 + index.len() + keys.len(), items.len()] { b.extend((x as u32).to_le_bytes()); }
        [b, index, keys, data].concat()
    }
    fn now(root: &Path) -> String {
        fs::read_to_string(root.join("savedata/BLUS31159-DYNASTY-Q/USR-DATA")).unwrap()
    }

    #[test]
    fn restores_and_can_be_undone() {
        let r = temp("saves");
        assert!(list(&r).is_empty() && live(&r).is_empty());
        put(r.join("savedata/BLUS31159-DYNASTY-Q"), "week 3");
        put(r.join("savedata_backup/BLUS31159-DYNASTY-Q.100-0"), "week 2");
        put(r.join("savedata_deleted/BLUS31159-ROSTER-MINE.90-0"), "roster");
        fs::create_dir_all(r.join("savedata_backup/BLUS31159-DYNASTY-Q.101-0")).unwrap(); // no save in it
        put(r.join("savedata_backup/notes"), "");

        let all = list(&r);
        assert_eq!(all.len(), 2);
        let week2 = all.iter().find(|k| !k.deleted).unwrap();
        restore(&r, week2).unwrap();
        assert_eq!(now(&r), "week 2");
        let all = list(&r);
        assert_eq!(all.len(), 2); // week 3 took the place of week 2
        restore(&r, all.iter().find(|k| !k.deleted).unwrap()).unwrap();
        assert_eq!(now(&r), "week 3");

        let all = list(&r);
        restore(&r, all.iter().find(|k| k.deleted).unwrap()).unwrap();
        assert!(r.join("savedata/BLUS31159-ROSTER-MINE/USR-DATA").is_file());
        assert!(list(&r).iter().all(|k| !k.deleted));
        delete(&r, "BLUS31159-ROSTER-MINE").unwrap();
        assert!(!r.join("savedata/BLUS31159-ROSTER-MINE").exists());
        assert_eq!(list(&r).iter().filter(|k| k.deleted).count(), 1);
        fs::remove_dir_all(&r).unwrap();
    }

    #[test]
    fn brings_in_from_rpcs3_and_copies_out() {
        let (r, x) = (temp("into"), temp("from"));
        let dir = x.join("dev_hdd0/home/00000001/savedata");
        let sfo_q = psf(&[("*HED-DATA", Some(1), ""), ("*ICON0.PNG", Some(0), ""), ("*USR-DATA", Some(1), ""), ("SAVEDATA_DIRECTORY", None, "BLUS31159-DYNASTY-Q")]);
        real(dir.join("BLUS31159-DYNASTY-Q"), "new", &sfo_q);
        fs::write(dir.join("BLUS31159-DYNASTY-Q/ICON0.PNG"), "png").unwrap();
        real(dir.join("BLUS31159-ROSTER-CUT"), "short", b"\0PSF");
        fs::write(dir.join("BLUS31159-ROSTER-CUT/USR-DATA"), "DBsh").unwrap();
        real(dir.join("BLUS31159-DYNASTY-PS3"), "locked", b"\0PSF");
        fs::write(dir.join("BLUS31159-DYNASTY-PS3/PARAM.PFD"), b"\0\0\0\0PFDB\0").unwrap();
        fs::write(dir.join("BLUS31159-DYNASTY-PS3/USR-DATA"), b"\x91\x07\xE2locked").unwrap();
        real(dir.join("BLUS31159-DYNASTY-OPEN"), "unlocked", b"\0PSF");
        fs::write(dir.join("BLUS31159-DYNASTY-OPEN/PARAM.PFD"), b"\0\0\0\0PFDB\0").unwrap();
        real(dir.join("BLES00001-DYNASTY-Q"), "other game", b"\0PSF");
        real(r.join("savedata/BLUS31159-DYNASTY-Q"), "old", b"\0PSF");

        let said = bring_in(&r, &x);
        assert_eq!(said.len(), 4, "{said:?}");
        assert_eq!(said.iter().filter(|s| s.is_ok()).count(), 2, "{said:?}");
        assert!(!fs::read(r.join("savedata/BLUS31159-DYNASTY-OPEN/PARAM.PFD")).unwrap().starts_with(PS3_PFD));
        assert!(said.iter().any(|s| s.as_ref().is_err_and(|e| e.contains("real PS3"))));
        assert_eq!(now(&r), "DBnew");
        let mut pfd: Vec<String> = fs::read_to_string(r.join("savedata/BLUS31159-DYNASTY-Q/PARAM.PFD")).unwrap().lines().map(str::to_owned).collect();
        pfd.sort();
        assert_eq!(pfd, ["HED-DATA", "USR-DATA"]);
        assert_eq!(list(&r).len(), 1); // the old one is a backup
        assert_eq!(bring_in(&r, &dir.join("BLUS31159-DYNASTY-Q")), [Ok("Dynasty Q is here already.".to_owned())]);
        assert!(bring_in(&r, &r.join("savedata_new"))[0].is_err());

        delete(&r, "BLUS31159-DYNASTY-OPEN").unwrap();
        let (n, to) = copy_out(&r, &x).unwrap();
        assert_eq!(n, 1);
        delete(&r, "BLUS31159-DYNASTY-Q").unwrap();
        assert_eq!(bring_in(&r, &to), [Ok("Dynasty Q was brought in.".to_owned())]);
        assert_eq!(now(&r), "DBnew");
        for d in [r, x] { fs::remove_dir_all(d).unwrap(); }
    }

    #[test]
    fn sees_damage_but_not_edits() {
        let r = temp("check");
        let d = r.join("BLUS31159-ROSTER-A");
        real(d.clone(), "players", b"\0PSF");
        let pfd = |b: &[u8]| fs::write(d.join("PARAM.PFD"), format!("USR-DATA\n#{:08X} {} USR-DATA\n", crc32(b), b.len())).unwrap();
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
        pfd(b"DBplayers");
        assert_eq!(check(&d), Ok(()));
        let old = SystemTime::now() - Duration::from_secs(3600);
        let date = |f: &str, t| fs::File::options().write(true).open(d.join(f)).unwrap().set_modified(t).unwrap();
        fs::write(d.join("USR-DATA"), "DBplayerX").unwrap();
        date("PARAM.PFD", old);
        assert_eq!(check(&d), Ok(())); // edited
        date("USR-DATA", old);
        assert!(check(&d).is_err()); // the same date, other bytes
        fs::remove_file(d.join("USR-DATA")).unwrap();
        assert!(check(&d).is_err());
        fs::remove_dir_all(&r).unwrap();
    }

    #[test]
    fn moves_old_saves_once() {
        let r = temp("settle");
        let (own, home) = (r.join("gamedata"), r.join("home"));
        settle(&own, &home).unwrap();
        assert!(!home.exists());
        put(root(&own).join("savedata/BLUS31159-DYNASTY-Q"), "week 1");
        fs::create_dir_all(own.join("trophies")).unwrap();
        settle(&own, &home).unwrap();
        assert_eq!(now(&root(&home)), "week 1");
        assert!(home.join("trophies").is_dir() && !home.join("dev_hdd0.part").exists() && own.join("dev_hdd0").is_dir());
        put(root(&own).join("savedata/BLUS31159-DYNASTY-Q"), "week 2");
        settle(&own, &home).unwrap();
        assert_eq!(now(&root(&home)), "week 1"); // never over saves that are there
        fs::remove_dir_all(&r).unwrap();
    }

    #[test]
    fn names() {
        assert_eq!(split("BLUS31159-DYNASTY-Q.1798165408-12"), Some("BLUS31159-DYNASTY-Q"));
        assert_eq!(split("BLUS31159-DYNASTY-Q"), None);
        assert_eq!(split("a.b-0"), None);
        assert_eq!(label("BLUS31159-DYNASTY-Q"), "Dynasty Q");
        assert_eq!(label("BLUS31159-PROFILE-NCAA"), "Settings and profile");
        assert_eq!(label("BLUS31159-ROSTER-CFBR23V21"), "Roster CFBR23V21");
        assert_eq!((size(410_000), size(8_343_242)), ("410 KB".into(), "8.3 MB".into()));
        assert_eq!(ago(SystemTime::now() - Duration::from_secs(7300)), "2 hours ago");
        assert_eq!(ago(SystemTime::now() - Duration::from_secs(90000)), "1 day ago");
    }
}
