# Player states: what each player on the field is doing

The game drives every player with "assignment" states such as Man Coverage, Run Route or Stiff Arm. This page explains
how they work in v1.02 and where to change them. Read from the code on 2026-12-25. Not yet confirmed by a trace of a live
play. All addresses and numbers are hexadecimal.

```powershell
python tools/function_map.py state ?
python tools/function_map.py state StiffArm
```

The first command lists all states. The second lists that state's functions and every function that uses it.

## How it works

- Each state is **one shared object**. The player is passed to it on every call. Do not store data for one player in it.
- Each player has a **stack** of states at player+370. The top one is active. The others wait under it.
- A state is looked up by **number** with `PlayStateManager.GetById` (00CA4D00).
- `PlayStateManager.CreateAll` (00CA5588) builds all 103 numbered states. The number list below comes from that code.
  Each name is the text that the state's own `GetName` returns.

## The functions of a state

A state's table lists its functions. They receive the state in r3 and the player in r4.

| Slot | Name | Called when |
|---|---|---|
| +00, +04 | `Destroy`, `DestroyAndFree` | The object is destroyed |
| +08 | `Enter` | It becomes the active state. Returning 1 means it has already finished |
| +10 | `Update` | Each update, with the time step in f1. Returning 1 means it has finished |
| +14 | `EarlyUpdate` | Before `Update`, only when the caller asks for it. Same return value |
| +18 | `CanInterrupt` | Another state wants to take over. Anything but 1 makes the new state wait |
| +1C | `HandleEvent` | A message is sent to the active state |
| +20 | `Exit` | It stops being the active state |
| +38 | `GetName` | Returns its name |

The purpose of slots +0C, +24 to +34 and +3C onward is not established. Many states use the same do-nothing function for slots
they do not need: 0003DAB0 returns at once, 00011E80 returns 0 and 0003A770 returns 1. **Do not replace those three.** Unrelated
code shares them. A name such as `PlayState.SharedBy59.Destroy_00B893F0` also means that a change affects several states.

## The stack functions

| Address | Name | Effect |
|---|---|---|
| 00801BFC | `PlayStateStack.IndexOf` | Position of a state, or FF if the player does not have it |
| 008016F0 | `PlayStateStack.InsertAt` | Adds a state at a position |
| 00801848 | `PlayStateStack.Interrupt` | Takes over now if the active state allows it. Otherwise the new state waits |
| 00801A24 | `PlayStateStack.Replace` | Replaces the active state and drops the waiting ones |
| 00801B1C | `PlayStateStack.ReplaceTop` | Replaces only the active state, by force if r6 is set |
| 00801360 | `PlayStateStack.Remove` | Ends a state and activates the next one |
| 008014AC | `PlayStateStack.Update` | Runs the active state |

An entry is 10 bytes and starts with the state object. The byte at +11 of the stack is its number of slots. An empty entry ends the list.

## Where to make a change

| Goal | Start at |
|---|---|
| Change how a move behaves | That state's `Update` |
| Change what happens as it starts | Its `Enter` |
| Make a move cancellable, or not | Its `CanInterrupt` |
| Change when a move happens | The functions listed under "Used by". Those that say `Starts` begin it |
| Log what every player does | `PlayStateStack.EnterTop` (0080121C). Calls through `SendMessage` (00801C64) bypass it |

`Checks`, `Starts` and `Removes` mean the function looks up that state number and passes it to a stack function within the next 16
instructions. `Looks up` means no such call follows, so the use is unknown. States chosen by a number held in memory do not appear.

## State numbers

| | | | |
|---|---|---|---|
| 00 AssNone | 01 RunEndzone | 02 ChaseBall | 03 AssMoveDirDist |
| 04 AssMoveDirDistConst | 05 FaceDir | 06 Dive | 07 Scramble |
| 08 RunRoute | 09 ReceiverCut | 0A GetOpen | 0B Pitch |
| 0C OptionHandOff | 0D ReceiveHandoff | 0E Unnamed_01903A88 | 0F RunBlock |
| 10 KickKickoff | 11 KickReturn | 12 LeadBlock | 13 ManCoverage |
| 14 ZoneFlat | 15 ZoneHook | 16 ZoneCF | 17 ZoneDeep |
| 18 ShowBlitz | 19 Delay | 1A InitialMove | 1B SpotFG |
| 1C KickFG | 1D Punt | 1E StopClock | 1F Kneel |
| 20 ReceivePitch | 21 PullBlock | 22 ReadAndBlitz | 23 TurnRunRoute |
| 24 OptionRoute | 25 OptionRouteExtra | 26 HandoffTurn | 27 HandoffGive |
| 28 HandoffFake | 29 PassRush | 2A OptionRun | 2B OptionFollow |
| 2C AssWedgeBlock | 2D AutoMotion | 2E AutoMotionSnap | 2F DefMovement |
| 30 OverrideFormPos | 38 AssDisabled | 39 Jump | 3A MoveToLine |
| 3B AssSetAnim | 3C Fall | 3D GetUp | 40 Pass |
| 41 WrapTackleOffensive | 42 WrapTackleDefensive | 43 MoveToCatch | 44 PlayBall |
| 45 CCCatch | 46 AssTimeout | 47 WrapBlock | 48 Juke |
| 49 Spin | 4A Hurdle | 4B Chuck | 4C AssDefPrePlay |
| 4D StiffArm | 4E KickReady | 4F RecieveSnap | 50 GetBall |
| 51 Stumble | 52 TightRope | 53 DefensiveRushMove | 54 Motion |
| 55 AssPlayOver | 56 MoveToPoint | 58 AssOffPrePlay | 59 AssQBPrePlay |
| 5B Injury | 5C Slide | 5E KickoffSpotBall | 5F AssWaitForFlag |
| 61 AssSetAnimFaceDir | 62 StayInPose | 63 DefensiveCut | 64 HitStick |
| 65 Snap | 66 AssOptionTrans | 67 StripBall | 68 AssCoach |
| 69 WrapCelebrationTeamMate | 6A WrapCelebrationKeyPlayer | 6B KickReturnAssist | 6D ReadAndReact |
| 6E AssGiveUp | 6F DelayGetup | 70 PitchKey | 71 AssOnfieldRefs |
| 72 AssOnfieldRefsAnim | 76 CannedAnimation | 77 NonScriptableAssignment |  |

`RecieveSnap` is the game's own spelling. `Unnamed_` states do not return a plain name.

These tables have no number in `CreateAll`: AssAnimScript, AssMascot, AssMascotMove, AssPlayOver@018FDA80, AutoMotion@018FD948, KickKickoff@018FD9B0, KickReady@018FDA20, LegacyPassBlock, LegacyRunBlock, PassBlock, RunEndzone@018FDAE8, Unnamed_01903B08, Unnamed_019049A0. Some are second copies of a numbered state, marked with their table address.
