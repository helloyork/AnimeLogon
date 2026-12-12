---
name: animelogon-components
description: Write, fix and package AnimeLogon lock-screen components -- format 2 component.alc folders (HTML-like markup styled with a subset of CSS, with expressions, images, motion, buttons, data and scripts) and AnimeLogon 1.0's format 1 XML files -- that place clocks, dates, battery, now playing, countdowns, audio spectra, weather, tasks, images and shapes over a theme's wallpaper, and the theme packages (.altheme) that carry them. Use when asked to create or change an AnimeLogon component or widget, turn a design or screenshot into one, find out why AnimeLogon refuses a component or theme, or build an .alcomp or .altheme to share.
license: MIT. See LICENSE in this folder.
---

# AnimeLogon components

A component is what a theme draws over its wallpaper on the lock screen: a clock, the date, the
battery, what is playing, tasks, the weather. Write new components in **format 2**: a folder whose
`component.alc` declares the component's settings and data and holds its markup, written in an
HTML-like syntax and styled with a subset of CSS. AnimeLogon parses and draws it itself: a component
is not a web page, and has no browser engine, DOM or JavaScript. Expressions in braces read live
data (`{Time.text}`, `{Battery.percent}`, `{Media.title}`) and settings (`{Settings.ink}`); `{#if}`
and `{#each}` blocks, images, SVG, charts, transitions and keyframe animations, buttons, sliders,
network sources and Lua scripts are all part of the format. The folder may also hold `assets/`
(images, Lottie animations, sounds), `lib/` (Lua modules) and other `.alc` files; it is shared
packed as an `.alcomp`.

AnimeLogon reads a component with a strict reader. What a component can do is what it declares, and
anything the format does not allow is an error on its line. What an expression gives is only known on
the lock screen, and a value that cannot be used there is left out without a word: `parser check`
warns of those it can see coming. Fix its warnings as you would errors.

**Format 1** (`component.xml`, root `<component format="1">`) is AnimeLogon 1.0's static format:
panels of text, bars and spectra bound to settings, with nothing computed. AnimeLogon 1.1 and later
still import and show it. Write one only when the component must also work in AnimeLogon 1.0, or
when asked to change one: see [reference/component-format.md](reference/component-format.md).

Read these as you need them:

- [reference/format-2.md](reference/format-2.md): format 2 in full -- the file, markup and styles,
  graphics, expressions, motion, interaction, settings, data, scripts, the network, permissions,
  translation, packaging and the tools, with worked examples. Read its Quick start before writing a
  component from scratch.
- [reference/css.md](reference/css.md): every CSS property format 2 takes, whether it is inherited
  and eases, and what is refused. Generated from AnimeLogon's style module.
- [reference/theme-package.md](reference/theme-package.md): `theme.xml`, `.altheme` packages and web
  wallpapers.
- [reference/component-format.md](reference/component-format.md) and
  [reference/attributes.md](reference/attributes.md): format 1.
- [examples/](examples/): complete components that AnimeLogon accepts.

## Workflow

1. **Pin down the brief.** What it shows, where on the display, how large, and what the person
   should be able to change (colour, font, parts on or off). Ask only what you cannot decide from the
   request; a clock in the top-left corner needs no questions.
2. **Start from something close:** the nearest example below, a built-in component's source
   (`parser builtin` lists them, `parser builtin clock --lang en` prints one with its words in English
   alone), or a template (`alc new my-clock --template adjustable-clock`; `alc templates` lists them).
3. **Write `component.alc`**: `<meta>` first, then `<settings>` and any other declarations, then the
   panels and `<style>`. Check each element, attribute and property in `format-2.md` and `css.md`.
4. **Check it** (`parser check my-clock`, or `alc check`) and fix every error and every warning. Each
   names the file and the line, and a warning says what to write instead.
5. **Look at it**: `parser shot my-clock out.png` (or `alc shot -o out.png`) runs the component for a
   few seconds, scripts and all, and saves what it shows. Look at the picture before you deliver.
