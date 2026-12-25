//! Older versions of saves, and deleted ones. The game keeps them (patch 0071):
//! <root>/savedata_backup and <root>/savedata_deleted hold <name>.<time>-<n>.
use std::{
    fs, io,
    path::{Path, PathBuf},
    time::{Duration, SystemTime, UNIX_EPOCH},
};

pub struct Kept {
    pub path: PathBuf,
    pub name: String,
    pub deleted: bool,
    pub saved: SystemTime,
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

/// Newest first.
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

/// Puts a kept version back. The save it replaces becomes a backup, so this can be undone.
pub fn restore(root: &Path, kept: &Kept) -> io::Result<()> {
    let live = root.join("savedata").join(&kept.name);
    fs::create_dir_all(root.join("savedata"))?;
    if !live.exists() {
        return fs::rename(&kept.path, &live);
    }
    let backups = root.join("savedata_backup");
    fs::create_dir_all(&backups)?;
    let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs();
    let start = format!("{}.{now}-", kept.name);
    let next = fs::read_dir(&backups)?.flatten()
        .filter_map(|d| d.file_name().to_string_lossy().strip_prefix(&start)?.parse::<u32>().ok())
        .max().map_or(0, |n| n + 1);
    let old = backups.join(format!("{start}{next}"));
    fs::rename(&live, &old)?;
    fs::rename(&kept.path, &live).inspect_err(|_| { let _ = fs::rename(&old, &live); })
}

/// `BLUS31159-DYNASTY-Q` reads "Dynasty Q".
pub fn label(name: &str) -> String {
    let rest = name.split_once('-').map_or(name, |(_, r)| r);
    match rest.split_once('-') {
        Some(("PROFILE", _)) => "Settings and profile".into(),
        Some((kind, own)) => format!("{}{} {own}", &kind[..1], kind[1..].to_lowercase()),
        None => rest.into(),
    }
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

#[cfg(test)]
mod tests {
    use super::*;

    fn put(folder: PathBuf, text: &str) {
        fs::create_dir_all(&folder).unwrap();
        fs::write(folder.join("PARAM.SFO"), "x").unwrap();
        fs::write(folder.join("USR-DATA"), text).unwrap();
    }
    fn now(root: &Path) -> String {
        fs::read_to_string(root.join("savedata/BLUS31159-DYNASTY-Q/USR-DATA")).unwrap()
    }

    #[test]
    fn restores_and_can_be_undone() {
        let r = std::env::temp_dir().join(format!("ncaa14-saves-{}", std::process::id()));
        let _ = fs::remove_dir_all(&r);
        assert!(list(&r).is_empty());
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
        assert_eq!(ago(SystemTime::now() - Duration::from_secs(7300)), "2 hours ago");
        assert_eq!(ago(SystemTime::now() - Duration::from_secs(90000)), "1 day ago");
    }
}
