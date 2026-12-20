# The engine: command line, shared memory, frames and phases (contract 1)

A plugin's engine is a Windows program (`<engine exe>` in `plugin.xml`, see
[plugin-format.md](plugin-format.md)). AnimeLogon starts it in one of three modes, gives it shared
memory and, in the modes that draw, two shared textures, and reads what it says about itself. The
structures are defined in
[common/include/animelogon/pluginipc.h](../../../common/include/animelogon/pluginipc.h); their
layout is the contract. Fields are only ever added at the end; a change that cannot be made that way
raises the contract number.

## Modes

| Mode | Started by, as | When | Draws |
|---|---|---|---|
| `--host` | The logon screen, as SYSTEM, on the logon screen's desktop, beneath AnimeLogon's windows | Each time a lock screen or sign-in screen shows a theme of the plugin, once the screen is covered | Frames into the textures; once woken, its own window |
| `--prepare` | The logon screen, as SYSTEM, without a window | While somebody uses the desktop (below) | One still picture, into a file |
| `--preview` | The settings app, as the signed-in user | While the theme page or the lock screen preview shows the plugin's theme | Frames into the textures |

The engine is not started at all while the plugin is turned off in the settings app, while the
frame rate setting for the power state is **Still picture only**, or after it failed on three lock
screens in a row (until the person chooses **Try again** in the settings app, another version is
installed or its theme stops being shown). Its theme then shows the still picture.

At most one engine runs on a lock screen: the plugin of the primary display's theme, else the first
display's. Displays that show the same plugin show its frames; a display with another plugin shows
that plugin's still.

## Command line

```
engine.exe --host|--prepare|--preview --contract 1 --package <folder>
           [--state <folder>] [--log <file>] [--still-out <file>]
           --ipc <command> <status> [<back> <front>]
```