6. **Deliver it**: pack it (`parser pack my-clock my-clock.alcomp`, or `alc pack`) and say how to add
   it (end of this file), or put it in a theme package (`reference/theme-package.md`).

| Example (`examples/`) | Shows |
|---|---|
| `format2-minimal` | Words of the person's own in a colour they pick: the smallest start. |
| `format2-clock` | The time with optional seconds and AM/PM, and the date. |
| `format2-adjustable-clock` | The same with nearly everything to adjust, through the ready-made text styles, text effects, shadow and backdrop (`extend`). |
| `format2-picture-ring` | A picture the person chooses (`<picture>`) with a ring spectrum around it. |
| `format2-dial` | An analogue dial: marks and hands placed absolutely and turned. |
| `format2-battery-ring` | An SVG ring filled with the charge. |
| `format2-media` | What is playing, with play, pause and seeking. |
| `format2-cover` | The cover of what plays cut to a circle, and the account picture of who locked the PC. |
| `format2-greeting` | A picture chosen by the time of day, and words the person writes. |
| `format2-reflection` | A spectrum standing on glass, with a reflection the person can change. |
| `format2-animated` | One part of a Lottie animation while music plays, another while it is paused. |
| `format2-system` | How busy the machine is, with a chart of the last minute, its network and Caps Lock. |
| `format2-pages` | Pages turned with a button. |
| `format2-volume` | The volume and brightness set with sliders. |
| `format2-details` | More shown while a key is held; taking a key is rarely right (Keys in the reference). |
| `format2-wallpaper` | The theme's music muted or quieter while the screen is up. |
| `format2-chime` | A chime on the hour and a click when pressed. |
| `format2-todo` | Tasks the person writes on the Component data page (`<feed>`). |
| `format2-todo-backend` | The same tasks ticked on the lock screen through a background script. |
| `format2-pushed-todo` | Tasks a program on the PC sends through a namespace, with its PowerShell script. |
| `format2-weather-sources` | The weather for each placement's place with a `<fetch>` in `<var>`, no script. |
| `format2-headlines` | A feed's headlines with `<fetch>` and a handler that keeps them in `<var>`. |
| `format2-weather` | The weather from a background script, with an optional token. |
| `format2-flip` | Cards flipped by an interface script that remembers the card and takes a key. |
| `*.xml`, `theme/` | Format 1 components, and a theme package folder. |

## Skeleton

```svelte
<meta format="2" name="Corner clock" author="Your name" category="time"/>

<settings>
  <toggle id="seconds" label="Show seconds" default="false"/>
  <color id="ink" label="Colour" default="#FFFFFF"/>
</settings>

<div anchor="bottom-left" size="9" style:color={Settings.ink}>
  <p class="row">
    <span class="time">{Time.text}</span>
    {#if Settings.seconds}
      <span class="seconds">{string.format("%02d", Time.second)}</span>
    {/if}
  </p>
  <p class="date">{Time.date}</p>
</div>

<style>
  .row { display: flex; align-items: baseline; }
  .time { font-weight: 600; font-variant-numeric: tabular-nums; }
  .seconds { margin-left: 0.15rem; font-size: 0.4em; opacity: 0.7; }
  .date { margin-top: 0.15rem; font-size: 0.32em; }
</style>
```

Each `<div>` at the top of the markup is a panel. `anchor` places it on the display and `size` is its
font size in percent of the display's height; `rem` is the panel's font size and `em` the element's,
so everything scales with the display and with the size the person gives it. The person can move and
resize every panel on the theme page, whatever the component offers.

## Rules to know first

The full rules are in `format-2.md`; most refusals come from these.

- `<meta format="2" name="…">` comes first; the declarations follow in any order, then the panels
  and `<style>`.
- Declare what it uses. Network addresses, keys it takes, the system volume and brightness, media
  control and private data each need an entry in `<permissions>`, with a description the person
  reads before installing it. Never put a token in the file.
