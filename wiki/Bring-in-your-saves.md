# Bring in your saves

[All pages](README.md)

## What you have at the end

Your profile, rosters and Dynasties from RPCS3 or a PS3 are in the recomp. The saves in RPCS3 stay as they are, because the recomp makes copies.

## From RPCS3

1. Close the game.
2. In the launcher, click **Saves**, then **Bring saves in…**.
3. Choose the folder that contains `rpcs3.exe`.

You see a line for each save, such as "Dynasty Q was brought in."

4. Click **Back**, then **PLAY**. The profile loads by itself. Load a roster or a Dynasty in the game, as on the PS3.

Does the launcher find nothing? Then your RPCS3 keeps its saves in another place or under another user. Choose the folder `savedata` itself. It is in `dev_hdd0\home`, in a folder with a number such as `00000001`.

## From a PS3

A PS3 locks its saves to the console, so unlock them there first.

1. On the PS3, open the save in Apollo Save Tool and choose **Decrypt save game**.
2. Copy the unlocked save to your PC.
3. In the launcher, click **Saves**, then **Bring saves in…**, and choose the folder you copied.

## By hand

The launcher is the easier way. Without it:

1. Start the game once, so that its folders exist, and close it.
2. In your RPCS3 folder, open `dev_hdd0\home\00000001\savedata`. Copy the folders that start with `BLUS31159-`, such as `BLUS31159-DYNASTY-…`. Don't rename them.
3. In your user folder, open `Saved Games\NCAA Football 14 Recompiled\dev_hdd0\home\00000001\savedata` and paste them there. Is there one with the same name already? Move it somewhere else first, because this way nothing keeps it for you.
4. RPCS3 saves have no file `PARAM.PFD`, which tells the recomp where the save's data is. Create it in each folder that you copied: a text file with these two lines.

```text
HED-DATA
USR-DATA
```

Its name is `PARAM.PFD`, without `.txt` at the end. To see the end of names, choose **View > Show > File name extensions** in File Explorer.

A save that you unlocked on a PS3 has a `PARAM.PFD` of its own. Replace it with yours.

## From an older release of the recomp

Saves have been in your user folder since the release of December 25, 2026, so every newer release finds them by itself. For an older one, click **Bring saves in…** and choose the folder of that release.

## Go back to an older save

Nothing is lost when a save is replaced. If you already had one with the same name, the old one is kept.

1. In the launcher, click **Saves**.
2. Next to the save, click **Versions**.
3. Click **Restore** next to the version you want.

Each save keeps its last 10 versions, and one per day for 14 days. Deleted saves are on the same page, under **Deleted or replaced**.

To make a copy for yourself, click **Copy all to…**. RPCS3 can read these copies.

## If it doesn't work

| What happens | What to do |
| --- | --- |
| "There is no NCAA Football 14 save (BLUS31159) in that folder." | Choose the folder `savedata` itself, as above. |
| "… it comes from a real PS3, which locks its saves." | Unlock it on the PS3 first. |
| "… it is damaged or not complete." | Copy the whole folder of the save again, with all files in it. |
| "… is here already." | Nothing to do. The recomp has the same save. |
| The rosters are still the original ones | The roster is there, but the game doesn't load it by itself. Load it in the game. |

Your saves are in `Saved Games\NCAA Football 14 Recompiled` in your user folder.

## What has been tried

- Seen in the game: a Dynasty from RPCS3, played for a week, saved and loaded again. A profile and rosters from RPCS3, and a damaged roster that was replaced by its last good version.
- Not seen yet: a save that was unlocked on a PS3, and one that was moved by hand.

Next: [Change the picture and the frame rate](Change-the-picture-and-the-frame-rate.md).
