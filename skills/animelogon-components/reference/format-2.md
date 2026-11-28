# Format 2: component.alc

A format 2 component is a folder:

```text
my-component/
  component.alc     the component: settings, markup, expressions
  assets/           its images: .png .jpg .jpeg .webp .bmp .gif .svg
  lib/              Lua modules its scripts require (scripts are not run yet)
```

Pack it into an `.alcomponent` (a zip of stored entries) with
`component_check --pack-component my-component my-component.alcomponent`, or import the folder
itself: in the AnimeLogon app, import a component and pick its `component.alc`. AnimeLogon reads
everything when it is imported. Images are decoded then, as the signed-in user, into plain bitmaps;
the lock screen never decodes a file.

Format 1 (`component.xml`, [component-format.md](component-format.md)) keeps working. Use format 2
when a component needs a value computed from data, a list, a choice between layouts, an image or a
shape.

## The file

```svelte
<meta format="2" name="Corner clock" author="you"/>

<settings>
  <toggle id="seconds" label="Show seconds" default="false"/>
  <color id="ink" label="Colour" default="#FFFFFF"/>
</settings>

<panel anchor="bottom-left" size="9">
  <shadow blur="0.1" opacity="0.35"/>
  <line>
    <text weight="semibold" figures="tabular" color={settings.ink}>{time.text}</text>
    {#if settings.seconds}
      <text size="0.4" opacity="0.7" space="0.15">{string.format("%02d", time.second)}</text>
    {/if}
    <text size="0.32" hang space="0.2">{time.ampm}</text>
  </line>
  <line gap="0.15"><text size="0.32">{time.date}</text></line>
</panel>
```

`<meta format="2" name="..."/>` comes first. Then, in any order, the sections below, then the
markup. Comments are `<!-- ... -->`. The file is UTF-8, at most 512 KB.

| Section | What it is |
|---|---|
| `<settings>` | What each placement of the component can adjust in the theme editor. |
| `<feed>` | Data the person keeps for the component on the Feed page (read and checked; not used yet). |
| `<network>` | Addresses its backend may reach (read and checked; not used yet). |
| `<public label="..."/>` | It shows data on the start-up screen (read; not used yet). |
| `<channel .../>`, `<sources>`, `<keys .../>` | Push channels, declared sources, keys (read; not used yet). |
| `<script lang="lua">`, `<script lang="lua" context="service">` | Its frontend and backend scripts (kept; not run yet). |

## Settings

| Element | Value in expressions | Attributes |
|---|---|---|
| `<number>` | a number | `min`, `max`, `step` |
| `<toggle>` | `true` or `false` | |
| `<choice>` | the chosen `<option value>` | `<option value="..." label="..."/>` children |
| `<color>` | `"#RRGGBB"` or `"#RRGGBBAA"` | |
| `<text>` | a string, at most `max` characters (1 to 128) | `max` |
| `<font>` | a font family name, `""` for the default | |
| `<place>` | a table `{lat, lon, id}` | `default` is required: `"31.23,121.47"` |

Every setting has `id` (a lowercase letter, then lowercase letters, digits and `_`, at most 32),
`label`, an optional `detail`, and a `default` the setting can take. Expressions read it as
`settings.<id>`.

## Markup

Panels sit at the top. A panel holds lines, shadows, a backdrop, and inline elements; inline
elements written straight in a panel, one after another, share one line. A line holds inline
elements. Words go only inside `<text>`.

| Element | Holds | Attributes |
|---|---|---|
| `<panel>` | lines, inline elements, `<shadow>`, `<backdrop>` | as format 1's panel: `anchor`, `size`, `margin`, `offset-x`, `offset-y`, `align`, `opacity`, `enter`, `enter-delay`, `enter-duration` |
| `<line>` | inline elements | `gap` |
| `<text>` | words and `{expressions}` | as format 1's text, and `strike` |
| `<bar>` | | `value`, a number from 0 to 1 (required); as format 1's bar otherwise |
| `<spectrum>` | | as format 1's spectrum |
| `<image>` | | `src` (required), `size`, `width`, `radius`, `opacity`, `space` |
| `<shape>` | | `kind`, `width`, `height`, `color`, `opacity`, `stroke`, `stroke-width`, `stroke-opacity`, `radius`, `start`, `sweep`, `thickness`, `space` |
| `<shadow/>`, `<backdrop/>` | | as format 1's |
| `<button>` | inline elements | drawn as its contents for now; pressing comes later |

Format 1's attributes keep their values, defaults and ranges ([attributes.md](attributes.md)), but
format 2 has no `label`, `when`, `show` or `until`, and `<text>` has no `value`: the words are its
contents, and blocks decide what is shown.

