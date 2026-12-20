# Plugin format: `.alplugin` and `plugin.xml`

A plugin is a scene drawn by a program of its own. AnimeLogon covers the lock screen with the
plugin's still picture, starts its program (the *engine*), takes its frames, draws the theme's
components over them and, when the screen is woken, hands the screen over to it. The engine runs as
SYSTEM and may keep the password screen. How it talks to AnimeLogon is in [engine.md](engine.md).

This is contract `1`. A plugin built for another contract is refused, at install and before each
start.

## Security model

- **Released builds take only the maintainer's plugins.** A program of AnimeLogon's that carries a
  code signature installs and starts a plugin only when AnimeLogon's maintainer vouches for it: its
  `plugin.sig` is a signature of `plugin.xml` by one of the maintainer's keys built into it, or its
  `plugin.xml` is one the build knows by its SHA-256. Anything else is refused at install, and an
  installed plugin that is not vouched for shows its still and never starts. A build without a
  signature, as anyone builds it from the source, takes any plugin. Neither limits what a plugin's
  program does.
- **Its program has the whole computer.** On the logon screen the engine runs as SYSTEM, sees what
  is typed on the password screen and can do anything to the computer and every account on it.
- **The person is warned every time.** Before a plugin is installed, and before every update, the
  settings app shows a warning that says so, with the name, version and author the plugin states,
  marked as not verified -- or, for a plugin the maintainer signed, that the publisher is verified and
  that this limits nothing. The install button stays off until the person ticks that they understand;
  Cancel is the default. The administrator's prompt comes after it.
- **Only one way in.** A plugin comes in only through the settings app's elevated install, into a
  folder only administrators can change. Theme packages (`.altheme`), component packages and the
  Steam Workshop never carry a program, and AnimeLogon refuses any that tries.
- **What is checked is that it is whole, and unchanged.** At install, every file must be the size
  and SHA-256 that `plugin.xml` lists. AnimeLogon records the SHA-256 of that `plugin.xml`; before
  each start of the engine, `plugin.xml` must still hash to it and every file under `engine/` must
  still match it. This catches damage and changes made after installation. It says nothing about
  whether the plugin is safe.
- **The signature.** `plugin.sig` is ECDSA P-256 over the SHA-256 of `plugin.xml`'s exact bytes, 64
  bytes, r then s. It is kept beside the installed plugin and checked again before each start. A
  signature by a key the build does not have counts as none.

## The archive

An `.alplugin` is a zip file of stored (uncompressed) entries:

| Entry | Rules |
|---|---|
| `plugin.xml` | Exactly one; at most 256 KB; UTF-8. |
| `plugin.sig` | Optional; at most 64 bytes: the maintainer's signature of `plugin.xml` (above). |
| Every other entry | Exactly the files `plugin.xml` lists, each at most 256 MB, with the size and SHA-256 it lists. |

- At most 512 entries, and at most 1 GB in all.
- Names: printable ASCII without spaces, at most 64 bytes, `/` between folders; no leading or
  trailing `/`, no backslash, no `.` or `..` parts, no folder entries, no two names that differ
  only in case.
- No compression (method 0), encryption, zip64, archive comment, links, or bytes the entries and
  directory do not account for.
- `wallpaper.ini` and `still.bmp` at the top are AnimeLogon's own and may not be listed.
- The program and every library it loads go under `engine/`. Only files under `engine/` may be run:
  they are installed so that the signed-in user may run them too, for the settings app's preview;
  every other file is only read.