- Unknown elements, attributes and CSS properties are errors. `css.md` lists the properties taken.
- The names AnimeLogon provides (`Time`, `Battery`, `Media`, `Settings`, `Feed`, `Pointer` and the
  rest in format-2.md's Names) are reserved.
- Data the person keeps, such as tasks or notes, belongs in `<feed>`, not in settings. A picture the
  person chooses for a placement is a `<picture>` setting.
- Reach for `<fetch>` before a background script, and for a button's built-in method before an
  interface script. A `<fetch>`'s id is not a name: write it in `<var>` to read the result by its
  id, or give it `handler={fn}` to keep what it needs in `<var>` or the Store.
- When revising a component people already use, keep its setting ids and add new panels after the
  existing ones: what the person and themes set is kept by setting id, and where they put each panel
  by the panels' order (Revising a published component in the reference).

## What goes wrong without an error

`parser check` warns of each of these; the first three lose a whole `style="..."`, its other
declarations too.

- **A number without its unit.** `style="font-size: {Settings.size}"` is no length: write
  `{Settings.size}em`, `rem` or `%` after it, `deg` for an angle, `s` for a time.
- **A missing value in `style="..."`.** Much of the data is `nil` at times: `Battery` on a desktop,
  `Media` while nothing plays, a `<picture>` until one is chosen. Fall back
  (`{Battery.percent or 0}%`), or write the declaration apart, where `nil` leaves out only itself:
  `style:width={Battery.percent .. "%"}`. `x and 0.5` is `false` while `x` is: write `x and 0.5 or 1`.
- **A font's name without quotes.** An imported font file is named by a hash, which may begin with a
  digit: `style:font-family={Settings.font ~= "" and ('"' .. Settings.font .. '"') or nil}`.
- **A field there is not.** `{Time.txt}` draws nothing. Runtime data in the reference lists the fields.
- **A `<number>` without `min`, `max` and `step`.** Its slider goes from 0 to 100 in steps of 1.

Expressions are Lua's: `~=` for not equal, `and`, `or`, `not`, `..` to join words, and
`condition and a or b` to choose.

## Design

- **Sizes:** a large clock is a panel `size` of 8–14, a corner widget 2–4.
- **Give the person settings** for what they will want to change: colour and font at least, switches
  for optional parts. Labels show in the AnimeLogon app as written; give them translations
  (Translation in the reference) or write them in your audience's language.
- **Use the ready-made groups** rather than settings and CSS of your own for the same thing: in
  `<properties>`, a `<textstyle id="title" label="Title"/>` for each text (its font, weight, size,
  colour and the rest; `show="true"` gives it a switch), `<texteffects/>` (an outline, a glow and a
  gradient), `<backdrop/>` (a glow, or a plate of acrylic, glass, a colour, a gradient or a picture,
  with an edge and a shadow), `<shadow/>`, `<glow/>` (light round the panel, or round one element or
  `<spectrum>`) and `<reflection/>`, and beside it `<animation/>` (how the panel comes in) and `<blend/>` (how it is blended with the wallpaper). Name them where they apply,
  or they do nothing: `extend="animation blend texteffects shadow backdrop"` on the panel,
  `extend="title"` on the text.
- **Dates:** show `Time.date` and write `<datetime/>` in `<settings>` (no `extend` names it): the
  person can then choose the date's format and the component's language. For a fixed format write
  `Time.format("MM.dd")` or `Time.format("EEEE", "en")` rather than putting it together.
- **Versions:** AnimeLogon 1.2 and earlier refuse a component with a `<textstyle>`, `<blend/>`,
  `<glow/>`, `<datetime/>`, `Time.format()`, a backdrop's `fill` and other newer attributes, or more than 256
  settings (The version they need, in the reference's Settings):
  for those versions write the texts' settings and CSS yourself, and `<backdrop/>` bare.
- **Stay readable on any wallpaper:** a soft shadow (`<shadow opacity="0.35"/>`, or
  `filter: drop-shadow(…)`), and a backdrop the person can turn on.
- **Hide what has no data:** wrap a part in `{#if Media.title}` … `{/if}` rather than showing empty
  words.
- **Fonts** must be installed for all users, or imported into AnimeLogon, to appear on the lock
  screen. Icons come from `Segoe Fluent Icons` (Windows 10 falls back to Segoe MDL2 Assets).

## Checking and previewing

With alc (`irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex`) and AnimeLogon 1.1 or
later on the computer, run in the component's folder:

```powershell
alc check --json             # the installed AnimeLogon's verdict: each diagnostic's severity, file and line
alc shot -o out.png          # runs the component, scripts and all, for 3 seconds and saves what it shows
alc pack                     # .alc\build\<folder>.alcomp or .altheme, checked first
alc builtin media --lang en  # a built-in component's component.alc to start from, its words in English alone
alc new my-clock --template adjustable-clock   # a new component from a template (alc templates lists them)
```

Without alc, run the parser itself. AnimeLogon 1.1 and later install it as `parser.exe` in the
install folder (`& "C:\Program Files\AnimeLogon\parser.exe" check my-clock`; also
`parser shot my-clock out.png`, `parser pack my-clock my-clock.alcomp`, `parser check theme-folder`,
`parser pack theme-folder out.altheme`, `parser builtin media --lang en`). A build of AnimeLogon
(`cmake --preset x64`, then `cmake --build --preset x64-release --target parser alc skin_preview`;
the programs are in `build\x64\bin\Release\`) has a parser of its own: set `ALC_PARSER` to that
folder's `parser.exe` for alc to use it. The build also has `skin_preview`, which draws a component
over any picture without running its scripts:

```powershell
skin_preview wallpaper.jpg out.png --skin my-clock\component.alc --data sample size=12
```

`--data sample` fills battery and media with sample values (`paused`, `charging`, `mains`, `idle`
show other states); `--time 21:41`, `--date 2027-01-01`, `--hours 12` and `--locale ja-JP` set the
clock; `setting=value` sets settings; `--picture photo=me.jpg` gives a `<picture>` setting an image
file, as if the person had chosen it.

A component with a background script, `<fetch>` sources, an interface script, Feed modules, a
namespace or network addresses is developed with `alc dev` (or `parser dev`): it runs the scripts
and the sources in AnimeLogon's own sandboxes on the desktop, draws the component as the lock screen
does, loads it again on every save, and has a panel for the store, the Feed modules, the namespace,
every call, request and source, and the start-up screen. While it runs, another terminal gives it
the session's commands: `alc dev feed`, `alc dev secret`, `alc dev call`, `alc dev listen`,
`alc dev reload`, `alc dev shot` and `alc dev quit`; run in a terminal of its own, it also takes
them there typed without `alc dev`. Run in the background, as an agent runs it, it takes no commands
on its own terminal: use the other terminal's, and end it with `alc dev quit`. See Developing and
debugging in
[reference/format-2.md](reference/format-2.md).

AnimeLogon itself checks the component when it is added and shows the reader's message, with its
line, when it refuses it. To try components without touching the person's themes, open a sandbox:
`"C:\Program Files\AnimeLogon\animelogon.exe" --sandbox D:\component-test`. That window works on
separate data in the folder, adds components without administrator approval, and shows them in its
previews; the real lock screen does not use it.

## Adding it to AnimeLogon

In the AnimeLogon app, select **Import…** on the **Components** page, or **Import…** in the theme
library and then **Component**, and choose the `.alcomp`, the folder's `component.alc` or a format 1
`.xml`. To add it to a theme at the same time, open the theme with **Customize**, select **Add
component** and **Import component file…**. Windows asks for administrator approval once: components
are kept where only administrators can write, because the lock screen shows them before anyone signs
in. A component that declares permissions shows them for the person to confirm first. A theme holds
up to 64 components. To share a theme with its components, select **Edit › Export theme package…** in
its menu, or build an `.altheme` as `reference/theme-package.md` describes.