| Argument | Meaning |
|---|---|
| `--contract` | The contract AnimeLogon speaks. Leave with exit code 4 if it is not one you know. |
| `--package` | The installed plugin's folder, which is also the working directory. Only read it: a change to anything under `engine/` keeps the plugin from starting, and an update replaces the folder whole. |
| `--state` | Host and prepare modes: a folder of your own for each theme of the plugin, `%ProgramData%\AnimeLogon\plugins\<plugin id>\<theme id>`, kept across screens, versions and restarts. Both modes of a theme use the same folder, never at the same time. AnimeLogon deletes it when the plugin or the theme is uninstalled. None in preview mode. |
| `--log` | Where to write your log. Host and prepare modes: `%ProgramData%\AnimeLogon\logs\plugin-<plugin id>.log`, which **View log** in the settings app opens. Preview: `%LOCALAPPDATA%\AnimeLogon\plugin-<plugin id>-preview.log`. |
| `--still-out` | Prepare mode: the file to write the still to (below). Host mode: where you may write a fresh still while the screen is locked ([below](#a-fresh-still-on-the-lock-screen)). New in host mode in AnimeLogon 1.2.0. |
| `--ipc` | Handle values in decimal: the `Command` mapping (read-only), the `Status` mapping (read and write) and, in host and preview modes, the back and front textures. They are inherited; open nothing of AnimeLogon's by name. |

The engine runs in a job that ends it when AnimeLogon's side goes, and it inherits only the handles
on its command line. A program of yours started some other way, outside that job, is ended by
AnimeLogon when your plugin is updated or removed and when AnimeLogon is uninstalled (any process
whose program lies in your plugin's folder); one that keeps running between screens should also
leave by itself once AnimeLogon's service is gone. One that belongs to the lock screen your engine
draws, such as a window that waits for the desktop to appear, has to leave with the engine when
another theme takes its place: the rotation can change the theme while the lock screen stays up
(from AnimeLogon 1.4.0 on). The engine can tell: `stop` is set with no `wake` before it, and the session
is still locked. AnimeLogon may add arguments in a later contract; ignore those you do not know.

## Shared memory

`Command` (AnimeLogon to the engine):

| Field | Meaning |
|---|---|
| `contract`, `size` | `1`, and `sizeof(Command)`. Leave with exit code 4 if they are not what you expect. |
| `mode` | 1 host, 2 prepare, 3 preview. |
| `width`, `height` | The textures' size in pixels: in host mode the primary display's; in preview one of a few sizes from 640 to 2560 wide; in prepare mode the size of the still to write (`<scene width height>`). |
| `dpi` | The primary display's DPI, scaled to the preview's size in preview mode. |
| `adapter` | The LUID of the graphics adapter the textures are on; in prepare mode, of the one to draw the still on. Create your Direct3D 11 device on it. 0 is Windows' default adapter; up to AnimeLogon 1.2.0 it is always 0 in prepare mode. |
| `fps` | The frame rate to draw at most: the person's setting for the power state, or 30 in preview. 0 is the display's own rate. |
| `quality` | Reserved. |
| `advance` | Prepare mode: 1 picks the next screen's picture, 0 keeps the one picked. |
| `audio` | Preview mode: 1 lets the plugin play its voice and music ([Sound](#sound)). |
| `insertAfter` | Host mode: the `HWND` of AnimeLogon's window on the primary display. Put your window directly beneath it when you take the screen over. |
| `stop` | Nonzero: leave now. AnimeLogon waits about a second, then ends the process. |
| `running` | Reserved. |
| `wake` | Host mode: nonzero once the screen was woken. Take the screen over. |
| `sequence` | Odd while AnimeLogon writes `values`, `phase` and `mock`. Copy them only when you read the same even number before and after. |
| `phase`, `mockCount`, `mock[8]` | Preview mode: 0 the lock screen, 1 the sign-in screen, and where the preview's stand-in sign-in controls are, in texture pixels (below). |
| `pointerSequence`, `pointerX`, `pointerY`, `pointerDown` | Preview mode: the pointer over the preview in texture pixels (−1 outside), and whether its button is down. Written like `sequence`, once per event; read the newest once a frame. |
| `valuesBytes`, `values` | The theme's values for the plugin's settings (below), at most 16384 bytes. |
| `furniture` | Host mode: the handle value of the components texture (below), or 0. It is inherited, but not on the command line. Present when `size` reaches it. |
| `partCount`, `parts[8]` | Where the theme puts the plugin's parts ([below](#parts)), written like `values` (`sequence`). Present when `size` reaches them. |
| `soundLevel` | How loud your music and the rest of your sound may be ([Sound](#sound)). Present when `size` reaches it. |
| `voiceLevel` | How loud a voice may be ([Sound](#sound)). Present when `size` reaches it. |
| `soundDevice` | Host mode: the output device to play on ([Sound](#sound)). Present when `size` reaches it. |
| `layerCount` | How many layers to give the cover of with each frame: as many as `plugin.xml` lists, or 0 for none ([Layers](#layers)). Fixed for the run. Present when `size` reaches it. |
| `under[8]` | Host mode: as `furniture`, the components under each layer and over the one below it, or 0 ([Layers](#layers)). Present when `size` reaches them. |
| `cover2` | Host and preview mode, with more than four layers: the handle value of the texture for the cover of the fifth and those after it ([Layers](#layers)), or 0. It is inherited, but not on the command line. Present when `size` reaches it. |

`Status` (the engine to AnimeLogon):

| Field | Meaning |
|---|---|
| `contract`, `size` | Leave as AnimeLogon wrote them. |
| `state` | 0 starting; 1 frames are arriving; 2 took over (host); 3 failed, say why in `error`, then leave; 4 prepared (prepare); 5 idle (host, below). |
| `frames` | Frames released to AnimeLogon so far. |
| `heartbeat` | Moved on by your frame thread at least once a second, in every state. In host mode, after taking over, ten seconds without it moving ends the engine and shows Windows' own sign-in screen. |
| `front` | What the front holds with the frame just released: 0 nothing, 1 a front layer, 2 the cover of the layers ([Layers](#layers)). Write it before releasing the back. |
| `roomRevision` | Prepare mode: 0 or more, moved on whenever the picture the next screen shows changes. |
| `wakeSeen` | Host mode: the `wake` value you acted on. |
| `tookOverTick` | Host mode: `GetTickCount64()` when you set state 2. |
| `result`, `error` | An `HRESULT` and a sentence, for the log, when you fail. |
| `room` | Printable ASCII, at most 63 characters: what is drawn now (host, preview) or next (prepare). It goes into AnimeLogon's log, and the still is named by its revision. |
| `furniture` | Host mode: −1 (as AnimeLogon writes it) unless you draw the components handed to you at the wake. If you do, from the wake on: how much of them shows, in thousandths. Set it before state 2. |
| `prepareAgainMs` | Prepare mode: 0, or how long after this still you want the room drawn again, in milliseconds ([below](#prepare-mode)). New after AnimeLogon 1.1.0, which leaves it unread. |
| `partsSequence`, `drawn[8]` | Where you draw each part now ([below](#parts)). Add one to `partsSequence` before writing `drawn` and one after, so that it is odd while you write. |
| `stillSequence`, `stillRevision`, `stillRoom` | Host mode, before the wake: a fresh still you wrote to `--still-out` ([below](#a-fresh-still-on-the-lock-screen)), its revision and its room (printable ASCII, at most 63 characters). Rename the still over `--still-out` first; then add one to `stillSequence`, write the other two, and add one again, so that it is odd while you write them. New in AnimeLogon 1.2.0: present when `size`, as AnimeLogon wrote it, reaches them -- read it before you write your own. |

## Sound

AnimeLogon decides whether a plugin is heard, how loud and on which output, as it does for its own
sound: each sound field carries one of the person's sound settings in AnimeLogon as AnimeLogon applies
it. Your own settings decide what you play, and how loud your voice and your music are against each
other. Follow these fields rather than offering settings of your own for the same things, so that the
person's sound settings hold for every theme. The levels are worked out by AnimeLogon -- its volume, its
switch, giving way to other programs -- and you only multiply by them, so a change in how they are
worked out reaches your plugin without an update of it.

| Field | AnimeLogon's setting (settings.ini) | What to do |
|---|---|---|
| `audio` | -- | Preview mode: 1 lets you play your voice and music; with 0 play none. Read it at the start; it does not change. In host mode you may always play. |
| `soundLevel` | **Play sound** (`audio`), **Volume** (`audio_volume`), **Mute while other audio plays** (`video_audio_yield`) | How loud your own sound -- your music and everything else but a voice -- may be, in thousandths of what your own settings make it. Host mode: 0 while the person has AnimeLogon's sound switched off, their AnimeLogon volume otherwise. Host and preview modes: falling to 0 over half a second while another program makes sound and coming back over a second and a half after it stops. Read it every frame and multiply your output by it. 1000 in prepare mode, and until AnimeLogon first writes it. |
| `voiceLevel` | **Play sound**, **Volume** | How loud a voice -- a character speaking -- may be, in thousandths of what your own settings make it: as `soundLevel`, but it does not fall while another program makes sound, since the person hears a voice over whatever else plays. Host mode: 0 while AnimeLogon's sound is switched off, their AnimeLogon volume otherwise; preview mode: 1000. Read it every frame and multiply your voice by it. |
| `soundDevice` | **Output device** (`audio_device`) | Host mode: the output device the person chose, as the endpoint id Windows gives it (`IMMDevice::GetId`), UTF-16 ending in 0; empty when they chose none (**Same as Windows**). Play all your sound there while it is connected, as AnimeLogon plays its own; while it is not, and when it is empty, play where you would by yourself (the signed-in person's default output). Read it at the start; it does not change. Empty in preview and prepare modes. |

Each field is there only when `size` reaches it:

- `soundLevel` and `voiceLevel` are in every AnimeLogon that runs plugins (1.2.0 and later).
- `soundDevice` is new in AnimeLogon 1.3. Under 1.2.1 or older you may, in host mode, read
  `audio_device` from `%ProgramData%\AnimeLogon\settings.ini` yourself, which is what the field would
  say: UTF-8 `key = value` lines, a line beginning with `#` or `;` is a comment, and `auto` or no such line means none is
  chosen. Your plugin then plays where the person chose under those versions too, and an update of it
  does not wait for one of AnimeLogon. Read nothing else from that file.

## Frames

- Two textures, **back** and **front**: `DXGI_FORMAT_B8G8R8A8_UNORM`, premultiplied alpha,
  `width` × `height`, shared as NT handles with keyed mutexes. Open them with
  `ID3D11Device1::OpenSharedResource1`.
- **Back** is the whole picture, opaque. **Front** holds only what stands in front of the components
  (characters, for example), transparent elsewhere. AnimeLogon draws the theme's components between
  the two. A frame need not have a front.
- To give a frame: `AcquireSync(0, 0)` on the back (do not wait: if AnimeLogon has not taken the last
  frame, skip this one), draw. For a front: `AcquireSync(0, 0)` on it, draw, flush,
  `ReleaseSync(1)`. Then set `Status::front` to 1 (2 for a [cover](#layers)) or 0, flush, `ReleaseSync(1)` on the back, and add
  one to `Status::frames`. AnimeLogon takes key 1 without waiting, copies both, and releases key 0.
- Set `state` to 1 with the first frame. Draw no faster than `fps`.

## Layers

For a plugin whose `plugin.xml` has [`<layers>`](plugin-format.md#layers). Where `layerCount` is not 0,
the front texture carries their **cover** in place of a front layer, and `Status::front` is 2:

- Channel k of the front -- R for the lowest layer in `plugin.xml`, then G, B and A -- says how much of
  each pixel of the back, as it is seen, belongs to layer k **or to one over it**: 0 to 255, never more
  than the channel before it, and 0 in the channels past `layerCount`. With characters and then stalls in
  front of them, R is where either is seen and G where the stalls are. What a stall hides of a character
  does not count: the pixel is the stall's.
- With more than four layers the fifth and those after it are in `cover2` likewise, its R for the fifth: a
  texture as the front is, opened, acquired and released as the front is, with each frame whose
  `Status::front` is 2. With four or fewer it is 0.
- It belongs to the frame it is released with. A soft edge is a value between. Light that is only added
  to the picture (rays, a glow) is no part of a layer.
- AnimeLogon draws the back, the components under the first layer, the back again as far as that layer's
  channel covers, and so on. So the back is always the whole picture, whatever lies between its layers.
- Frames without a cover (`front` 0) show every component over the picture.

In host mode `layerCount` is 0 unless a component of the theme lies under a layer, so a cover nobody needs
costs nothing. In prepare and preview mode it is always the number `plugin.xml` lists.

**The still's cover.** With `layerCount` not 0, write a second bitmap with each still, in prepare mode and
[on the lock screen](#a-fresh-still-on-the-lock-screen): the same size and layout as the still, its B, G, R
and A bytes the channels above, to the path of `--still-out` with `.cover` after it; with more than four
layers a third one, as `cover2` is, with `.cover2` after it. Put them in place before the still. Without
them the components under a layer come in with the engine's frames.

**The components at the wake.** `under[k]` carries the components directly under layer k as `furniture`
carries those over all the layers: the same kind of texture, drawn at the same moment, taken the same way.
An engine that takes one takes them all. Draw each, from the lowest up, into your picture times 1 minus
layer k's channel of the cover of that moment, then `furniture` over everything. `Status::furniture` speaks
for all of them. With `layerCount` 0, `furniture` carries every component.

New in AnimeLogon 1.3; earlier versions refuse a plugin that has `<layers>`.

## On the lock screen (host mode)

1. **Cover.** AnimeLogon covers the screen with the still and starts the engine. The engine has 60
   seconds for its first frame (time with the display off does not count); then frames cross-fade
   in over the still. The theme's components come in with the first frame, as they would with any
   wallpaper's picture, and at the latest two seconds after the screen came up. Once frames come,
   two seconds without a new one while the display is on is a failure. AnimeLogon's background music
   does not play with a plugin's theme: the plugin's sound is its own, as loud as `soundLevel` lets
   it be, and its voice as loud as `voiceLevel` does, on the output `soundDevice` names.
2. **Wake.** When the person presses a key or clicks, AnimeLogon keeps that press and sets
   `Command::wake`. Show your own window, directly beneath `insertAfter`, set `wakeSeen` and
   `tookOverTick`, and set `state` to 2. You have 1.5 seconds; otherwise the engine is ended and the
   screen gives way as any theme's does. AnimeLogon's windows then fade out over yours as the theme's
   wake transition says -- unless you took its components (below), in which case its window on the
   primary display goes at once.

   **The components at the wake.** Just before it sets `wake`, AnimeLogon draws the theme's
   components as they stand -- the clock and whatever else the theme places on the primary display --
   into the components texture (`Command::furniture`): `B8G8R8A8_UNORM`, premultiplied, transparent
   elsewhere, the size of the other two, shared with a keyed mutex. AnimeLogon takes key 0, draws,
   releases key 1. An engine whose picture stays up for a while after the wake, and that wants the
   components to stay with it and leave with it rather than fade out over a picture that has stopped,
   takes them: `AcquireSync(1, …)` when it sees `wake`, copies the texture, `ReleaseSync(0)`, draws
   the copy into its own picture from that frame on, sets `Status::furniture` to how much of it shows
   (1000, then down to 0 as its picture leaves), and only then sets `state` to 2. Leave it alone and
   leave `Status::furniture` at −1 otherwise.
3. **Password screen.** From then on the password screen is the engine's: what it draws there and
   which input it takes. Windows' own sign-in controls are under its window. Keep `heartbeat`
   moving.
4. **Leaving.** Once the desktop is reached, leave with exit code 3. You may also leave with exit
   code 3 at any moment after you took over, even while AnimeLogon's windows are still fading out
   over yours: an engine that only plays its own wake and leaves the password screen to Windows does
   that. Windows' own sign-in is then what is beneath. If nobody signs in and you go
   back to the picture you showed before the wake, set `state` to 5 (idle), watch no input of your
   own, and wait for `stop` (exit code 0): AnimeLogon covers the screen again and starts a new engine,
   as for a new lock screen. An engine still running 15 seconds after the session is in use is
   stopped.

   Windows can also reach the desktop with nobody having woken the screen, when it signs in
   automatically. AnimeLogon then sets `stop`; an engine that sees the desktop first may leave by
   itself, with exit code 0.

A run fails when the engine leaves before it took over (whatever the exit code, except 0 once the
desktop was reached without a wake; up to AnimeLogon 1.2.1 that failed too) or afterwards with a code
other than 0 or 3, sets state 3, stops giving frames, does not take over in time, or stops
its heartbeat on the password screen. Before the wake, the lock screen then shows the still for the
rest of that screen; on the password screen, Windows' own sign-in shows. Either way the screen counts
as failed, and three failed screens in a row and the engine is not started again until the person
chooses **Try again** in the settings app or another version is installed. A first frame that does not
come within 60 seconds ends the engine too, but is not counted. How each run ended is shown in the
settings app's list of plugins.

Before the wake, 5 seconds without a new frame count as having stopped giving frames, and you have 3
seconds from the wake to take over (2 and 1.5 up to AnimeLogon 1.2.0). Time in which nobody can see the
logon screen's desktop is left out, and you need draw nothing in it: while the display is off and, from
the version after 1.2.0, while another desktop is in front, as when Windows' own lock screen has not been
turned off and covers the logon screen until somebody dismisses it.

Exit codes:

| Code | Meaning |
|---|---|
| 0 | Told to stop before any wake, or idle and told to stop; in prepare mode, the still is written. |
| 2 | No Direct3D device. |
| 3 | Woken, and the screen has gone by; or left by choice at any moment after the takeover. |
| 4 | The command line or the shared memory is unusable (contract, size). |
| Any other | An abnormal end, counted as a failure. |

### A fresh still on the lock screen

The still the screen came up on, and the sign-in background baked from it, were drawn at the desktop
before the lock. A picture that follows the time of day may have moved on since -- locked in the
afternoon and woken at night -- and Windows would show the old light behind the password screen.
Given `--still-out` in host mode, before the wake, when the room you draw or its light is no longer
the still's:

1. Draw the room as prepare mode would, lit for now, the textures' size (`width` × `height`), off
   your frame thread so that the lock screen does not stop for it.
2. Write the still as a prepare-mode still to another file and rename it over `--still-out`
   (`MoveFileEx` with `MOVEFILE_REPLACE_EXISTING`); if the rename fails, try again a moment later.
   Then add one to `Status::stillSequence` (odd: being written), set `stillRevision` (moved on, as
   `roomRevision` is when the picture changes) and `stillRoom`, and add one to `stillSequence` again.
3. Remember the room and its light in `--state`, as for a prepared still, so that the next screen
   starts from it.

AnimeLogon takes it into the library as the theme's still and bakes the sign-in background from it
at once; Windows fades its credential screen's background over to it. Write one for a room at most
every 2 minutes, and none after the wake. Only where the `Status` AnimeLogon made reaches these
fields (its `size`, as AnimeLogon wrote it).

## Prepare mode

The still that covers a screen before the engine draws, the sign-in background and the other
displays' pictures are made from a still of the room the next screen shows, so that the first frame
matches them. Prepare mode draws it, while somebody uses the desktop and no engine has the password
screen:

- **Keep** (`advance` 0): the theme has no still yet for the plugin's version, its values and the
  room picked (just installed, updated, or values changed). Draw the room already picked; pick one
  if there is none.
- **Advance** (`advance` 1): after a screen showed the plugin, once the desktop has been in use for
  `<timing prepare_after_desktop_ms>` without a break. Pick the next screen's room and draw it. At
  most once per screen.
- **Again** (`advance` 0): you asked for it. A picture that follows the time of day goes stale while
  the desktop is in use, and the next screen may come hours later. As you write a still, set
  `prepareAgainMs` to how long after it the room should be drawn again: say a few minutes while the
  light changes quickly, an hour while it does not, 0 for never. AnimeLogon starts you again once that
  has passed, while somebody uses the desktop -- not sooner than 2 minutes after, and not at all if an
  advance or a keep for the theme comes first, whose still asks for itself. Draw the room already
  picked as it looks now, and move `roomRevision` on if the picture changed: the still and the sign-in
  background are named by it, and one with the same revision is not baked again.

From AnimeLogon 1.3, none of them is started while the display is off, nor until it has been
back on for 20 seconds. A lock before then comes up on the still there is, which may be hours old, as it
may be after the PC slept: if your picture follows the time of day, remember the light you drew the still
in and start the first frame from it, so that the screen moves on to the present instead of jumping.

Write the still to `--still-out` as a 32-bit top-down BMP: a `BITMAPFILEHEADER`, a
`BITMAPINFOHEADER` with `biWidth` = `width`, `biHeight` = −`height`, 32 bits, `BI_RGB`, then
`width` × `height` BGRA pixels. Then set `room`, `roomRevision` and `state` 4, and leave with 0.
Remember the room in `--state`, so that host mode draws it first. You have 60 seconds; a lock or a
sign-out ends the engine at once.

## Preview mode

The settings app shows the plugin's theme with its frames: on the theme page, and in the lock screen
preview, which also shows the sign-in screen after a wake.

- `phase` 0 is the lock screen. `phase` 1 is the sign-in screen: draw the back transparent but for
  what you show over the sign-in screen; the page draws a stand-in of Windows' sign-in screen under
  it. `mock` gives where its controls are, in texture pixels: 0 the account picture, 1 the user name,
  2 the password box, 3 **Sign-in options**, 4 the power and accessibility buttons. Frames drawn
  before you saw a new phase are not shown.
- The pointer arrives in `pointerX`, `pointerY` and `pointerDown`.
- Values change while the engine runs (`sequence`). Nothing is kept: there is no `--state`.
- It runs as the signed-in user, who can run but not change the files under `engine/`.

## Parts

A plugin's `<part>` elements ([plugin-format.md](plugin-format.md#parts)) are things you draw that the
person places, and a theme may hold more than one of a part (`max`). `Command::parts` has a slot for
each instance -- each part's first, then those added, part by part in the order `plugin.xml` lists
them -- and `partCount` says how many:

| Field | Meaning |
|---|---|
| `id` | The instance's name, printable ASCII ending in a zero byte: the `<part id>` for a part's first, `<part id>-2` and on for those added. Its own settings come in `values` under this name. |
| `kind` | Which `<part>` it is, from 0 in the order `plugin.xml` lists them. |
| `page` | The page it is on: 0 the lock screen, 1 the sign-in screen (as `phase`). |
| `flags` | `kPartPlaced` (1): `box` is where the person put it. Without it, place the part as you would by yourself. |
| `box` | When placed: where it goes, in texture pixels. It may run past the texture's edges. |

- Draw a placed part in its box: its height is the part's height, and the box has the part's
  `aspect`. What belongs to the part -- where it may be clicked, a caption under it -- goes with it.
- Draw a part only on its page: a sign-in part once you have taken the screen over (host mode), or in
  `phase` 1 (preview mode).
- Each frame, before you release it, write in `Status::drawn` where you draw each part, slot for
  slot, in texture pixels: its box, or where you put it yourself. Leave a zero width for a part you
  do not draw now. The settings app marks the parts there, for the person to select and drag; until
  you say where one is, it cannot be.
- In host and prepare modes the slots are fixed for the run. In preview they change as the person
  moves, adds or removes an instance (`sequence`), and a frame or two later they expect it where it
  went. Place an instance you place yourself apart from the others of its part.

## Values

`Command::values` holds a `key=value` line, ending in `\n`, for every setting `plugin.xml` offers,
in its order, whether or not its `when` holds: the theme's value where the setting takes it, its
default otherwise. Then a line for each of each part instance's own settings, as
`<instance>.<setting id>=<value>` (`character-2.who=owl`), in the order of the slots. A value saved under a renamed id (`<migrate>`) counts for the new one. A file
setting is the full path of the file the person chose, as AnimeLogon keeps it; it is left out when
nothing is chosen or the file is gone, and the plugin uses its own. A colour setting is `#RRGGBB`
or `#RRGGBBAA`, its hexadecimal digits in either case. In host and prepare modes the
values are fixed for the run.

```
room-pier=on
room-market=off
voice=on
voice-volume=80
weather=rain
caption-font=C:\ProgramData\AnimeLogon\files\5f0c…e1.ttf
```