Build the archive with `alc pack` in the plugin folder (or `parser pack <folder> <out.alplugin>`,
the installed AnimeLogon's parser). Windows' `tar` also makes one: run
`tar -c --format zip --options zip:compression=store -f out.alplugin plugin.xml engine assets ...`
from the plugin folder, naming the files and folders at the top.

## plugin.xml

```xml
<?xml version="1.0" encoding="utf-8"?>
<plugin id="7f3a9c21d4e85b60" version="1.0.0" contract="1">
  <name lang="en" text="Harbour at Dusk"/>
  <name lang="zh-Hans" text="黄昏港口"/>
  <author text="Example Studio"/>
  <scene width="3840" height="2160" still="still.png" thumb="thumb.png"/>
  <engine arch="x64" exe="engine/x64/harbour.exe"/>
  <engine arch="arm64" exe="engine/arm64/harbour.exe"/>
  <timing prepare_after_desktop_ms="15000"/>
  <settings>...</settings>
  <part id="guide" page="sign-in" label="Guide" aspect="0.45"/>
  <layers>...</layers>
  <migrate>...</migrate>
  <files>
    <file path="engine/x64/harbour.exe" bytes="1843200" sha256="..."/>
    ...
  </files>
</plugin>
```

A complete one is [../examples/plugin.xml](../examples/plugin.xml). Element text is not read:
everything is in attributes. Unknown elements and attributes are refused. At most 4096 elements,
nested at most 6 deep, with at most 16 attributes each.

### `<plugin>`

| Attribute | Rules |
|---|---|
| `id` | 16 lowercase hexadecimal digits, the same in every version. A newer version replaces the installed plugin of the same `id`. `0000000000000001` is AnimeLogon's own. Pick it at random once. |
| `version` | One to four numbers separated by dots, each at most nine digits (`1`, `1.2`, `1.2.3.4`). Compared number by number: `1.10` is newer than `1.9`, and `1.8` equals `1.8.0`. |
| `contract` | `1`. |
| `key` | Optional and ignored: a signature is tried against every key the build has. |

### Children

| Element | Rules |
|---|---|
| `<name lang text/>` | At least one; once per language. `lang` is `zh-Hans`, `zh-Hant`, `en` or `ja`; `text` is 1–64 printable characters. Shown in the settings app's language, else Simplified Chinese, else the first. The theme made at install takes it as its name (at most 40 characters). |
| `<author text/>` | Optional, once. Who made the plugin, 1–64 printable characters, shown as the plugin states it and marked as not verified. |
| `<scene width height still thumb cover?/>` | Once. `width` and `height` (1–16384) are the size of the plugin's pictures: the still, and what prepare mode draws. `still` names a listed picture file (PNG or JPEG) shown before the engine's first frame and in the settings app; AnimeLogon decodes it once at install into `still.bmp`. `thumb` names a listed file; it is reserved and not shown yet. `cover`, `"<gain> <offset>"`, is the light the engine's first frame on the logon screen starts in: each colour channel (0–255) times gain (above 0 to 1) plus offset (-64 to 64). The logon screen is covered with the still in that light, on every display, so that an engine which starts its picture darker and then brightens it takes over without the picture first darkening; the sign-in background and the settings app keep the still as it is. Without it, `"1 0"`. |
| `<engine arch exe/>` | At least one; once per architecture. `arch` is `x64` or `arm64`; `exe` a listed `.exe` under `engine/`. Each architecture's engine is a program of its own. AnimeLogon starts the one for the architecture it runs as and refuses a plugin without one, so one archive can serve both. |
| `<timing prepare_after_desktop_ms/>` | Optional, once. How long, in milliseconds (0–3600000), somebody must have used the desktop after a screen showed the plugin before its engine picks the next screen's picture ([engine.md](engine.md#prepare-mode)). Default 0. |
| `<settings>` | Optional, once. What the theme page offers; below. |
| `<part>` | Optional, up to 8. Something the engine draws that the person places; [below](#parts). |
| `<layers>` | Optional, once. What in the engine's picture stands in front of the components; [below](#layers). |
| `<migrate>` | Optional, once. Setting ids renamed since an earlier version; below. |
| `<files>` | Once. `<file path bytes sha256/>` for every entry but `plugin.xml` and `plugin.sig`: `path` as in the archive, `bytes` its size, `sha256` 64 lowercase hexadecimal digits. Nothing more, nothing less. `alc files <folder>` prints it. |

## Settings

A plugin's theme offers its settings on the theme page, as a scene's are offered. The values the
person picks reach the engine as `key=value` lines ([engine.md](engine.md#values)).

```xml
<settings>
  <group label="Rooms">
    <tr lang="zh-Hans" label="房间"/>
    <toggle id="room-pier" label="Pier" default="on"/>
    <toggle id="room-market" label="Market" default="on"/>
  </group>
  <toggle id="voice" label="Voice" detail="Greetings and replies" default="on">
    <tr lang="zh-Hans" label="语音" detail="问候与回应"/>
  </toggle>
  <number id="voice-volume" label="Voice volume" min="0" max="100" step="5" default="80" when="$voice"/>
  <choice id="weather" label="Weather" default="clear">
    <option value="clear" label="Clear"/>
    <option value="rain" label="Rain"><tr lang="zh-Hans" label="雨"/></option>
  </choice>
  <group label="Caption" menu="yes">
    <color id="caption-ink" label="Colour" default="#FFFFFFF5" when="$voice"/>
    <number id="caption-glow" label="Glow" min="0" max="1" step="0.05" default="0.5" when="!$weather=rain"/>
  </group>
  <file id="music" kind="audio" label="Background music" when="!$voice"/>
  <file id="caption-font" kind="font" label="Caption font" when="$weather=rain"/>
</settings>
```

| Element | Attributes | Value |
|---|---|---|
| `<group label menu?>` | `label` 1–48 characters; `menu` `yes` or `no` | A heading over the settings in it. Groups do not nest; a group holds settings and `<tr>`. With `menu="yes"` the group is a page of its own: the theme page shows a row with its label that opens a page of just its settings, as a component's backdrop opens, and lists the row while any setting in it is shown. `menu` is new after AnimeLogon 1.1.0, which refuses a plugin that has one. |
| `<toggle id label detail? default when? image?>` | `default` `on` or `off`; `image` a listed PNG or JPEG | `on` or `off`. With `image`, the theme page shows it as a tile with that picture, ticked while on, and toggles with pictures next to each other as one grid: for a choice of rooms, say. |
| `<number id label detail? min max step? default when?>` | `min` < `max`; `step` > 0; `min` ≤ `default` ≤ `max` | A decimal number from `min` to `max`. |
| `<choice id label detail? default when?>` | holds `<option value label/>`, 1–32 of them; `default` one of their values | One of the options' `value`s (1–64 printable characters, each once). |
| `<color id label detail? default when?>` | `default` `#RRGGBB` or `#RRGGBBAA` | `#RRGGBB`, or `#RRGGBBAA` with the opacity last (`00` clear, `FF` opaque), in hexadecimal digits of either case. The theme page shows a colour field with an opacity slider. New after AnimeLogon 1.1.0, which refuses a plugin that has one. |
| `<file id kind label detail? when?>` | `kind` `audio` or `font`; no `default` | A file the person chooses in the settings app, or nothing, which leaves the plugin its own. |

- At most 128 settings (32 up to AnimeLogon 1.1.0). `id` is 1–32 of `a`–`z`, `0`–`9` and `-`, each once. `label` is 1–48
  printable characters, `detail` up to 120.
- `when` shows a setting only while another holds: `$id` (that toggle is on), `!$id` (it is off),
  `$id=value` (that choice, or toggle, has that value), `!$id=value` (it has another; new after
  AnimeLogon 1.1.0). It names another toggle or choice, not a colour or file setting. A setting
  whose `when` names a setting that is not shown is not shown either.
- `<tr lang label detail?/>`, once per language, inside a group, a setting or an option, gives its
  text in another language (`detail` only in a setting). Without one, the text as written is shown.
- A file setting: the person picks an audio or font file. AnimeLogon converts audio to 48 kHz
  16-bit stereo WAV and checks fonts (TTF, OTF or TTC, at most 32 MB), keeps them in its library
  under the SHA-256 of their bytes, and gives the engine the full path of that file. The engine
  only ever reads AnimeLogon's copy, never the person's file. With nothing chosen, or a file that is
  gone, nothing is given and the plugin uses its own.
- Give each of your sounds a volume: a `<number>` whose `id` is `volume` or ends in `-volume`, shown
  (`when`) only while that sound is on. AnimeLogon's **Play sound** is off until the person turns it
  on, and your sound is silent until then ([engine.md](engine.md#sound), `soundLevel`). While it is off
  and a volume or an audio file setting is shown, the theme page says that the plugin's sound will not
  play and offers the way to the setting.
- Offer no setting for what AnimeLogon's sound settings decide: whether the plugin is heard at all,
  one volume over all its sound, giving way to other programs, the output device. The engine is told
  each of them ([engine.md](engine.md#sound)).

## Parts

A part is something the engine draws -- a character, say -- that the person places on the theme
page as they place a component: they drag it, and drag a corner to make it larger or smaller.
AnimeLogon keeps where they put it and tells the engine
([engine.md](engine.md#parts)); the engine draws it there. Until the person first moves it, the
engine places it as it would by itself.

```xml
<part id="guide" page="sign-in" label="Guide" aspect="0.45" max="2">
  <tr lang="zh-Hans" label="向导"/>
  <choice id="who" label="Who" default="fox" unique="yes">
    <option value="fox" label="Fox"/>
    <option value="owl" label="Owl"/>
  </choice>
</part>
```

| Attribute | Rules |
|---|---|
| `id` | 1–16 of `a`–`z`, `0`–`9` and `-`, starting with a letter; not `p1` to `p8`. Each once. |
| `page` | The page of the theme it is on: `sign-in`, the sign-in screen the engine keeps after a wake. `lock`, the lock screen, is reserved: this contract refuses it. |
| `label` | 1–48 printable characters: its name in the theme page's list. `<tr lang label/>` inside gives it in another language. |
| `aspect` | Its box's width over its height, 0.05 to 20. The box keeps this shape as it is resized. |
| `max` | Optional, 1 to 8, 1 without it: how many of it a theme may hold. All parts together hold at most 8. |

- A theme with a part on the sign-in screen has two pages on the theme page, **Lock screen** and
  **Sign-in screen**. The sign-in page shows a sketch of Windows' sign-in screen with the engine's
  preview frames of it over the sketch, as the lock screen preview does after a wake; the person
  selects, moves and sizes the parts there.
- **Instances.** The first of a part is always there, named by the part's `id`. A part with a `max`
  above 1 offers **Add** on that page; each one added is named `<id>-2`, `<id>-3` and so on, and can
  be removed again. The first cannot.
- **A part's own settings.** `<toggle>`, `<number>` and `<choice>` inside `<part>`, written as the
  plugin's settings are but without `when`, `image` or `<group>`, are settings each instance has
  apart, shown in its panel; no id `part`, `anchor`, `offset-x`, `offset-y` or `size`. A choice with
  `unique="yes"` is held by no two instances of the part: the first takes its `default`, one added
  takes the first value no other holds, and choosing a value another holds gives that one this one's
  value in exchange. An option of such a choice may say `shared="yes"` (new after AnimeLogon 1.1.0,
  which refuses it): any number of instances hold it at once, it counts as held by none, and choosing
  it swaps nothing -- an "Automatic" beside the characters by name, which the engine resolves. The
  engine receives each instance's settings in `Command::values` as
  `<instance>.<setting id>=<value>` ([engine.md](engine.md#values)).
- Where an instance goes is not one of its settings: it does not come in `Command::values`, and a
  change to it does not make a new still. A theme keeps it as four values beside the plugin's
  settings, `<instance>.anchor`, `.offset-x`, `.offset-y` and `.size`: one of nine points of the display,
  the offsets in percent of the display's width and height from that point to the same point of the
  box (-100 to 100), and the box's height in percent of the display's height (2 to 200). As with a
  component's panel, at least a quarter of the box stays on the display each way; unlike one, a box
  taller or wider than the display is not centred on it, so a character taller than the screen can
  run off its bottom edge. **Reset** in the part's panel takes all four away, and the engine places
  it again.
- Name the sign-in screen's parts after what the person sees, and keep their own settings (a voice,
  say) among the plugin's settings.

## Layers

```xml
<layers>
  <layer id="people" label="People"><tr lang="zh-Hans" label="人物"/></layer>
  <layer id="stalls" label="Stalls"><tr lang="zh-Hans" label="摊位"/></layer>
</layers>
```

What the engine's picture of the lock screen is made of over its lowest part: one to eight layers, from
the bottom up. Up to four cost the least: more take a second texture with each frame, as large as the
display. The theme page lists them among the theme's components, and the person drags a component
under, between or over them. Where a component lies under a layer, the logon screen shows it only where
neither that layer nor one over it covers it; the engine says with each frame how far they do
([engine.md](engine.md#layers)). The lowest part, which no component can go under, is not listed.

- `id` is 1 to 16 of `a`–`z`, `0`–`9` and `-`, starting with a letter. Themes keep it, so it stays the
  same in every version. `label` is what the theme page calls the layer; `<tr lang label/>` gives it in
  another language, as in `<settings>`.
- Among themselves the layers keep the order `plugin.xml` lists them in.
- Until the person puts a component among them, the layers stand over all the components of a theme, the
  ones it was installed with and the ones added since. A component added later starts over the layers.
- `behind="yes"`, on the lowest layers only, has a layer start under the components instead. Give it to what
  a clock is expected to hang in front of: with the sky as the lowest part and the room as a layer over it,
  the components start before the room, and the person can still drag one out behind it.
- `replaces` names a toggle an earlier version had for its characters to be drawn over the components
  (`Status::front`), which this version no longer lists. In a theme where that toggle was turned off, the
  layers start under all the components instead, so that the theme looks as it did.
- A version that lists a layer more than the one before puts it directly over the layer before it in
  themes whose components have been moved among the layers.

New in AnimeLogon 1.3; earlier versions refuse a plugin that has `<layers>`.

### `<migrate>`

```xml
<migrate>
  <key from="volume" to="voice-volume"/>
</migrate>
```

`<key from to/>` says that the setting `to` of this version was called `from` before. A theme's
value under `from` counts for `to`, unless it has a value under `to` too, so an update keeps what the
person chose. `to` must be a setting of this version.

## The theme it comes with

A plugin may say how its theme looks when it is first installed -- which components, where, in
which font -- by carrying the files a theme package would, under `theme/`:

```text
theme/theme.xml                       a theme package's theme.xml
theme/components/clock.alcomp         each component file it names
theme/components/date.xml
```

- `theme/theme.xml` is written as a theme package's
  ([theme-package.md](../../animelogon-components/reference/theme-package.md)), with
  `<wallpaper ref="none" .../>`: the plugin takes the wallpaper's place. It names no music file. Its
  name is not used; the theme takes the plugin's name.
- Each component file it names is under `theme/`, as `theme/components/<name>.xml` or
  `theme/components/<name>.alcomp`; nothing else is under `theme/`. They are listed in `<files>`
  like every other file. An `.alcomp` is packed by `alc pack`, which writes the `manifest.json` the
  import requires, as in any theme package.
- A font value (`<set key="font" value="..."/>`) that is the SHA-256 of a `.ttf`, `.otf` or `.ttc`
  file the plugin lists names that file, so a plugin can give its components a face it already
  carries for its engine. On install, AnimeLogon keeps that font in its library, where it stays as
  any imported font does.
- If the theme does not read, the plugin is still installed, with the theme it would have had
  without one (the clock), and the settings app's log says why. `alc check` stages the theme as
  installing the plugin does, and refuses the plugin with the reason.

## Components it brings to the library

A plugin may bring components of its own to the component library, where the person adds them to
any theme as they would a component they imported. They are not placed anywhere: the theme the
plugin comes with is as `theme/` says, without them.

```text
components/topbar.alcomp              each component it brings
```

- Each is `components/<name>.alcomp` at the top of the archive, packed by `alc pack` (which writes
  the `manifest.json` the import requires); `<name>` follows a theme package's component names. At
  most 32, and nothing else under `components/`. They are listed in `<files>` like every other file.
- A `<font>` setting whose `default` is the SHA-256 of a `.ttf`, `.otf` or `.ttc` file the plugin
  lists names that file: AnimeLogon keeps that font in its library, where it stays as any imported
  font does, and the component draws in it until the person chooses another. A default naming a
  font the plugin does not carry is used if the library has that font, and the default font
  otherwise.
- They are installed with the plugin, and again with every update: an update replaces the copy an
  earlier version installed, so a theme that uses one goes on using it, with its place and values
  (values the new version no longer takes are dropped, and what it kept in its store starts again).
  One a newer version no longer carries stays in the library.
- Uninstalling the plugin takes those that no theme uses out of the library. One a theme uses stays,
  and that theme goes on showing it; delete it from the component library once no theme needs it.
- Their capabilities are not asked about apart from the plugin's warning, which covers everything
  the plugin installs.
- If they do not stage, the plugin is still installed, without them, and the settings app's log
  says why. `alc check` stages them as installing the plugin does, and refuses the plugin with the
  reason.
- New after AnimeLogon 1.1.0, which installs such a plugin without them.

## Installing, updating and removing

- **Install:** **Settings › Plug-ins › Install a plug-in**, or open the `.alplugin` file
  (double-click). The settings app checks the archive, shows the warning, then asks for an
  administrator. The plugin is installed once per `id`.
- **The theme:** the first install makes a theme for the plugin: the one it comes with
  ([above](#the-theme-it-comes-with)), or else one with the clock. That theme is the
  plugin's only one: it cannot be copied or exported, its wallpaper cannot be changed, and no other
  theme can use the plugin. Its settings, components and name can be changed. Deleting the theme
  uninstalls the plugin.
- **Update:** install a newer version of the same `id`, from its file or with **Update from file…**
  in the plugin's menu. The warning comes again. The theme, its components, its values and its place
  in the rotation stay as they are; the components the plugin brings to the library are installed
  again ([above](#components-it-brings-to-the-library)). The same version is left as it is,
  without a prompt; an older one is refused.
- **Turn off:** the switch beside the plugin in **Settings › Plug-ins** keeps its program from
  running anywhere: on the lock screen, before it and in the preview. Its theme then shows the
  still picture with its components, and wakes as any theme does.
- **Its state:** the list shows the version, author, size, when it was installed, its theme, and
  how its program last ended on the lock screen. **View log** opens what the engine wrote to its
  log. A program that failed three times in a row is no longer started; **Try again**, there and on
  its theme's page, has the next lock screen start it.
- **Uninstall:** **Uninstall…** in its menu, which deletes its theme with it, and the components it
  brought to the library that no other theme uses.

On disk an installed plugin is `wallpapers\<id>\` in AnimeLogon's library (`%ProgramData%\AnimeLogon`,
or `<drive>:\AnimeLogon\Library`): `plugin.xml`, `still.bmp`, `wallpaper.ini` (with the SHA-256 of
`plugin.xml` recorded at install) and the plugin's files. Only administrators can change it.