**Images.** `src` names a file under `assets/`: `assets/sun.svg`, `assets/icons/rain.png`. Names are
letters, digits, `.`, `_` and `-`, joined by `/`. `size` is its height in em (1 by default); it is
as wide as its proportions make it, unless `width` says otherwise, and is fitted inside that box.
`radius` rounds its corners (em). An SVG is drawn at 512 pixels on its longer side; any image is
kept at 2048 at most.

**Shapes.** `kind` is `rect` (the default), `ellipse`, `ring`, `arc` or `line`, drawn in a box
`width` em wide and `height` em tall. `color` and `opacity` fill it; `stroke`, `stroke-width` (em)
and `stroke-opacity` outline a rectangle or an ellipse. A `ring` or an `arc` runs from `start`
degrees (0 at the top, clockwise) through `sweep` (360 is all the way round), `thickness` em wide;
a ring also draws its whole track in `stroke` at `stroke-opacity`. A `line` is a bar `height` em
thick.

Images, shapes and bars sit on the line centred on its words.

**Values.** Write an attribute as `name="text"`, `name="text {expression} text"`, `name={expression}`,
or bare (`hang` is `hang="true"`). A value an attribute cannot take, or `nil`, leaves it at its
default.

## Blocks

```svelte
{#if battery.percent and battery.percent < 20}
  <text color="#FF6060">{battery.percent}%</text>
{:else if battery.percent}
  <text>{battery.percent}%</text>
{:else}
  <text opacity="0.6">no battery</text>
{/if}

{#each {"Write", "Meet", "Shop"} as task, i}
  <line><text strike={i == 1}>{i}. {task}</text></line>
{:else}
  <line><text>Nothing to do</text></line>
{/each}

{@const ring = (battery.level or 0) * 360}
<shape kind="ring" sweep={ring}/>
```

`{#each list as item, index}` repeats its body for each item of a list (positions from 1); its
`{:else}` shows when the list is empty or missing. `{@const name = expression}` names a value for
what follows it in the same block. Blocks may hold panels, lines, inline elements, or words in a
`<text>`.

## Expressions

The expression part of Lua 5.4: numbers, strings, `true`, `false`, `nil`, `a.b`, `a[1]`,
`{1, 2, x = 3}`, `+ - * / // % ^`, `..`, `== ~= < <= > >=`, `and`, `or`, `not`, `#`. Functions:
`math.floor`, `math.ceil`, `math.abs`, `math.min`, `math.max`, `math.sqrt`, `math.sin`, `math.cos`,
`math.atan`, `math.pi`, `math.huge`, `round`, `clamp(x, lo, hi)`, `lerp(a, b, t)`, `upper`,
`lower`, `sub(s, i, j)`, `len`, `string.format` (`%d %i %x %X %f %F %e %E %g %G %s %%`), `tostring`,
`tonumber`.

A missing value is `nil`, and `nil` in arithmetic or concatenation gives `nil`, which draws
nothing: `{w.temp .. "°"}` shows nothing until there is a temperature. Fall back with `or`:
`{battery.percent or "--"}%`. AnimeLogon evaluates expressions itself, with a bound on the work one
evaluation may do.

## Data

| Name | Fields |
|---|---|
| `time` | `hour`, `minute`, `second`, `year`, `month`, `day`, `weekday` (1 Monday to 7 Sunday); `text`, `ampm`, `date`, `long`, `dayname`, `monthname`: words in the clock's style and language, as format 1's `{time}`, `{ampm}`, `{date}`, `{date.long}`, `{weekday}` and `{month}` |
| `battery` | `percent` (0 to 100), `level` (0 to 1), `seconds_left`, `saver`; `state`: `none`, `charging`, `discharging`, `plugged`; `remaining`, `remaining_long`, `status`, `glyph` as words |
| `power` | `source`: `none`, `battery`, `mains`; `status` as words |
| `media` | `state`: `none`, `playing`, `paused`; `title`, `artist`, `album`, `app`; `position` and `duration` in seconds, `progress` (0 to 1); `position_text`, `duration_text`, `glyph`, `status` as words |
| `session` | `state`: `locked` while somebody signed in has locked the computer, `startup` on the screen nobody is signed in to; `user` while locked |
| `settings` | this placement's settings |
| `store`, `system`, `service` | empty for now; `service.ready` is `false`. `store` will be the component's own data, one copy for the whole computer, the same on every person's lock screen and on the start-up screen |

Anything without a value is `nil`, words that would be empty included. A component is evaluated
again when what it reads changes: each minute, each second if it reads `time.second`, while music
plays if it reads where playback is, and when the battery or the music changes.

## Checking and looking

- `component_check component.alc` (or the folder's `.alcomponent`) reads it as the importer does,
  decodes every asset, and says what it reads.
- `skin_preview picture.png out.png --skin component.alc [--startup] [--data sample]
  [--time 21:05:30] [setting=value ...]` draws it over a picture, as on a lock screen or, with
  `--startup`, on the start-up screen.
