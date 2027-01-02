# The questions a PS3 asks outside the game

Some windows are not part of the game. The game asks the PS3's system software for them: a message with buttons, and a list of saves. Until January 1, 2027 our code answered them without
showing anything: a yes or no question got Yes, and of a list of saves the first was taken. Now they are on the screen, and the player answers.

## How it looks and works

A small window over the middle of the game's picture. **X**, Enter or a click chooses; **Circle** or Esc goes back where the PS3 allows it. Up, down and the left stick move through a list, which
shows the title of each save, its details and its date. Saving over a save and deleting one ask first, and begin on **No**. A message without buttons goes away after four seconds.

While a question is open, the game sees every controller connected and at rest. A button that answered counts for the game only after it was let go. A freeze report is not written for
the time the game waits for the player.

| Part | Where |
|---|---|
| The window | `game/dialogs.cpp`. It is a window of its own and never takes the focus: the game's window gets its messages from the thread that draws, and waiting for that thread could stop the game |
| Who asks | The toolkit: `cellMsgDialog.c`, `cellSaveData.c` and `cellGame.c`, through `libs/system/host_ui.h` ([upstream.md](upstream.md)) |
| The controllers | `cellPad_hold_from_title` and `cellPad_host_buttons` in `cellPad.c` |

| Switch | What |
|---|---|
| `NCAA_DIALOGS=0` | The old way: our code answers by itself |
| `NCAA_DIALOG_TEST=1` | Shows one of each kind, 8 seconds after the start |

## What the game really asks for

Read from the game's code, version 1.02:

| Where | What | When |
|---|---|---|
| `00368B50` | "Disc error detected. Retrying operation.", no buttons | A file of the disc cannot be read |
| `00418924` | A note about the light of the hard disk, with OK | At a start where the game does not find its data folder in `dev_hdd0`: on a new PS3, and until January 2, 2027 with our program in a folder 128 characters deep |
| `00F4C89C` | "The file was created by another user and cannot be loaded.", with OK | A save that belongs to another PS3 user |

None of the three is a question with yes and no. The game's own "Do you want to save?" and the like are its own windows, and they always worked. Saves are chosen in the game's own lists too:
it asks the system for the list, but only reads it, and then loads or saves by name and says "do not ask". So nobody's save was ever picked by our code in this game. The list window is there
for the calls that show one, should anything use them.

The PS3's keyboard window is missing on purpose: only the login of the online part calls it.

## What was checked

In the running game with `NCAA_DIALOG_TEST=1`: each kind is shown and can be answered through the controller's way, and the answers arrive. Of the game's own three messages, the note about the
hard disk has come up, and closing the game's window while it was open ended the program as usual.
The tests `test_dialog_host.c` and `test_savedata_host.c` of the toolkit check who gets which answer: a second answer, a late one, leaving a list, No to saving over a save, and deleting one save and no other.
