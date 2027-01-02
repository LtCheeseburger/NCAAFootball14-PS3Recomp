# Every screen, and whether it works

Opened one after the other in the running game on January 1, 2027, with the official 1.02: the original game and College Football Revamped V21. "Works" means that the screen opened, answered the controller and went
back. Where a game was played, it says so. Nothing on this list hung or crashed.

| Main menu | Screen | Original | Revamped |
|---|---|---|---|
| **Play Now** | Exhibition | Whole games | Whole games |
| | Nike Skills Trainer | Works | Works, one drill begun |
| | Practice | Works | Works: plays, replay, quit |
| | Coach | Works | Team and profile pages opened |
| | One-Button Mode | Works | Works, kick-off played |
| | Mascot Mash Up | Works | Works, first plays played |
| **Dynasty** | New Dynasty: coach, job, contract, season, week, save, load | Works, one week played | Works, one week played |
| | A Dynasty from RPCS3 | Loads, one week played, saved, loaded again | Not tried |
| | What's New | Works | Works |
| | Use Existing Coach | Not opened | Not opened |
| | Join an online Dynasty | Not available | Not available |
| **2013 Season** | Choice of school | Works | Works |
| **Road to Glory** | New player, one game, save, quit, load | Works, up to the second week | Start page only |
| | Heisman Challenge | Not opened | List of players opens |
| **Team Management** | Playbooks, depth chart, rosters, coaches, Create-a-Player | Works | Works |
| | Uniform Store, TeamBuilder, Roster Share | Not available | Not available |
| **Settings** | The game's own pages | Difficulty and rules opened | All opened |
| | PC Settings | Works | Works |
| | Origin, Quick Messages, ESPN Settings | Not opened | Not available |
| **My NCAA Legacy**, **Extras** | | Open, the pages behind their tiles not | Works |
| **Ultimate Team**, **Online** | | Not available | Not available |
| **Mods**, **Exit Game** | Ours: [menus.md](menus.md) | Works | Works |
| In a game | Pause menu, replay, super sim, highlights, quit | Works | Works |

**Not available** means that the game asks to log in, says "The connection failed!", and goes back to the menu. RPCS3 shows the same message.

Typing a name works with the on-screen keyboard.

## Known faults

- **A game between two computers can stand still after a touchdown.** Seen when nobody touches the controller: the celebration never says that it is over, and the extra point waits for it. Any button ends it, so a
  person who plays does not meet it. The check for the end of a play (`00A9A9B4`) waits for the scene player (`0012332C`). Not fixed.

## Not tried

- A whole Road to Glory season, and the Heisman Challenge
- 2013 Season beyond the choice of school
- Three and four controllers ([GAME-9](roadmap.md#game-9))
