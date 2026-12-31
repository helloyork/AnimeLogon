<!-- The English text of AnimeLogon's documentation on components, in one file. Change the two together. -->

# Format 2: component.alc

Components are what sits over a theme's wallpaper: a clock, the date, the battery, the music playing, tasks, the weather. This reference describes the component format (format 2) and how to write, debug and publish components.

AnimeLogon's built-in components use nothing but the public format this reference describes, and make good starting points: `parser builtin` lists them all, and `parser builtin clock` prints the clock's `component.alc` (`--lang en` with its words in English alone). Their source files are in the `common/components/` folder of the AnimeLogon repository.

> Components in AnimeLogon 1.0's format (`component.xml`) can still be imported and used. Write new components in format 2, as described here.

<a id="index-folder"></a>

### A component's files

A component is a folder:

```text
my-component/
  component.alc    the component: settings, data declarations, scripts and markup
  assets/          images, Lottie animations and sounds
  lib/             Lua modules the scripts load with require
  *.alc            other .alc files component.alc imports
```

- `assets/` holds images (`.png`, `.jpg`, `.jpeg`, `.webp`, `.bmp`, `.gif`, `.svg`), Lottie animations (`.json`) and sounds (`.wav`, `.mp3`, `.m4a`, `.aac`, `.flac`, `.wma`).
- Import the folder itself (pick its `component.alc`), or pack it into an `.alcomp` file to share.
- AnimeLogon reads everything when the component is imported: images are decoded into bitmaps and sounds into audio samples. The lock screen itself never decodes a file.

<a id="index-rules"></a>

### The format's rules

The lock screen is a sensitive and important part of the system. Everything done on it must be true to its intent, and the intent must be the person's, not the program's. The component format is designed so that a component states its intent plainly, and that is why it has the limits it has. Four rules follow:

1. **What a component can do is what it declares.** A capability that is not declared does not exist.
2. **A literal is only a value.** A piece of text is never used as the name of a function, an action or a variable.
3. **The names AnimeLogon provides are reserved.** The list of reserved names is fixed by the version in `<meta format>`; every other name is the author's.
4. **Anything not allowed is an error on its line.** Nothing is silently ignored.

<a id="index-parts"></a>

### What component.alc holds

`component.alc` starts with `<meta>`, followed by the declarations below in any order, and then the markup.

| Element | What it does | See |
|---|---|---|
| `<meta>` | The format version, name, author, category and more; always first | [The file](#file) |
| `<settings>` | What each placement can adjust in the theme editor | [Settings](#settings) |
| `<feed>` | Data the person fills in on the Component data page | [Data](#data) |
| `<store>` | Data the component keeps for itself | [Data](#data) |
| `<var>` | Variables of each placement | [Data](#data) |
| `<permissions>` | Network addresses, keys, system volume and brightness, media control and private data | [Permissions and the install confirmation](#permissions) |
| `<fetch>` | Data fetched from the network on a schedule, without a script | [Network and fetching](#network) |
| `<namespace>` | Actions other programs may call and events sent to them | [Talking to other programs](#namespace) |
| `<signal>` | Notices the background script sends the interface script | [The interface script](#frontend) |
| `<script lang="lua" context="service">` | The background script | [The background script](#backend) |
| `<script lang="lua">` | The interface script | [The interface script](#frontend) |
| `<import file="…"/>` | Another `.alc` file, read in its place | [The file](#file-import) |
| Panels (`<div>`s) and `<style>` | The markup and its styles: what the component shows on the lock screen | [Markup and styles](#markup) |

Most components need only `<meta>`, `<settings>` and markup. Add `<feed>` when the person should fill in data, and scripts with the declarations they need when the component changes data on the lock screen, reaches the network or works with other programs.

<a id="index-what-you-need"></a>

### What you need

- **AnimeLogon.** Its app can import and preview components in a sandbox without touching the themes in use; see [Developing and debugging](#tools-sandbox).
- **A text editor.** `component.alc` is a UTF-8 text file.
- **The development tools (optional).** `parser`, installed with AnimeLogon from 1.1 on, checks and packs components, and with `parser dev` runs a component with scripts on the desktop; alc works through it. Building AnimeLogon from source also builds `skin_preview` (drawing a component over a picture). See [Developing and debugging](#tools).

<a id="index-start"></a>

### Where to start

- [Quick start](#quick-start): write a first clock component and try it in AnimeLogon.
- [Examples](#examples): from a simple clock to a complete component that talks to Home Assistant.
- [Markup and styles](#markup): panels written in ALC (HTML/CSS-like syntax), and where a component sits on the screen.
- [CSS reference](css.md): the CSS properties, values and selectors a component may use.
- [Data](#data): what settings, the Component data page, the store and variables are each for.

## Contents

- [Quick start](#quick-start)
- [The file](#file)
- [Markup and styles](#markup)
- [Images, graphics and charts](#graphics)
- [Expressions and blocks](#expressions)
- [Motion](#motion)
- [Buttons, sliders and keys](#interaction)
- [Settings](#settings)
- [Data](#data)
- [Runtime data](#runtime-data)
- [The interface script](#frontend)
- [The background script](#backend)
- [Network and fetching](#network)
- [Talking to other programs](#namespace)
- [Permissions and the install confirmation](#permissions)
- [Translation](#translation)
- [Publishing and theme packages](#packaging)
- [Developing and debugging](#tools)
- [Examples](#examples)
- [CSS reference](css.md)

<a id="quick-start"></a>

## Quick start

This page writes a clock for the bottom-left corner of the screen from scratch: it shows the time and the date, and the person can choose its color and whether it shows seconds.

<a id="quick-start-write"></a>

### Write component.alc

Make a folder `corner-clock`, and in it a UTF-8 text file `component.alc`:

`corner-clock/component.alc`:

```svelte
<meta format="2" name="Corner clock" author="Your name" category="time"/>

<settings>
  <toggle id="seconds" label="Show seconds" default="false"/>
  <color id="ink" label="Color" default="#FFFFFF"/>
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

Part by part:

- `<meta>` must come first. `format="2"` is the format version, `name` is what the component library calls the component, and `category="time"` lists it under Time and date.
- `<settings>` declares two settings: a switch and a color. They appear on the component's page in the theme editor, and the markup reads them as `Settings.seconds` and `Settings.ink`.
- The `<div>` at the top is a panel. `anchor="bottom-left"` puts it in the bottom-left corner of the screen, and `size="9"` makes its font size 9% of the screen's height. `style:color={Settings.ink}` makes the colour setting the words' colour, which everything in the panel inherits.
- `<p>` is a paragraph and `<span>` words in it styled on their own. Expressions are in `{…}`: `Time.text` is the time as AnimeLogon's clock settings format it, and `Time.date` the date.
- `{#if Settings.seconds}` … `{/if}` shows the seconds only while the switch is on.
- `<style>` is the sheet, written as a web page's CSS. `rem` is the panel's font size and `em` the element's own, so the component scales with the screen and with the size the person gives it.

<a id="quick-start-sandbox"></a>

### Try it in a sandbox

A sandbox is an AnimeLogon window that works on separate data: importing there needs no administrator approval and changes neither the themes in use nor the lock screen.

1. Open PowerShell and run:

   ```powershell
   & "$env:ProgramFiles\AnimeLogon\animelogon.exe" --sandbox D:\component-test
   ```

   Where AnimeLogon 1.2.1 or earlier is installed on another drive, use the path it is installed in.
2. In Components, select Import… and choose `component.alc` in the `corner-clock` folder.
3. In Themes, select Customize on a theme, then Add component under Components, and add Corner clock.
4. The preview shows the component. Select it to change Show seconds and Color on the right, or drag the panel to move and resize it.

AnimeLogon checks the whole file when it is imported. When the file has an error, the import says what is wrong and on which line.

<a id="quick-start-check"></a>

### Check and preview

With [alc](#tools-alc), you can check and preview the component without the app:

```powershell
cd corner-clock
alc check
alc shot -o out.png
```

`alc check` checks the file as an import does; `alc shot` runs the component as the lock screen does for a few seconds and saves what it shows as `out.png`; `alc dev` opens a window that keeps showing it, loading it again on every save. With a build of AnimeLogon from source, `skin_preview` also draws the component over a picture:

```powershell
skin_preview wallpaper.jpg out.png --skin corner-clock\component.alc --time 21:05:30 seconds=true
```

See [Developing and debugging](#tools).

<a id="quick-start-pack"></a>

### Pack it to share

```powershell
alc pack
```

The `.alc\build\corner-clock.alcomp` file is ready to share. Others install it by double-clicking it, or with Import… in Components. When a component is installed for real, Windows asks for administrator approval once: components are kept where only administrators can write, because the lock screen shows them before anyone signs in.

<a id="quick-start-next"></a>

### Next

- Let the person fill in tasks on the Component data page: [Data](#data)
- Add buttons to press: [Buttons, sliders and keys](#interaction)
- Fetch the weather from the network: [Network and fetching](#network)
- More complete components: [Examples](#examples)

<a id="file"></a>

## The file

<a id="file-structure"></a>

### Structure

`component.alc` is a UTF-8 text file in three parts:

1. `<meta …/>`, which must be the first element of the file, written once.
2. Declarations: `<settings>`, `<feed>`, `<store>`, `<var>`, `<permissions>`, `<fetch>`, `<namespace>`, `<signal>`, the two kinds of `<script>`, and `<strings>` translation tables. They are written only at the top level of the file, in any order; a `<fetch>` may also be written in `<var>`.
3. Markup: one or more panels (`<div>`s at the top), what the component shows, and an optional `<style>` sheet.

```svelte
<meta format="2" name="Today" author="Your name" category="tasks"/>

<settings>…</settings>
<feed>…</feed>
<permissions>…</permissions>
<script lang="lua" context="service">…</script>

<div anchor="top-left" size="4">…</div>
```

- Each declaration is written once; `<permissions>`, `<fetch>` and `<signal>` may be written more than once, and `<strings>` once for each language. A component has at most one background script and one interface script.
- Comments are written `<!-- … -->`.
- The file and the files it imports hold at most 512 KB together. The markup has at most 4096 nodes nested 32 deep, and at most 4096 expressions.

<a id="file-meta"></a>

### meta

```svelte
<meta format="2" lang="en" name="Today" description="Lists what is to be done today." author="Your name" category="tasks" preview="assets/preview.png"/>
```

| Attribute | Description |
|---|---|
| `format` | Required: `2`. |
| `name` | Required. The component's name, 1 to 80 characters, shown in the component library and the theme editor. |
| `lang` | The language the file's words are written in, a BCP 47 language tag such as `zh-CN` or `en`. Required when the component has `<strings>`. See [Translation](#translation-meta). |
| `description` | What the component is: plain text of 1 to 200 characters, on one line. Its card in the component library shows the first two lines; the details panel and the install confirmation show all of it. See [Translation](#translation-meta). |
| `author` | The author, at most 80 characters. |
| `category` | The component library's category; the values are in [Publishing and theme packages](#packaging-library). Without one, the component is listed under Other. |
| `preview` | An image in `assets/` shown in the component library in place of the component as it draws. See [Publishing and theme packages](#packaging-library). |
| `pages` | The component's number of pages, 1 to 20, 1 by default. See [Buttons, sliders and keys](#interaction-pages). |
| `paused` | What the component does when its frame rate in energy saver is Pause animation. See [Motion](#motion-paused). |

<a id="file-values"></a>

### Three kinds of attribute value

Every attribute is of one of three kinds. A value of the wrong kind is refused at import, with the reason.

| Kind | Written | Meaning | Used for |
|---|---|---|---|
| Literal | `every="30m"` | The value itself. A literal cannot hold `{}`. | `id`, `name`, `url`, `key`, `allow`, `description`, `file`, `type`, and most attributes of declarations |
| Reference | `handler={Service.setTasks}` | Names something declared: a function, a setting, a Feed module or a built-in method. A name alone, never computed. | `action`, `handler`, `host`, `from` and the like |
| Expression | `style:opacity={t.done and 0.5 or 1}` | Worked out each time the component is drawn. Markup only. | the markup's attributes, `style` and `style:` directives, an element's words |

Besides:

- **Event attributes** (`on:click` and the like) and `<keys action>` are written as a reference with arguments: `{Service.toggle(i)}`, `{turn(1)}`, `{Media.seek(-10)}`. What is called must be a reference; its arguments may be expressions.
- **Text with references** is written only in a `<fetch>`'s `url` and a `<header value>`, such as `url="https://…?lat={Settings.where.lat}"`. The `{}` in it holds only a reference to `Settings`, `Feed` or `Secret`, never a computation.
- **Declarations of permissions and other capabilities take literals and references only, never expressions.** That is every attribute in `<permissions>`, `<namespace>`, `<signal>`, `<fetch>`, `<feed>`, `<store>`, `<var>` and `<settings>`.

Markup elements' attributes are written in four ways:

| Written | Example |
|---|---|
| Text | `anchor="top-left"` |
| Text with expressions in it | `src="assets/icons/{Settings.icon}.svg"` |
| A whole expression | `opacity={Settings.opacity}` |
| The name alone, meaning `true` | `hang` |

An attribute whose value it cannot take (out of its range, say) or whose value is `nil` has its default.

<a id="file-names"></a>

### Names

<a id="file-reserved"></a>

#### Reserved names

The global names AnimeLogon provides are reserved. Format 2's reserved names:

- **Built-in objects:** `Time`, `Battery`, `Power`, `Media`, `Session`, `User`, `Settings`, `Component`, `System`, `Network`, `Keyboard`, `Wallpaper`, `Panel`, `Screen`, `Theme`, `Store`, `Feed`, `Private`, `Service`, `Notifications`, `Calendar`, `Focus`, `Fetch`, `Secret`, `Signals`, `Events`, `Instances`, `Pointer`, `Locale`
- **Built-in functions:** `every`, `after`, `fetch`, `ws`, `json`, `xml`, `rss`, `ics`, `picture`, `onChange`, `onInstances`, `onStop`, `t`

Rules:

- A script that sets a reserved name (to `nil` too) stops with an error on that line, such as "Store is a reserved name".
- Every name not on the list is the author's, whatever its case: `Vector = {}`, say.
- A `<var>` variable, a `<fetch>`'s `id`, and the handler of a `<fetch>` or a `<signal>` are never reserved names.
- In the markup, `t` is the function only where it is called, so `{@const t = …}` and `{#each list as t}` may still name a value `t`. See [Translation](#translation-t).
- The list is fixed by the format version. When AnimeLogon adds a built-in object, it raises the format number, and the new name is reserved only in files that declare the new version. A file that says `format="2"` keeps its list of reserved names forever, so an AnimeLogon update never makes one of its variables clash with a new name.

<a id="file-lookup"></a>

#### Names in the markup

A name in the markup is looked up in this order:

1. A reserved name, which is a built-in object.
2. Names a block defines: an `{#each}`'s item and position, a value `{@const}` names.
3. The interface script's global variables and the variables in `<var>`, a `<fetch>` written there among them, which holds what it fetched.

A `<fetch>` outside `<var>` is not a name: what it fetches goes to its handler. See [Network and fetching](#network-fetch).

<a id="file-camel-case"></a>

#### camelCase

The names AnimeLogon provides are all in camelCase:

- Methods: `Media.pause()`, `System.setVolume(0.4)`, `Component.nextPage()`
- Data fields: `Battery.secondsLeft`, `System.memoryUsed`, `Media.positionText`, `Focus.doNotDisturb`
- Global functions: `onChange`, `onInstances`, `onStop`

The exceptions: the markup's attributes and CSS properties are written as in HTML and CSS (`on:click`, `wheel-up`, `font-size`); JSON a `<fetch>` brings keeps its own field names (`temperature_2m`, say); and the functions of expressions keep their names (`round`, `clamp`, `string.format`).

<a id="file-import"></a>

### import

`<import>` reads another `.alc` file in its place, for splitting long declarations or repeated markup out of `component.alc`:

`component.alc`:

```svelte
<meta format="2" name="Lights" author="Your name" category="control"/>

<import file="feed.alc"/>
…
```

`feed.alc`:

```svelte
<feed>
  <host id="ha" label="Home Assistant address" schemes="http https"/>
  <secret id="token" label="Access token"/>
</feed>
```

- `file` is a literal: an `.alc` file in the same folder as `component.alc`, named with lowercase letters, digits, `-` and `_`. It is never `component.alc` itself, never a path, and never a name Windows keeps for a device (such as `con.alc` or `nul.alc`; see [Packing an .alcomp](#packaging-alcomp)).
- `<import>` may be written wherever an element may, in declarations and in the markup. One in a script, a comment or an expression is not an import.
- The imported file holds whole elements. All the files share one context, as if they were one file.
- A `<strings>` table is imported whole: the `<import>` is at the top level, and the file it reads holds the whole `<strings lang="…">`. See [Translation](#translation-strings).
- Files never import one another in a loop, imports nest at most 8 deep, and all the files hold at most 512 KB together.
- Errors name the file and the line, such as `feed.alc:12:`.
- Every `.alc` file in the component's folder must be imported; the import refuses a component with an `.alc` file nothing imports.

<a id="markup"></a>

## Markup and styles

The markup follows the declarations and describes what the component shows on the lock screen. It is written in ALC (HTML/CSS-like syntax). Styles go in an element's `style` attribute, or in the `<style>` sheet at the end of the file.

```svelte
<div anchor="bottom-left" size="9" class="clock">
  <p class="row"><span class="time">{Time.text}</span><span class="ampm">{Time.ampm}</span></p>
  <p class="date">{Time.date}</p>
</div>

<style>
  .clock { filter: drop-shadow(0 0.03em 0.12em rgba(0, 0, 0, 0.35)); }
  .row { display: flex; align-items: baseline; }
  .time { font-weight: 600; font-variant-numeric: tabular-nums; }
  .ampm { margin-left: 0.2rem; font-size: 0.32em; }
  .date { margin-top: 0.15rem; font-size: 0.32em; }
</style>
```

<a id="markup-panel"></a>

### Panels

Each `<div>` at the top of the markup is a panel. A panel is what the person drags and resizes in the theme editor, and nothing but `<div>` is written at the top of the markup. Only a panel takes these placing attributes:

| Attribute | Value | Default | Description |
|---|---|---|---|
| `anchor` | `top-left` `top` `top-right` `left` `center` `right` `bottom-left` `bottom` `bottom-right` | `top` | Where on the screen the panel is placed. |
| `size` | 1 to 200 | `10` | The panel's font size, in percent of the screen's height; see [Units](#markup-units). The person can make a panel as large as four screens each way; see [Where the person puts it](#markup-placement). |
| `margin` | 0 to 40 | `7` | Distance from the screen edges the anchor is next to, in percent of the screen's shorter side. |
| `offset-x` | -500 to 500 | `0` | Moves the panel right, or left when negative, in percent of the screen's width. |
| `offset-y` | -500 to 500 | `0` | Moves the panel down, or up when negative, in percent of the screen's height. |
| `pin` | `true` `false` | `false` | Pins the panel to its anchor: `margin` and `offset-x` are then in percent of the screen's height, as `size` and `offset-y` are. See [Where the person puts it](#markup-placement). |
| `rotate` | -180 to 180 | `0` | Degrees the panel is turned clockwise about the point of its box its anchor holds, or counterclockwise when negative. |
| `rotate-y` | -75 to 75 | `0` | Degrees the panel is tilted about a vertical axis, seen in perspective: its right side goes away from the viewer, or its left side when negative. See [Tilt](#markup-tilt). |
| `rotate-x` | -75 to 75 | `0` | Degrees the panel is tilted about a horizontal axis, seen in perspective: its top goes away from the viewer, or its bottom when negative. |
| `perspective` | 0 to 3 | `1` | How much larger the nearer parts of a tilted panel look. At `0` its far side is as large as its near side. |
| `plane` | `none` or 6 numbers | `none` | The plane the panel lies on, in place of `rotate-y`, `rotate-x` and `perspective`. See [Fitting the corners](#markup-plane). |
| `reflection-plane` | `none` or 3 numbers | `none` | The plane its reflection lies on, in place of the reflection's `angle`, `perspective` and `skew`. See [Fitting the corners](#markup-plane). |
| `delay` | 0 to 60 | `0` | Seconds after the wallpaper appears before anything of the panel's entrance begins: its `enter-delay` counts from then, and its CSS animations start then. See [Where the person puts it](#markup-placement). |
| `enter` | `fade` `rise` `zoom` `none` | `fade` | How the panel comes in when the lock screen appears: fades in, rises while fading in, grows while fading in, or appears at once. |
| `enter-delay` | 0 to 10 | `0` | Seconds after the wallpaper appears before the panel comes in. |
| `enter-duration` | 0 to 5 | `0.4` | Seconds the panel takes to come in. |
| `resize` | `scale` `none` `free` | `scale` | How the person may resize the panel in the theme editor; see [Where the person puts it](#markup-placement). |
| `width`, `height` | em | — | With `resize="free"`, the box the person resizes. |
| `label` | 1 to 40 characters | — | The panel's name in the theme editor. Words, never an expression. |
| `extend` | ids of ready-made groups | — | Draws the panel with the values of ready-made groups (text style, text effects, background plate, shadow, glow, reflection, entrance); see [Settings](#settings-extend). |

A panel is placed by its anchor, margin and offsets, which the person can change. So a panel takes no CSS that would move it: `position: absolute`, the offsets such as `top` and `left`, and `margin`. `position: relative` does not move it and may be written: it makes the panel the box its absolutely positioned elements are placed in.

A panel is as wide as what it holds, by default. A panel wider than the room between its margins is drawn smaller as a whole.

<a id="markup-elements"></a>

### Elements

| Element | Description |
|---|---|
| `<div>` | A block. A `<div>` at the top of the markup is a panel. |
| `<p>` | A paragraph. Unlike in a browser, it has no margins above or below. |
| `<span>` | Words within a line, to style them on their own. |
| `<b>` `<strong>` `<i>` `<em>` `<s>` `<small>` `<br>` | Bold, italic, struck through, smaller words and a line break, styled as in a browser. |
| `<img>` | An image or an animation; see [Images, graphics and charts](#graphics-image). |
| `<svg>` | Vector graphics; see [Images, graphics and charts](#graphics-svg). |
| `<chart>` | A line, area or bar chart; see [Images, graphics and charts](#graphics-chart). |
| `<spectrum>` | An audio spectrum; see [Images, graphics and charts](#graphics-spectrum). |
| `<button>` | Something to press, with no system button look; see [Buttons, sliders and keys](#interaction-button). |
| `<input type="range">` | A slider to drag; see [Buttons, sliders and keys](#interaction-slider). |
| `<sound>` | A sound, showing nothing; see [Buttons, sliders and keys](#interaction-sound). |

Words may be written in any element, such as `<p>{Battery.percent or "--"}%</p>`. A literal `<` or `&` is written `&lt;` or `&amp;`. White space is treated as CSS's `white-space` says: by default, a run of white space is one space.

<a id="markup-units"></a>

### Units

A panel's `size` is its font size, in percent of the screen's height: `size="10"` is a font size of 10% of the screen's height.

| Unit | What it is |
|---|---|
| `rem` | The panel's font size. `font-size: 0.5rem` is 5% of the screen's height (with `size="10"`). |
| `em` | The element's own font size. |
| `px` | A sixteenth of a `rem`, as in a browser whose root font size is 16 pixels. |
| `%` | Of the containing block, as in CSS. |
| `vw` `vh` `vmin` `vmax` | 1% of the screen's width, height, shorter side and longer side. |

A component written in `rem` and `em` grows and shrinks with the screen's resolution and the size the person gives it. A large clock's `size` is usually 8 to 14; a small component in a corner, 2 to 4.

<a id="markup-styles"></a>

### Styles

Styles are written four ways, which may be mixed:

| Written | What it does |
|---|---|
| `style="..."` | The element's own style. It may hold expressions, each with its unit after it: `style="font-size: {Settings.size}em; color: {Settings.ink}"`. See [expressions](#expressions-expressions) for one without a value. |
| `style:property={expression}` | Sets one property. Where the expression is `nil`, the property is not set: `style:width={Battery.percent .. "%"}`. |
| `class:name={condition}` | Gives the element the class while the condition holds: `class:low={Battery.percent < 20}`. |
| `<style>` | The sheet, at the end of the file, one for the component. The sheet is static: it holds no expressions. |

The sheet takes element, class and id selectors and `*`; descendant, `>`, `+` and `~` combinators; structural pseudo-classes such as `:first-child`, `:nth-child()` and `:not()`; `::before` and `::after`; and `@keyframes`. Specificity, inheritance and the cascade are as in CSS.

Settings reach styles through expressions. A value used in more than one place is easier written as a CSS variable:

```svelte
<div anchor="top" style="--ink: {Settings.ink}; --shade: {Settings.shade}">
  ...
</div>

<style>
  p { color: var(--ink); }
  .plate { background: rgba(0, 0, 0, var(--shade)); }
</style>
```

The properties and values AnimeLogon takes, and what it does not, are in the [CSS reference](css.md).

<a id="markup-text"></a>

### Words

The font, size, weight, colour, letter spacing and the rest of the words are CSS. For the person to adjust a text, declare the ready-made `<textstyle>` and name it in the element's `extend`, with none of that CSS to write; see [Settings](#settings-textstyle).

```css
.time { font-family: "Segoe UI Variable Display"; font-size: 2em; font-weight: 600; letter-spacing: -0.02em; }
```

- **Fonts.** The lock screen can use only fonts installed for all users. A font file imported into AnimeLogon is named by the SHA-256 of its contents (lowercase hexadecimal) instead of a family name. Such a name may begin with a digit, which CSS takes only in quotes: write the value of a `<font>` setting in quotes, `font-family: '{Settings.font}'`. Without a font, or with one the computer does not have, Segoe UI Variable Display or Segoe UI is used.
- **Icons.** `font-family: "Segoe Fluent Icons"` (Segoe MDL2 Assets on Windows 10), written as a character reference such as `&#xE95F;`, or as `"\u{E95F}"` in an expression.
- **Line height.** A line's box is as tall as in a browser. For words whose box runs from the top of their capitals to their baseline, close to the letters, write `text-box: trim-both cap alphabetic`.
- **Cutting short.** With `overflow: hidden`, `white-space: nowrap` and `text-overflow: ellipsis`, words wider than their box end in an ellipsis; `line-clamp: 3` shows three lines at most. `text-overflow: -al-marquee` scrolls them round in their box; see [Motion](#motion-marquee).
- **Outline and glow.** `-webkit-text-stroke` draws an outline round the letters, and with `paint-order: stroke` only its outer half shows; `text-shadow` draws a glow or a shadow. For the person to set both, declare the ready-made `<texteffects/>`; see [Settings](#settings-texteffects).
- **Gradient letters.** `background-clip: text` has the background fill the letters rather than the element's box; with `color: transparent` as well, only the background shows, as in `background: linear-gradient(90deg, #FFD6A5, #FF8FAB); background-clip: text; color: transparent`. A glow or a shadow stays beneath the background, and an outline with `paint-order: stroke` outside the letters; see [CSS reference](css.md). `<texteffects/>` offers a gradient too, for the person to turn on and adjust.

<a id="markup-shadow-backdrop"></a>

### Shadows and backdrops

Shadows and backdrops are CSS:

| Effect | Written |
|---|---|
| A shadow of what a panel holds | `filter: drop-shadow(0 0.03em 0.12em rgba(0, 0, 0, 0.35))` on the panel, following the outlines of words and graphics. |
| A box's shadow | `box-shadow`. |
| A plate with round corners | `background`, `border-radius` and `padding`. |
| A soft glow | A `::before` placed behind what the panel holds, its background a `radial-gradient()`. |

For the person to adjust a shadow or a backdrop under Properties, declare the ready-made `<shadow/>` or `<backdrop/>` group in `<settings>` and name it in the panel's `extend`; see [Settings](#settings-backdrop). Acrylic, a gradient, a picture as the plate and an edge that glows are all in `<backdrop/>`, with nothing to write yourself.

<a id="markup-layout"></a>

### Layout

Elements stand one under another by default. `display: flex` sets an element's children in a row or a column, with `gap`, `justify-content`, `align-items` and the rest as in CSS.

An element with `position: absolute` is placed by `left`, `top` and the like from its nearest positioned ancestor, and may overlap others. `rotate`, `scale`, `translate` and `transform` move, scale and turn an element without moving anything else, about the point `transform-origin` says. In this dial, the marks and hands stand at the middle and turn about it:

```svelte
<div anchor="top-right" size="5" class="dial">
  {#each {0, 30, 60, 90, 120, 150, 180, 210, 240, 270, 300, 330} as a}
    <span class="mark" style:transform={"rotate(" .. a .. "deg) translateY(-1.4em)"}></span>
  {/each}
  <span class="hand hour" style:rotate={Time.hour % 12 * 30 + Time.minute / 2 .. "deg"}></span>
  <span class="hand minute" style:rotate={Time.minute * 6 .. "deg"}></span>
</div>

<style>
  .dial { position: relative; width: 4em; height: 4em; }
  .mark, .hand { position: absolute; left: 2em; bottom: 2em; background: #FFFFFF; transform-origin: 50% 100%; }
  .mark { width: 0.08em; height: 0.3em; margin-left: -0.04em; }
  .hand.hour { width: 0.12em; height: 1.1em; margin-left: -0.06em; }
  .hand.minute { width: 0.07em; height: 1.6em; margin-left: -0.035em; }
</style>
```

The functions of `transform` apply right to left: `rotate(30deg) translateY(-1.4em)` moves the mark 1.4 em up, then turns it 30 degrees about the middle.

<a id="markup-placement"></a>

### Where the person puts it

Whatever settings a component offers, the person can drag each of its panels in the theme editor and set its position, offsets, margin, anchor, size, rotation and entrance delay. What they set wins over what the markup writes, an expression included.

- The theme editor lists the panels in the order they are written, those in blocks too (a panel an `{#each}` repeats moves as one). Where there is more than one, each is named by its `label`.
- What the person sets is kept by the panels' order. When changing a component people already use, add new panels after the ones there are.
- Any panel can be pinned to its anchor (`pin`), which the theme page offers as **Anchor** under **Coordinates › More…**. A panel's size goes by the screen's height and `offset-x` by its width, so panels side by side stand closer together on a narrower screen and further apart on a wider one. Pinned to the same corner, they keep the distances between them, and to the corner, on a screen of any shape, as all of these go by its height. Dragging a pinned panel leaves it pinned where it is; one that is not is held by the anchor nearest to it. On a screen too narrow for the row, the last panels are drawn smaller to stay on it, or are partly past its edge.
- Any panel can be rotated; a component cannot prevent it. A panel turns about the point of its box its anchor holds: the middle of its top edge for `anchor="top"`, its middle for `center`, a corner for a corner. Its anchor and offsets put that point where they put it on a panel that is not turned, so when what the panel holds grows or shrinks, the panel grows or shrinks away from that point and does not move. The theme page turns a panel about its middle and moves its offsets to keep it there. Everything in the panel turns with it, its shadows, glass, backdrop and spectra included; its reflection is mirrored straight down, beyond the lowest point of the turned panel, unless its `turn` is on ([Reflection](#settings-reflection)). `Pointer` is measured on the panel's box as if it were not turned.
- Any panel can be tilted (`rotate-y`, `rotate-x`, `perspective`), as it can be rotated; see [Tilt](#markup-tilt). The person can also lay it on a flat surface in the wallpaper by its corners; see [Fitting the corners](#markup-plane).
- At the size your component gives it, a panel wider than the space between its margins (one with a spectrum: wider than the screen) is drawn smaller to fit, such as one with a long title, or a frame on a narrower screen. The person can make it larger than that and larger than the screen, up to four times the screen each way, and place it partly past the screen's edges, which cut it off: a quarter of it stays on the screen in each direction, or a quarter of the screen where the panel is longer than the screen. Larger than that, it is drawn smaller to fit. A tilted panel with a spectrum may be up to four times as wide as the screen at any size, as it is seen narrower than it is. A panel as long as the screen (`width: 100vw`) is centred on it. On a screen taller than wide, a panel stays within its margins across it (one with a spectrum within the screen's width), and is drawn smaller to fit.
- Any panel's entrance can be delayed (`delay`); a component cannot prevent it. During the delay nothing of the panel shows; then it comes in by its `enter-delay`, `enter` and `enter-duration`, and its CSS animations (`animation`) start, as if the panel were drawn for the first time then. The theme page's previews and stills show the panel as it is once it has come in.

`resize` says how the person may resize a panel:

| `resize` | In the theme editor |
|---|---|
| `scale` (the default) | Dragging a corner scales the whole panel. |
| `none` | It can only be moved; its size stays as the markup writes it. |
| `free` | As `scale`, and dragging an edge changes the box's width or height. The panel's `width` and `height` attributes are the box's size to begin with (em). |

A panel whose box may change should place what it holds by the box rather than stretch it. What a panel holds can read its box in em as `Panel.width` and `Panel.height`, 0 for a panel without a box to resize. Whether the panel is tilted is `Panel.tilted`.

```svelte
<div anchor="bottom" size="4" resize="free" width="8" height="1" class="bar">
  <span class="fill" style:width={Panel.width - 0.4 .. "em"}></span>
</div>

<style>
  .bar { display: flex; align-items: center; justify-content: center; border-radius: 0.2em; background: rgba(0, 0, 0, 0.3); }
  .fill { height: 0.12em; border-radius: 0.06em; background: #FFFFFF; }
</style>
```

<a id="markup-tilt"></a>

#### Tilt

`rotate-y` and `rotate-x` tilt the whole panel, which is then seen in perspective. The person can tilt any panel on the theme page, under **Properties › 3D transform**; what the markup writes is where it starts:

```html
<div anchor="left" size="8" rotate-y="25">
  <p>{Time.format("H:mm")}</p>
</div>
```

- The panel is turned by `rotate` first, in its own plane, and then tilted, as CSS's `perspective() rotateX() rotateY()` would about the middle of its box. The point its anchor holds stays where it is.
- Each panel is seen from straight in front of its own middle, so it looks the same wherever it is placed. At a `perspective` of `1` the eye is 12 em away, at `2` half as far; it never comes so near that a part of the panel is enlarged more than three times.
- Panels are drawn in their order, each whole: however two of them are tilted, one never cuts into the other.
- Everything in the panel is tilted with it: shadows, glass, backdrop, spectra and its reflection, which lies in the panel's own plane. Buttons and sliders are pressed and dragged where they are seen.
- A tilted panel is seen narrower or lower than it is, so what keeps to the screen while it is flat can go further once it is tilted: `width: min(60rem, {Panel.tilted and 400 or 100}vw)`.
- Only a whole panel is tilted. `rotateX()`, `rotateY()` and `perspective` in the CSS of an element inside it are not supported.

<a id="markup-plane"></a>

##### Fitting the corners

Under **Properties › 3D transform** the person can choose **Corners** for **Set by** and then drag each of the panel's four corners in the preview, or those of its plate where it has the ready-made one, so that the panel lies on a wall, a screen or another flat surface in the wallpaper. The theme page writes the result to `plane`, and to `reflection-plane` when **Fit reflection** is on and the two far corners of the reflection are dragged. The two are rarely written by hand.

- `plane` is `a b d e g h`. From the point the panel's anchor holds, in em, what lies at (x, y) on the panel is seen at ((a·x + b·y) / w, (d·x + e·y) / w), where w = 1 + g·x + h·y.
- What is kept is the plane, not where the four corners are: when what the panel holds gets wider or taller, it goes on along the same plane and is not stretched. The size, position and rotation can still be set on their own; the panel turns within that plane.
- `reflection-plane` is `s b c`. From the middle of the edge the reflection appears beyond, in em, what is at u along the edge and d beyond it is seen at (u + s·d) / w along it and b·d / w beyond it, where w = 1 + c·d. The edge itself always stays against the panel.
- No part of the panel is enlarged without limit: where what it holds would come too near the viewer, the perspective is made weaker.

<a id="markup-glass"></a>

### Glass and blending

`backdrop-filter` shows what is under an element -- the wallpaper and the panels drawn before -- through its filters, and draws the element's own background and content over that. Besides `blur()`, the other functions of `filter` work too, such as `saturate()` and `brightness()`. A translucent white background lightens it and a black one darkens it, as frosted glass; blurred, made more vivid, with a translucent colour and a thin light edge over it, it is acrylic:

```svelte
<div anchor="bottom-left" size="2.2" class="card">
  <p>Acrylic</p>
</div>

<style>
  .card { padding: 0.75em 1em; border-radius: 1.2em; border: 1px solid rgba(255, 255, 255, 0.14);
          background: rgba(20, 22, 28, 0.38); backdrop-filter: blur(0.7em) saturate(1.6); }
</style>
```

The glass is cut to the element's border box, every corner rounded as its top left one is; it fades in and out with its panel, not with the element's own `opacity`. The built-in cover card is an acrylic card by default, a place to start from.

`mix-blend-mode` says how an element is laid over what is under it, with CSS's values. On a panel, the panel is blended with the wallpaper, its reflection too; on an element in a panel, the element is blended with what the panel drew before it, at most 8 a panel. For the person to choose how a panel is blended, declare the ready-made `<blend/>` and name it in the panel's `extend`; see [Settings](#settings-ready-made).

A panel's glass is drawn first, as without blending, and the rest of the panel is blended over it.

Both act on the wallpaper and on panels drawn before, and previews in the settings app show them as the lock screen does. Over a video, a scene or a web page, which the preview plays itself, a panel that is blended is drawn over those that are not, whatever their order; where a theme spans several displays, it is shown there without blending.

<a id="graphics"></a>

## Images, graphics and charts

<a id="graphics-image"></a>

### img

```svelte
<img src="assets/sun.svg" style="height: 1.2em"/>
```

| Attribute | Description |
|---|---|
| `src` | Required. A file under `assets/`, such as `assets/sun.svg` or `assets/icons/rain.png`; or a picture from data, below. |
| `segment`, `loop` | The part an animated image or a Lottie animation plays; see [Animated images and Lottie animations](#graphics-animated). |
| `alt` | A description. Not shown. |

An image's size and look are CSS:

- Without a size, an image is 1em tall and as wide as its proportions make it. `width` and `height` set its box.
- `object-fit` says how it fills the box: `contain` (all of it shown), `cover` (the whole box, cut at the sides) or `fill` (stretched).
- `border-radius` rounds its corners; a square box with `object-fit: cover; border-radius: 50%` gives a round picture.
- File names are letters, digits, `.`, `_` and `-`, folders joined by `/`. Neither a file nor a folder has a name Windows keeps for a device (such as `con.png` or `nul`; see [Packing an .alcomp](#packaging-alcomp)).
- PNG, JPEG, WebP, BMP, GIF and SVG are read. An SVG is drawn 512 pixels on its longer side; any image is kept at 2048 pixels on its longer side at most. WebP needs Windows' WebP Image Extension.

**Pictures from data.** `src` may also be a value from data:

| Value | What it is |
|---|---|
| `Media.cover` | The cover of what plays, when its app gives one. Needs `<media allow="cover">` in `<permissions>`. |
| `User.picture` | The account picture of the person who locked the computer. Needs `<user allow="picture">`. |
| A picture in the Store | One a backend made with `picture()`, or a `<fetch type="image">` fetched; see [Network and fetching](#network-picture). |
| A `<picture>` setting | The picture the person chose for this placement, such as `Settings.photo`; see [Kinds of setting](#settings-kinds). |

The cover and the account picture are at most 512 pixels on their longer side. They come from the person's own session, so they are there only on their own lock screen, never on the start-up screen. A `<picture>` setting's picture is at most 2048 pixels on its longer side and keeps its transparency; it is part of the theme, so it shows on the start-up screen too. With none chosen it is `nil`, except in the component library and in the preview on the theme page, which show a sample picture in its place. Without a picture the value is `nil` and the image shows nothing, so give it something in its place:

```svelte
{#if Media.cover}
  <img src={Media.cover} class="cover"/>
{:else}
  <span class="cover blank"></span>
{/if}
<img src={User.picture or "assets/person.svg"} class="picture"/>

<style>
  .cover { width: 2em; height: 2em; border-radius: 50%; object-fit: cover; }
  .blank { display: inline-block; background: rgba(255, 255, 255, 0.15); }
  .picture { width: 1.4em; height: 1.4em; border-radius: 0.25em; object-fit: cover; }
</style>
```

A picture from data can also be a CSS background image, written `url({Media.cover})` in an element's `style`:

```svelte
<div class="art" style="--art: url({Media.cover or 'assets/note.svg'})"></div>

<style>
  .art { width: 6em; height: 6em; border-radius: 0.5em; background: var(--art) center / cover; }
</style>
```

- `url()` holds one expression, which gives the picture. It needs the same permissions as an `<img>`: reading `Media.cover`, for example, needs `<media allow="cover">`.
- Write it in `background` or `background-image` directly, or, as above, in a custom property that a rule of the sheet reads with `var()`.
- Only an expression gives a picture from data. A value such as `url(media.cover#…)` written out in the sheet, in a `style` or in a custom property, or an expression joined with other text inside `url()`, is refused at import.
- When the expression is `nil`, the whole `style` does not apply, as with any other expression. Put the picture in a custom property of its own and the element's other styles in the sheet, and without a picture the element only has no background; or give a picture in its place with `or`, as above.

<a id="graphics-animated"></a>

### Animated images and Lottie animations

Animated GIF, APNG and WebP images and Lottie animations (`.json`) play round and round on the lock screen.

- They are turned into frames when the component is imported, at most 256 of them, made smaller if all of them together would pass 24 million pixels.
- GIF, APNG and WebP frames each show for as long as the file says, as in a browser (a frame of 10 ms or less shows for 100 ms).
- A Lottie animation is a `.json` file as Bodymovin, LottieFiles and other tools export it, without expressions, text layers or images outside the file (embed them as PNG or JPEG). `.lottie` files are not read: export plain JSON.
- A Lottie animation is drawn at its own frame rate, at most 60 frames a second; its markers become parts it can play by name.

`segment` chooses the part that plays:

| Value | Plays |
|---|---|
| none, or `""` | All of it, round and round. |
| A name: `"playing"` | The Lottie marker of that name; all of it if there is none. |
| Frames: `"12-30"`, `"4"` | Those frames, counted from 0; one number is one frame, still. |
| Seconds: `"0.5s-1.25s"`, `"2s"` | The frames showing between the two times; one time is the frame showing then. |

For a Lottie animation, count in seconds or name its markers: its frames are the ones made at import, not the ones in the file.

`loop="false"` plays the part once and holds its last frame. A part starts from its first frame when the image appears, and again whenever `segment` or `loop` gives another value, so one image can show states:

```svelte
<img src="assets/equalizer.json" segment={Media.state == "playing" and "playing" or "paused"}/>
<img src="assets/bell.json" segment={Time.minute == 0 and "ring" or "rest"} loop="false"/>
```

The app's previews show an animation still, at the frame of its part that covers the most of its box.

<a id="graphics-shape"></a>

### Shapes with CSS

Rectangles, circles and lines are elements with a background:

| Shape | Written |
|---|---|
| Rectangle | `width`, `height` and `background`, with `border-radius` for round corners. |
| Circle, ellipse | `border-radius: 50%`. |
| Line | A very short element, such as `height: 0.05em`. |
| Outline | `border`. |
| Gradient | `background: linear-gradient(90deg, #FF0080, #00C0FF)`. |

A `<span>` is inline by default: for a shape, write `display: inline-block`, or put it in a flex container.

<a id="graphics-bar"></a>

### Progress bars

A progress bar is two elements: the track outside, and inside it one as wide as the progress.

```svelte
<span class="track"><span class="fill" style:width={(Media.progress or 0) * 100 .. "%"}></span></span>

<style>
  .track { display: inline-block; width: 6em; height: 0.08em; border-radius: 0.04em; background: rgba(255, 255, 255, 0.25); overflow: hidden; }
  .fill { display: block; height: 100%; background: #FFFFFF; transition: width 0.3s; }
</style>
```

For a bar the person drags, use a slider; see [Buttons, sliders and keys](#interaction-slider).

<a id="graphics-svg"></a>

### svg

`<svg>` draws rings, arcs, paths and other vector graphics:

```svelte
<svg viewBox="0 0 24 24" class="ring">
  <circle cx="12" cy="12" r="10" fill="none" stroke="#FFFFFF" stroke-opacity="0.25" stroke-width="3"/>
  <circle cx="12" cy="12" r="10" fill="none" stroke="#7CE38B" stroke-width="3" stroke-linecap="round"
          pathLength="100" stroke-dasharray="{Battery.percent or 0} 100" transform="rotate(-90 12 12)"/>
</svg>

<style>
  .ring { width: 2em; height: 2em; }
</style>
```

- Elements: `<path>` `<circle>` `<ellipse>` `<rect>` `<line>` `<polyline>` `<polygon>` `<g>`, and `<linearGradient>`, `<radialGradient>` and `<stop>` in `<defs>`.
- Attributes: the geometry (`d`, `cx`, `r`, `points` and the like), `fill`, `stroke`, `stroke-width`, `stroke-dasharray`, `stroke-linecap`, `stroke-linejoin`, `fill-opacity`, `stroke-opacity`, `pathLength`, `transform`, and `viewBox` on `<svg>`. Their values may be expressions.
- Path data takes `M L H V C S Q T A Z`, absolute and relative.
- An `<svg>` is sized by CSS's `width` and `height`; without them it is 1em tall and as wide as its `viewBox`'s proportions make it.
- With `pathLength` set to 100, the first value of `stroke-dasharray` is the share of the outline drawn, in percent: a ring that fills.

<a id="graphics-chart"></a>

### chart

`<chart>` draws a list of numbers in its box:

```svelte
<chart kind="area" values={System.cpuHistory} min="0" max="1" count="60" smooth="true" style="width: 5em; height: 1em"/>
```

| Attribute | Description |
|---|---|
| `values` | Required. A list from an expression (`values={System.cpuHistory}`), or numbers written out (`values="3 1 4 1 5"`). Anything in the list that is not a number, or a `-` written out, breaks the line there. At most the newest 512 values are drawn. |
| `kind` | `line` (the default), `area` (the room under the line filled) or `bar`. |
| `min`, `max` | The values at the bottom and at the top. Left out, the values' own smallest or largest. |
| `count` | How many places the chart has. The values stand at the right, so a history still filling grows in from the right instead of stretching. |
| `colors`, `angle` | A gradient: stops (such as `"#FF0080 0%, #00C0FF 100%"`) and its angle in degrees (0 up, 90, the default, to the right). |
| `stroke-width` | The line's width in em, 0.06 by default; 0 draws only an area's fill. |
| `smooth` | `true`: the line curves through the values. |
| `dash` | Dashes in em, such as `"0.2 0.1"`. |
| `fill-opacity` | An area's fill, as a share of the chart's opacity, 0.3 by default. |
| `gap` | The share of each bar's place left empty, 0 to 0.95, 0.2 by default. |
| `radius` | A bar's corners, in em. |

Its box is sized by CSS's `width` and `height`, 4em by 1em by default. Without a gradient, a chart is drawn in CSS's `color` (inherited, the words' colour by default), at the element's `opacity`. Bars and areas stand on the bottom, or on zero when the range runs from below zero to above it.

<a id="graphics-spectrum"></a>

### spectrum

`<spectrum>` shows the spectrum of the sound playing. Its box is sized by CSS's `width` and `height`: its height is the bands' greatest height, and one wider than the screen is drawn as wide as the screen, or on a tilted panel up to four times as wide. Without a gradient it is drawn in CSS's `color`.

```svelte
<spectrum bands="48" colors="#8FD3FF 0%, #F3A6FF 100%" style="display: block; width: 12em; height: 1em"/>
```

| Attribute | Value | Default | Description |
|---|---|---|---|
| `mode` | `bars` `blocks` `dots` `line` `area` `ring` | `bars` | Bars, bars split into cells, a dot at each band's tip, a line across the bands' tops, or the area under it. `ring` is bars round a circle, as `shape="ring"` with `bars`. |
| `shape` | `row` `ring` | `row` | The bands side by side, or round a circle (see below). |
| `direction` | `up` `down` `both` | `up` | Where the bands grow: up, down, or both ways from the middle. In a ring, `up` is out from the inner circle, `down` in from the outer one, and `both` both ways from between them. |
| `inner` | 0 to 0.95 | `0.5` | A ring's inner radius, as a share of its outer one (rings only). |
| `cells` | whole number, 2 to 64 | `12` | How many cells `blocks` splits a band's whole reach into; both ways, on both sides together. A band at rest lights one. |
| `track-opacity` | 0 to 1 | `0` | Opacity of each band's whole reach, drawn under it in its colours, times the element's; with `blocks`, of the cells not lit. 0 draws none. |
| `spin` | −600 to 600 | `0` | Seconds a ring takes to turn once: clockwise, or anticlockwise below 0. 0 holds it still. |
| `waves` | whole number, 0 to 32 | `0` | How many crests a ring's `line` or `area` has: one even wave round it, its crests all swelling together with how loud the whole sound is. 0 follows the bands themselves. |
| `drift` | −600 to 600 | `0` | Seconds the wave of `waves` takes to travel once round the ring: clockwise, or anticlockwise below 0. 0 holds it still. |
| `bass` | `left` `right` `middle` | `left` | Where the low frequencies are: left, right, or in the middle (the high ones at both ends). |
| `bands` | whole number, 4 to 128 | `64` | How many bands. |
| `gap` | 0 to 0.95 | `0.35` | Space between bars, as a share of each band's width. With `blocks`, the cells are as far apart, but never less than 15% or more than 35% of their pitch. |
| `radius` | 0 to 0.5 | `0.5` | A bar's or a cell's corners, as a share of its width. |
| `stroke` | 0.005 to 1 | `0.06` | The line's width in em, for `line`. |
| `floor` | 0 to 1 | `0.05` | The bands' height in silence, as a share of the box's height. |
| `colors` | stops | — | A gradient's colours, 1 to 8. Left out, CSS's `color`. |
| `flow` | 0 to 60 | `0` | Seconds the colours take to flow along the gradient and back. 0 holds them still. |
| `gradient` | `horizontal` `vertical` `level` `own` | `horizontal` | Which way the gradient runs: left to right, from the bands' foot to their top, or by each bar's or dot's height and each cell's place. A line or an area takes `level` as `vertical`. With `own`, each shape has the whole gradient however high it is: a bar from its foot to its tip, a dot over itself, an area from where the bands start to its edge, and a line across its own width, starting on the side the bands start from. |
| `idle-opacity` | 0 to 1 | `1` | Opacity in silence, times the element's. 0 hides it in silence. |
| `peak` | 0 to 1 | `0` | Opacity of the marks that linger above the bars: a short bar, the cell there with `blocks`, a dot with `dots`. 0 shows none. |
| `sensitivity` | 0.05 to 10 | `1` | How high quiet sound reaches. |
| `smoothing` | 0 to 0.99 | `0.5` | How slowly the bands rise and fall. |
| `low`, `high` | Hz | `40`, `16000` | The lowest and highest frequency shown. |

**Stops** are written as comma-separated "colour position" pairs, such as `"#8FD3FF 0%, #F3A6FF 100%"`.

**A ring.** `shape="ring"` sets the bands round a circle, in any `mode`: the outer circle is the largest the box holds, the inner one's radius is `inner` of it, and the bands reach between the two. The first band is at the top, the rest follow clockwise. With only its width set, the box is square. `gap` is a share of each band's width on the inner circle; `floor` a share of the distance between the circles; `radius`, `cells`, `track-opacity` and `peak` are as in a row. A dot is as wide as a band would be on the circle halfway between the two. `line` is a closed line round the ring as far out as the bands reach, smoothed across neighbouring bands (both ways, a second as far in), and `area` fills between it and the circle the bands start from (both ways, between the two lines). With `waves`, the line is instead one even wave with that many crests, a crest at the top, out and in about a circle a quarter of the distance between the circles out (both ways, a quarter either side of the circle between). All the crests swell and settle together with how loud the whole sound is: the bands' levels read as amplitude rather than decibels and averaged, from a gentle wave at rest to a quarter of the distance either way, so that ordinary loudness keeps it gentle and a beat swells it. `drift` turns the wave round the ring; like `spin`, it stops while the component holds still. With `gradient="vertical"` the colours run along each band from its foot to its tip, round the centre for a line or an area; with `horizontal` from the box's left to its right; and with `level` each bar or dot takes the colour of its height. `spin` turns the whole ring; it stops while the component holds still. `mode="ring"`, written before there was `shape`, is `shape="ring"` with bars.

```svelte
<spectrum shape="ring" inner="0.6" bands="72" gradient="vertical" colors="#8FD3FF 0%, #F3A6FF 100%" style="display: block; width: 8em"/>
<spectrum shape="ring" mode="area" direction="both" spin="40" colors="#8FD3FF 0%, #F3A6FF 100%" style="display: block; width: 8em"/>
```

<a id="expressions"></a>

## Expressions and blocks

<a id="expressions-expressions"></a>

### Expressions

A `{…}` in the markup is an expression, written as the expression part of Lua 5.4:

- Values: numbers, strings, `true`, `false`, `nil`, tables `{1, 2, x = 3}`
- Fields: `a.b`, `a[1]`
- Operators: `+ - * / // % ^`, concatenation `..`, comparison `== ~= < <= > >=`, `and`, `or`, `not`, length `#`
- Not equal is `~=`, not `!=`; `and`, `or` and `not` stand for `&&`, `||` and `!`; and `condition and a or b` chooses between two values, as `condition ? a : b` does in JavaScript

```svelte
<p>{Battery.percent and Battery.percent .. "%" or "No battery"}</p>
```

**`nil`.** Data without a value is `nil`. `nil` in arithmetic or concatenation gives `nil`, and `nil` draws nothing: `{wx.current.temperature_2m .. "°"}` shows nothing until there is a temperature. Fall back with `or`: `{Battery.percent or "--"}%`.

**`nil` in a style.** In a `style="..."`, one expression without a value leaves out the whole attribute, its other declarations too, and so does a value its property does not take, such as a length without a unit. Give the expression a value to fall back on, or write the declaration apart with `style:property={…}`, which leaves out only itself:

```svelte
<p style="width: {Battery.percent or 0}%; color: #FF8080">…</p>
<p style:width={Battery.percent .. "%"} style="color: #FF8080">…</p>
```

`parser check` warns of both; see [Developing and debugging](#tools-parser).

AnimeLogon evaluates expressions itself, with a bound on the work one evaluation may do; see [Limits of one evaluation](#expressions-limits).

<a id="expressions-functions"></a>

### Functions

| Function | Description |
|---|---|
| `math.floor`, `math.ceil`, `math.abs`, `math.min`, `math.max`, `math.sqrt`, `math.sin`, `math.cos`, `math.atan` | As in Lua. |
| `math.pi`, `math.huge` | Constants. |
| `round(x)` | Rounds to a whole number. |
| `clamp(x, lo, hi)` | Keeps `x` between `lo` and `hi`. |
| `lerp(a, b, t)` | The value `t` of the way from `a` to `b`. |
| `upper(s)`, `lower(s)` | Uppercase, lowercase. |
| `sub(s, i, j)` | Part of a string. |
| `len(s)` | A string's length. |
| `string.format(fmt, …)` | Formatting, with `%d %i %x %X %f %F %e %E %g %G %s %%`. |
| `tostring(x)`, `tonumber(x)` | To a string, to a number. |
| `days(date)` | Days from today to a date written `YYYY-MM-DD`: 0 on the day, negative once it is past, `nil` for anything that is not a date. |
| `t(key, args)` | The component's words in the lock screen language, `args` filling in placeholders; see [Translation](#translation-t). |
| `Time.at(zone)` | The time in a time zone now; see [Runtime data](#runtime-data-time-zones). |
| `Time.format(pattern, language, zone)` | The date and time written by a pattern such as `"MM.dd"`; see [Runtime data](#runtime-data-time-format). |
| `tween(value, seconds)`, `spring(value, stiffness, damping)` | When an element's words are one such number, it counts its way to each new value; see [Motion](#motion-counting). For attributes and styles that ease, use CSS's `transition`. |

`days()` goes well with a `<date>` setting and `t()` in a countdown, the component's [tables](#translation-plurals) giving each language's words and plural forms:

```svelte
{@const left = days(Settings.day)}
<p>{left and left > 0 and t("还有 {count} 天", {count = left}) or ""}</p>
```

<a id="expressions-blocks"></a>

### Blocks

Blocks decide what is shown. A block may hold panels, elements or words.

<a id="expressions-if"></a>

#### if

```svelte
{#if Battery.percent and Battery.percent < 20}
  <p style="color: #FF6060">{Battery.percent}%</p>
{:else if Battery.percent}
  <p>{Battery.percent}%</p>
{:else}
  <p style="opacity: 0.6">No battery</p>
{/if}
```

<a id="expressions-each"></a>

#### each

`{#each list as item, position}` repeats what it holds for each item of a list, positions counted from 1. Its `{:else}` shows when the list is empty or missing.

```svelte
{#each Feed.tasks as task, i}
  <p class:done={task.done}>{i}. {task.title}</p>
{:else}
  <p style="opacity: 0.6">Nothing to do today</p>
{/each}
```

<a id="expressions-key"></a>

#### key

When the value of `{#key value}` changes, what it holds counts as new: the elements that were there go out with their `out:`, the new ones come in with their `in:`, and the CSS animations in it start again, as Svelte's `{#key}` does. While the value stays the same, so does what it holds. A flip clock plays its flip again each time a digit changes:

```svelte
{#key Time.minute}
  <span class="digit" in:rise={{ duration = 0.4 }}>{string.format("%02d", Time.minute)}</span>
{/key}
```

Two values are the same when their type and what they hold are: the number `1` and the string `"1"` are not; tables by what they hold.

<a id="expressions-const"></a>

#### const

`{@const name = expression}` names a value for what follows it in the same block:

```svelte
{@const width = (Battery.level or 0) * 4}
<span class="bar" style:width={width .. "em"}></span>
```

<a id="expressions-limits"></a>

### Limits of one evaluation

These limits keep a component from running away; a normal component comes nowhere near them:

- One evaluation takes at most 200,000 steps. Each step of an expression, each time an `{#each}` repeats, and each element and each run of words in the markup count as one. Once the steps run out, the rest is not evaluated and not shown.
- An `{#each}` repeats at most 1000 times; the items after that are not shown.
- One expression chains at most 256 operations one after another (`a + b + c + …`). Write a longer one as shorter runs, each in parentheses: `(a + b + …) + (c + d + …)`.
- A string an expression makes holds at most 4096 characters: the result of `..`, `string.format` or `t()` that would be longer is `nil`.
- The words one evaluation shows hold at most 65,536 characters together, the `content` of `::before` and `::after` included; the rest are not shown.

On the lock screen, the components shown together also share its time. Each frame works out as many of them as fit in a quarter of a second and leaves the rest to the frames after it, so that the screen keeps answering a key or a click. When they cannot keep up for five seconds on end (dozens of placements of a component that takes long to work out and is worked out each second, say), the ones that take longest are hidden, until those left need no more than 0.8 seconds of every second; they stay hidden for as long as that lock screen is up. Previews in the settings app hide none.

The limits of CSS are in the [CSS reference](css.md).

<a id="expressions-updates"></a>

### When it is worked out again

AnimeLogon works a component out again, and draws it, when what it read the last time it was worked out changes:

- Each minute; each second if the last time read `Time.second`, the `second` of a `Time.at(…)`, or wrote seconds with `Time.format(…)`.
- Each second while music plays, if the last time read where playback is.
- When the battery, what plays, the volume, the brightness, the wallpaper's sound, the network or the keyboard the last time read changes; when its Feed or its store changes.
- When a reading of how busy the machine is (`System.cpu` and the rest) the last time read moves, at most each second. Each second if it read `System.uptime`, which is as of each evaluation; `System.restart` only when it changes itself.
- When the cover, the account picture, notifications (looked at every few seconds), the calendar (each minute) or focus (every two seconds) the last time read change.

Only what was read counts: `Time.second` read only while a setting is on does not work the component out each second while the setting is off, and neither does an `{#if}` branch not taken nor the right side of an `and` not evaluated. `Time`, a `Time.at(…)`, `System` and the rest used whole as a value (`{@const t = Time}`, `{#each Time as x}`, `Time[k]` with a key worked out) count as reading all their fields.

How busy the machine is, the network and the keyboard are read only while a component on the screen may read them, and not the first for a component that reads only `System.restart` or `System.uptime`; the cover, the account picture, notifications, the calendar and focus only while a component of a theme in use may read them.

<a id="motion"></a>

## Motion

Format 2 elements can move on their own. The lock screen draws them as they move, no faster than the components' frame rate; the app's previews show one moment, still.

<a id="motion-enter"></a>

### Entrance

When the lock screen appears, each panel comes in as its `enter`, `enter-delay` and `enter-duration` say; see [Markup and styles](#markup-panel). Declare the ready-made `<animation/>` group in `<settings>` and name it in the panel's `extend`, and the person can change all three under Entrance in the theme editor; see [Settings](#settings-ready-made).

The person can also delay any panel's entrance (the panel's `delay`): until the delay is over nothing of the panel shows, and then it comes in as those three say, and its CSS animations start then. See [Where the person puts it](#markup-placement).

<a id="motion-transition"></a>

### Transitions

CSS's `transition` eases a property to its new value when it changes, instead of jumping there. The value may change by an expression, or by a state such as `:hover` or `:active`:

```svelte
<span class="track"><span class="fill" style:width={(Battery.level or 0) * 100 .. "%"}></span></span>

<style>
  .fill { display: block; height: 100%; background: #FFFFFF; transition: width 0.8s ease-out; }
</style>
```

- What can ease is in the [CSS reference](css.md): lengths, colours, opacity, transforms, shadows and more.
- When the component first shows, it shows its values as they are, without easing to them.
- A transition's duration, delay and timing function are as in CSS.

<a id="motion-keyframes"></a>

### Keyframes

Write keyframes with `@keyframes` in `<style>`, and play them with `animation`:

```svelte
<span class="dot"></span>

<style>
  .dot { display: inline-block; width: 0.2em; height: 0.2em; border-radius: 50%; background: #FF6060;
         animation: breathe 2.4s ease-in-out infinite; }
  @keyframes breathe { 0% { opacity: 1 } 50% { opacity: 0.25 } 100% { opacity: 1 } }
</style>
```

An animation's name, duration, timing function, delay, count, direction, fill mode and play state are as in CSS. It starts when the element is first drawn; `animation-play-state: paused` holds it at the frame it is on.

<a id="motion-transitions"></a>

### Appearing and disappearing

An element a block shows or hides can play a transition as it does:

- `transition:fade`: the same effect both ways.
- `in:rise`, `out:zoom`: one effect coming in, another going out.
- The effects are `fade`, `rise` (rising as it fades in, sinking as it fades out) and `zoom` (growing or shrinking as it fades).
- Their duration and delay are written `transition:fade={{ duration = 0.5, delay = 0.1 }}`, 0.3 and 0 seconds by default.

```svelte
{#if Media.state == "playing"}
  <p transition:rise>{Media.title}</p>
{/if}
```

Transitions play only for changes after the component first shows; when the lock screen appears, panels come in by their entrance. An element going out keeps its place until it is gone.

To play a transition again each time a value changes (a flip clock's digit, say), put the element in `{#key value}`: when the value changes, the element that was there goes out and a new one comes in; see [Blocks](#expressions-key). The two are there together while they do, so lay them over each other with `position: absolute`.

<a id="motion-counting"></a>

### Counting

When an element's words are a single number written as `tween(value, seconds)` or `spring(value, stiffness, damping)`, the number counts its way to each new value, with as many decimals as the value has:

```svelte
<p>{tween(Battery.percent, 1)}%</p>
```

`tween` takes 0.3 seconds by default, fast at first and slower at the end; `spring`'s stiffness and damping are 0.15 and 0.8 by default. The first value shows at once.

<a id="motion-marquee"></a>

### Scrolling words

`text-overflow: -al-marquee` scrolls words wider than their box round in it, pausing where they begin; words that fit do not scroll. `-al-marquee-speed` says how fast, as a length a second.

```css
.title { max-width: 9rem; white-space: nowrap; overflow: hidden; text-overflow: -al-marquee; -al-marquee-speed: 2em; }
```

<a id="motion-cost"></a>

### What motion costs

Motion that changes only `transform`, `translate`, `rotate`, `scale`, `transform-origin` and `opacity` costs least: the lock screen draws an element moving that way once, apart, and then only moves and fades it as it puts each frame together, without laying out and drawing the whole panel again. Transitions, keyframes and the effects for appearing and disappearing all work this way.

In these cases the whole panel is laid out and drawn again for every frame of the motion:

- The motion changes another property, such as a width, a colour or the words.
- What moves is the panel's top-level `<div>`, an element in a line of words (an inline block, say), or an element in another element that moves.
- The element that moves has a `filter` or `mix-blend-mode` of its own, or an element around it has an `opacity`, `filter`, `mix-blend-mode`, `overflow` clipping or `background-clip: text`.
- The element that moves holds scrolling words, a spectrum, an animated image or a `backdrop-filter`.
- What fades is an `<svg>`, a `<chart>`, a slider, or an `<img>` with a background, border or shadow.

A flip clock's digits, for example: write them as block elements laid over each other with `position: absolute`, and flip them with `in:` and `out:`, or with keyframes that change only transforms and opacity.

<a id="motion-paused"></a>

### Energy saver

Under Settings › Performance, the person may set the components' Frame rate in Energy saver to Pause animation. `<meta paused>` says what the component does then:

| `paused` | When the components' frame rate in energy saver is Pause animation |
|---|---|
| `none` (the default) | It does not pause, and keeps the components' frame rate for the power source. For a clock and anything else that should keep up. |
| `pause` | The whole component holds still. For a spectrum, a decoration, anything that can stop. |
| `use-battery-fps` | It takes the components' frame rate On battery instead. |

<a id="interaction"></a>

## Buttons, sliders and keys

<a id="interaction-button"></a>

### button

A `<button>` makes its box something to press on the lock screen. It holds words and inline elements, has no system button look, is `display: inline-block` by default, and looks as CSS says.

```svelte
<button on:click={Component.nextPage()}>{Component.page == 1 and Time.text or Time.dayname}</button>

<style>
  button { opacity: 0.8; transition: opacity 0.15s, scale 0.1s; }
  button:hover { opacity: 1; }
  button:active { scale: 0.92; }
</style>
```

| Event | When |
|---|---|
| `on:click` | Pressed with the left mouse button, a pen or a finger, and let go over the button. |
| `on:longpress` | Held down for 0.6 seconds. Letting go then does not also click it. |
| `on:wheel-up`, `on:wheel-down` | The mouse wheel turns over the button. |

A button has at least one event. Each is a call of:

- a [built-in method](#interaction-methods), such as `{Media.toggle()}`;
- a function of the interface script, such as `{turn(1)}`; see [The interface script](#frontend);
- a function of the background script, such as `{Service.finish(i)}`; see [The background script](#backend-calls).

The arguments are the values as the component shows them when it is pressed, and may be expressions. A button holds no buttons or sliders.

**States.** In the sheet, `:hover` applies while the mouse is over the button, `:active` while it is held down, and `:state(pending)` while its call of the background script waits for an answer. The elements in a button can follow its state through descendant selectors, such as `button:active .icon { color: #FF6060; }`. With `transition`, a state's changes ease there and back.

**Sound.** `sound="assets/click.m4a"` plays each time the button does what it does; see [Sounds](#interaction-sound).

**Waking.** A press anywhere else wakes the lock screen, as it always has; the right and middle buttons currently do too. A pen or finger that swipes up from near the bottom edge wakes it even when it starts on a button. With the screen dark, the first press only lights it. A component that fills the screen with buttons should have one that wakes it (`{Screen.wake()}`). When the person turns off Settings › Components › Interactive lock screen content, every press wakes the lock screen.

<a id="interaction-pointer"></a>

### Pointer events

Not only buttons: as on a web page, any element drawn as a box of its own answers the pointer, that is `div`, `p`, `span`, `b`, `strong`, `i`, `em`, `s`, `small`, `img`, `button`, `svg`, `spectrum` and `chart`, the panel itself included.

| Event | When |
|---|---|
| `on:pointerdown` | Pressed on the element with the left mouse button, a pen or a finger. |
| `on:pointerup` | Let go. It always goes to the element that was pressed, even when the pointer has moved off it. |
| `on:pointerenter` | The pointer comes into the element's box. |
| `on:pointerleave` | The pointer leaves the element's box. |

```svelte
<meta format="2" name="Date on hover" pages="2"/>

<div anchor="bottom-right" size="6" class="card"
     on:pointerenter={Component.setPage(2)} on:pointerleave={Component.setPage(1)}>
  {Component.page == 1 and Time.text or Time.date}
</div>

<style>
  .card { padding: 0.3em 0.6em; border-radius: 0.4em; transition: background-color 0.2s; }
  .card:hover { background-color: rgba(255, 255, 255, 0.15); }
</style>
```

- An event's value is what a button's is: a built-in method, a function of the interface script or `Service.name(…)`. A script's function is given one more argument after the ones written: where the pointer is on the element, `{ x = …, y = … }`, measured on the element's own box, 0, 0 at its top left and 1, 1 at its bottom right, below 0 or above 1 outside it.
- An element with `on:pointerdown` or `on:pointerup` is pressed: a press on it does not wake the lock screen. One with only `on:pointerenter` and `on:pointerleave` takes no presses, and a press on it wakes the lock screen as anywhere else.
- Entering and leaving are as on the web: every element with pointer events under the pointer counts as under it, so a card does not leave when the pointer moves onto a button in it. When both happen at once, the leave comes first.
- In the sheet, `:hover` and `:active` apply to elements with pointer events as well.
- What a button holds is pressed as the button and takes no pointer events of its own; neither do sliders or the shapes inside an SVG drawing.
- A pen held over the screen without touching it counts as over an element but never wakes the lock screen; a finger counts only while it touches.
- There is no pointer move event and no double click. Only the main pointer counts (the left mouse button, a pen, a finger); the right and middle buttons wake the lock screen as before.
- When the person turns off Interactive lock screen content, pointer events do not fire and `Pointer` is always `nil`.

**Where the pointer is.** The markup in a panel reads `Pointer.x` and `Pointer.y`: where the pointer is on the panel's box, measured as above; on a panel the person has rotated, on its box as if it were not turned, and on a tilted one, at the point of the box seen under the pointer. `Pointer` has a value only while the pointer is over the panel, or while a press or drag that started on it goes on; otherwise it is `nil`. Markup that reads `Pointer` is worked out again as the pointer moves.

```svelte
<meta format="2" name="Glow"/>

<div anchor="center" size="8" class="pad">
  {#if Pointer}
    <span class="glow" style:left={Pointer.x * 100 .. "%"} style:top={Pointer.y * 100 .. "%"}></span>
  {/if}
  {Time.text}
</div>

<style>
  .pad { position: relative; padding: 0.5em 1em; }
  .glow {
    position: absolute; width: 3em; height: 3em; translate: -50% -50%; border-radius: 50%;
    background: radial-gradient(rgba(255, 255, 255, 0.35), transparent 70%);
  }
</style>
```

A very large panel, one filling the screen for instance, reads `Pointer` nearly all the time, but that is not a good way to make a component: it should answer the pointer only when the person points at it.

<a id="interaction-methods"></a>

### Built-in methods

| Method | What it does | Declaration it needs |
|---|---|---|
| `Screen.wake()` | Wakes the lock screen, as a key would. | — |
| `Component.nextPage()`, `Component.previousPage()` | Turns this placement's page on or back, going round. | — |
| `Component.setPage(n)` | Turns to page `n`. | — |
| `System.setVolume(v)` | Sets the system volume to `v` (0 to 1), unmuting it. | `<system allow="volume">` |
| `System.stepVolume(d)` | Turns the system volume up or down by `d` (-1 to 1), unmuting it. | `<system allow="volume">` |
| `System.toggleMute()` | Mutes the sound, or unmutes it. | `<system allow="volume">` |
| `System.setBrightness(v)`, `System.stepBrightness(d)` | Sets the built-in screen's brightness, or turns it up or down. | `<system allow="brightness">` |
| `Media.play()`, `Media.pause()`, `Media.toggle()` | Plays, pauses, or switches between them. | `play`, `pause`, `toggle` in `<media allow>` |
| `Media.next()`, `Media.previous()` | The next or previous track. | `next`, `previous` |
| `Media.seek(s)` | Moves on `s` seconds, or back when negative (-3600 to 3600). | `seek` |
| `Media.setProgress(v)`, `Media.stepProgress(d)` | Moves to `v` of the track (0 to 1), or on or back by `d`. | `progress` |
| `Wallpaper.setVolume(v)`, `Wallpaper.stepVolume(d)`, `Wallpaper.toggleMute()` | Sets the theme's background music's volume, turns it up or down, or mutes it. | — |

- A method that needs a declaration does not exist without it in `<permissions>`: in the markup it is refused at import, and called from a script it is an error on that line. See [Permissions and the install confirmation](#permissions).
- The system volume is that of the output device the signed-in person uses (when nobody is signed in, the one used last). The brightness is the built-in screen's: on a computer without one, such as a desktop with monitors, the brightness methods do nothing and `System.brightness` is `nil`.
- The media methods act on what `Media` shows: what plays through Windows' media controls in the session of the person who locked the computer. They work only on that person's lock screen, never on the sign-in screen at startup. The component shows what was asked at once, playing or paused or the new place in the track, until what plays answers a moment later.
- The background music's volume is a share of what the theme and the settings give it, never louder. It lasts as long as the lock screen is up: nothing is saved, and the next lock screen plays as the app says.
- A component cannot show another theme or hold the wallpaper still: which theme the lock screen shows is the AnimeLogon app's to say, through the person's choice and the theme rotation.
- From the interface script, each placement calls built-in methods at most 10 times a second.

<a id="interaction-pages"></a>

### Pages

`<meta pages="3">` says how many pages the component has (1 to 20). Pages belong to each placement and start at 1 each time the lock screen comes up. The markup reads `Component.page` (the page, from 1) and `Component.pages` (how many) to show each:

```svelte
<meta format="2" name="Two pages" pages="2"/>

<div anchor="top-right" size="4">
  <button on:click={Component.nextPage()}>{Component.page == 1 and Time.text or Time.date}</button>
</div>
```

For a state that should last from one lock screen to the next, use `<var>`; see [Data](#data-var).

<a id="interaction-slider"></a>

### Sliders

An `<input type="range">` is a slider to drag. Pressed anywhere along it, or dragged, it sets the value its `bind:value` names to where the pointer is; the mouse wheel over it moves the value by `step`.

```svelte
<p class="volume">
  <button class="icon" on:click={System.toggleMute()}>{System.mute and "\u{E74F}" or "\u{E767}"}</button>
  <input type="range" bind:value={System.volume} class:muted={System.mute}>
</p>

<style>
  .volume { display: flex; align-items: center; gap: 0.35em; }
  .icon { font-family: "Segoe Fluent Icons"; font-size: 0.6em; }
  input { width: 5em; height: 0.1em; background: rgba(255, 255, 255, 0.3); accent-color: #FFFFFF; }
  input.muted { opacity: 0.4; }
</style>
```

| `bind:value` | What it sets | Declaration it needs |
|---|---|---|
| `{System.volume}` | The system volume, unmuting it. | `<system allow="volume">` |
| `{System.brightness}` | The built-in screen's brightness. | `<system allow="brightness">` |
| `{Media.progress}` | Where the track is: dragged, it moves there once the drag rests. Empty for a track of no known length. | `<media allow="progress">` |
| `{Wallpaper.volume}` | The theme's background music for as long as the lock screen is up, unmuting it. Empty when there is none. | — |
| `{name}` | A variable of the interface script, from 0 to 1. | — |

`step` is how far the wheel moves it, as a share of its length, 0.02 by default. A slider's look is CSS:

- `width` and `height` are the track's length and thickness, and `background` its colour; without a background, the track is drawn in `color` at 25% opacity.
- `accent-color` colours the part dragged and the knob, `color` by default. The knob is 2.5 times as wide as the track is thick.
- With `appearance: none` a slider draws nothing and keeps only where it is dragged, for other elements to show it, such as one as wide as `System.volume` says.
- The slider is empty while its value is not known. Turned with `rotate`, it is dragged along where it is drawn: `rotate: -90deg` stands it up, empty at the bottom.
- However thin it is drawn, it can be pressed within a box at least 0.6 em tall.
- The volume and media keys never wake the lock screen: Windows does what they say, and a component reading `System.volume` shows the change.

<a id="interaction-keys"></a>

### Keys

Very few components should take a key, such as one that shows more when space is pressed. Nearly every component should use a button instead, which has none of the limits below.

Keys are declared in `<permissions>`:

```svelte
<permissions>
  <keys key="space" action={Component.nextPage()} description="Space shows the details"/>
</permissions>
```

- `key` is one key: `a` to `z`, `0` to `9` (the row above the letters), `space`, `enter`, `tab`, `backspace`, `delete`, `insert`, `home`, `end`, `pageup`, `pagedown`, `up`, `down`, `left`, `right`, `f1` to `f24`. Esc, F11 and Fn always wake the lock screen and cannot be taken; nor can the volume and media keys.
- `action` is as a button's event: a built-in method, a function of the interface script, or `Service.name(…)`.
- `description` says what it is for. The install confirmation keeps it behind a ⋯ button beside the key.
- A component takes at most 8 keys, each once.

**Each time the lock screen comes up, only one key press in all goes to a component.** After that every key wakes the lock screen as it always has, a key a component takes too. The press that went to the component is not typed into the password box. A key pressed with Ctrl, Alt or a Windows key held is always Windows'; with the screen dark, the first key only lights it. When components take the same key, it goes to the one placed first in the primary display's theme. AnimeLogon does not promise that a key reaches a component; with Interactive lock screen content off, no component takes any key.

<a id="interaction-sound"></a>

### Sounds

A component can play short sounds: a click when a button is pressed, a chime on the hour, a reminder. They play only once the person turns on Component sounds under Settings › Sound (it is off by default), and never while the screen is off or once the lock screen is woken.

- A button's `sound="assets/click.m4a"` plays each time the button does what it does.
- `<sound src="assets/chime.m4a"/>`, in a panel or an element in it, plays as it comes into the component: inside an `{#if}`, each time the condition turns true. One already there when the lock screen comes up does not play. `volume` is 0 to 1, 1 by default, under the volume the person gives component sounds.

```svelte
<div anchor="bottom-left" size="7">
  {#if Time.minute == 0}
    <sound src="assets/chime.m4a" volume="0.8"/>
  {/if}
  <button on:click={Component.nextPage()} sound="assets/click.m4a">{Component.page == 1 and Time.text or Time.date}</button>
</div>
```

- A sound is a `.wav`, `.mp3`, `.m4a`, `.aac`, `.flac` or `.wma` file in `assets/`, named outright, at most 10 seconds long. The import decodes it with Windows' own decoders and refuses one it cannot decode.
- Sounds play over the background music, at most four at once; the same sound does not start again within 80 milliseconds of its start.

<a id="settings"></a>

## Settings

`<settings>` declares what the person can adjust for each placement of the component in the theme editor. It is laid out as the component's page is: what the file nests is what the page shows.

Where a panel is and how large need no declaration; the theme editor always offers them. See [Markup and styles](#markup-placement).

<a id="settings-structure"></a>

### Structure

| Written | On the component's page |
|---|---|
| straight in `<settings>` | the first card, Appearance |
| in a `<toggle>` | under that switch, while it is on (or off, for those written `while="off"`) |
| in an `<option>` of a `<choice>` | under that choice, while the option is chosen |
| a `<group>` in `<settings>` | a card of its own, titled by the group's `label` |
| a ready-made group in `<settings>` | a card of its own; `<animation/>` is the Entrance card |
| in `<properties>` | the Properties card: each group and ready-made group in it is a row that opens to a page of its own |

```svelte
<settings>
  <font id="font" label="Font"/>
  <color id="color" label="Color" default="#FFFFFF"/>
  <toggle id="shade" label="Shade" default="true">
    <number id="strength" label="Opacity" default="0.22" min="0" max="1" step="0.01" unit="percent"/>
  </toggle>

  <group id="content" label="Content">
    <toggle id="date" label="Date" default="true"/>
  </group>

  <animation/>

  <properties>
    <group id="date" label="Date" toggle={Settings.content.date}>
      <color id="color" label="Color" default={Settings.color}/>
      <number id="size" label="Relative size" default="0.36" min="0.05" max="2" step="0.01" unit="times"/>
    </group>
    <shadow blur="0.08" opacity="0.3" y="0.02"/>
  </properties>
</settings>

<div anchor="top" size="10" extend="animation shadow" class="clock"
     style="--shade: {Settings.shade and Settings.strength or 0}">
  <p style:font-family={Settings.font ~= "" and ('"' .. Settings.font .. '"') or nil} style:color={Settings.color}>{Time.text}</p>
  {#if Settings.content.date}
    <p style:color={Settings.date.color} style:font-size={Settings.date.size .. "em"}>{Time.date}</p>
  {/if}
</div>

<style>
  .clock { padding: 0.3em 0.5em; border-radius: 0.35em; background: rgba(0, 0, 0, var(--shade)); }
</style>
```

Settings reach styles through expressions: `style:property={…}` sets one property, and `style="--name: {…}"` gives the sheet a CSS variable; see [Markup and styles](#markup-styles).

<a id="settings-kinds"></a>

### Kinds of setting

| Element | Value in expressions | Attributes |
|---|---|---|
| `<number>` | a number | `min`, `max`, `step`: without them the slider goes from 0 to 100 in steps of 1, so write all three, such as `min="0" max="1" step="0.01"`; `unit`, `zero` (below) |
| `<toggle>` | `true` or `false` | children: the settings shown under it |
| `<choice>` | the chosen `<option>`'s `value`; with `from` and none chosen, `nil` | `<option value="…" label="…"/>` children, each of which may hold settings shown while it is chosen; `from` (see [Options from the Component data page](#settings-options-from-feed)) |
| `<color>` | `"#RRGGBB"` or `"#RRGGBBAA"` | |
| `<colors>` | color stops, such as `"#8FD3FF 0%, #F3A6FF 100%"` (1 to 8); two at the same place, as in `"#FF4D8D 50%, #35C4FF 50%"`, make a sharp edge there, and a list of only such edges is bands. The page shows an editor for gradients and bands | `default` is required |
| `<date>` | `"YYYY-MM-DD"`; the page shows a date picker | `default` is required |
| `<text>` | a string of at most `max` characters (1 to 128) | `max` |
| `<font>` | a font family, `""` for the default; an imported font file is named by its SHA-256, so CSS takes the value in quotes: `style:font-family={Settings.font ~= "" and ('"' .. Settings.font .. '"') or nil}` | |
| `<place>` | a table `{lat, lon, id, name, names, tz}`; see [Places](#settings-places); the page shows a city search box | `default` is required, such as `"31.23,121.47"` |
| `<picture>` | a picture the person chooses from their own computer, as a [picture from data](#graphics-image) for an `<img>`'s `src` or a CSS background image's `url()`: `"file#<64 hex digits>"` while one is chosen, `nil` while none is; the page shows a thumbnail with buttons to choose and remove one | no `default`: write `src={Settings.photo or "assets/frame.png"}` to show an asset while none is chosen |

A `<picture>` keeps the id of the picture AnimeLogon keeps for it: the settings app decodes the file the person chooses (its first frame, turned upright by its EXIF orientation, its transparency kept, its longer side at most 2048 pixels) and the lock screen draws those pixels. Neither your markup nor your scripts ever see the picture itself, only the string; a `<fetch>` may not name a `<picture>`. While none is chosen it is `nil` on the lock screen, at startup, in the lock-screen preview and on the theme library's pictures; the component library and the preview on the theme page show a sample picture there (a sky over hills, drawn by AnimeLogon), so that the component can be seen and placed before a picture is chosen. Write `{#if Settings.photo}` around what needs one.

```svelte
<settings>
  <picture id="photo" label="Photo"/>
</settings>

{#if Settings.photo}
  <div anchor="center" size="12">
    <img src={Settings.photo} style="width: 4em; height: 3em; object-fit: cover; border-radius: 0.3em"/>
  </div>
{/if}
```

A `<number>` may say how the page shows it, without changing the value the markup reads:

| `unit` | The page shows |
|---|---|
| `percent` | a share from 0 to 1 as a whole percentage (0.35 as 35%) |
| `em`, `seconds`, `hz` (whole hertz), `degrees`, `times` | the number followed by its unit |
| `weight` | a font's named weights (Regular, Semibold…), for a value from 100 to 900 |
| none | a plain number |

`zero="none"` has the page say None at 0, for a setting whose 0 turns something off, such as `<number id="flow" unit="seconds" zero="none"/>`.

<a id="settings-common"></a>

### What every setting has

Every setting has:

- `id`: a lowercase letter, then lowercase letters, digits and `_`, at most 32 characters.
- `label`: its name on the page.
- `detail`: words that explain it, if needed.
- `default`: its default value (all but a `<picture>`, which has none).

Write `label` and `detail` in the component's source language; other languages take theirs from the string tables, see [Translation](#translation).

**A default that follows another setting.** `default={Settings.color}` (or `{Settings.group.id}`) makes a setting follow another setting of the same kind: until the person sets it, it has that setting's value, and putting it back to its default makes it follow again. So a date's color can follow the component's color and still be set apart. Settings may follow in chains, but never in a loop.

<a id="settings-keys"></a>

### Keys and reading

- A setting at the top level is read as `Settings.<id>` and kept for the placement under `<id>`.
- A setting in a group is read as `Settings.<group>.<id>` and kept under `<group>.<id>`, so each group may have its own `color` or `size`.
- Top-level settings and groups share one set of names; groups hold settings, never other groups. A group's `id` is never `p` and a number (those name panels).

**Settings under a switch.** The settings in a `<toggle>` show while it is on; those written `while="off"` while it is off. They are read as any setting at their level is. A toggle in a toggle holds no settings.

**Settings under an option.** The settings in an `<option>` of a `<choice>` show under that choice while the option is chosen. They are written as a switch's are, without `while`, and read as any setting at their level is; the markup reads them whichever option is chosen. A setting is written in one option only: one that several options use is written after the `<choice>`. Settings in an option hold no settings of their own, and neither do the options of a `<choice>` written in a switch or an option.

```svelte
<choice id="look" label="Style" default="solid">
  <option value="solid" label="Solid"/>
  <option value="outline" label="Outline">
    <number id="stroke" label="Outline width" default="0.025" min="0.005" max="0.1" step="0.005" unit="em"/>
  </option>
  <option value="gradient" label="Gradient">
    <colors id="gradient" label="Gradient" default="#FFD6A5 0%, #C6B9FF 100%"/>
  </option>
</choice>
```

**Groups.** `<group id="…" label="…">` holds settings. `toggle={Settings…}` names the switch the group's row (or card) carries, which usually also decides in the markup whether that part is drawn.

**Properties.** `<properties>` is written at most once, straight in `<settings>`: it is the Properties card. Nothing requires it, but by convention the ready-made groups other than `<animation/>` go in it, so that every component offers them in the same place. `parser` notes a ready-made group written outside it.

At most 320 settings (those in groups and ready-made groups included; 256 in AnimeLogon 1.2 and earlier) and 32 groups.

**Settings and data.** A setting belongs to one placement in one theme. What should be the same whichever theme or screen the component is placed in, such as a list of tasks or a home town, belongs on the Component data page instead; see [Data](#data). One `id` is never both a setting and a Feed module.

<a id="settings-options-from-feed"></a>

### Options from the Component data page

A `<choice>` may take further options from what is on the Component data page with `from`:

- `from={Feed.<id>}`: a list of words, each an option;
- `from={Feed.<id>.<field>}`: a list of records, each item's field an option.

The theme editor offers them as the data is when it is opened, at most 64. With none chosen, the setting is `nil`. So the person can keep several lists on the Component data page, and each placement shows one:

```svelte
<settings>
  <choice id="list" label="List shown" from={Feed.lists.name}/>
</settings>
<feed>
  <list id="lists" label="Lists">
    <text id="name" label="Name" required="true"/>
  </list>
</feed>
```

<a id="settings-places"></a>

### Places

A `<place>` is a place, as a setting or as a module of the [Component data page](#data). In the settings app the person types a city's name and picks it from the results shown as they type, or types a latitude and a longitude, such as `31.23, 121.47`. The cities that can be found are those of 15,000 people or more and the seats of government, about 40,000, by the start of their Simplified Chinese, Traditional Chinese, Japanese or English names; finding them needs no network. The place data is from [GeoNames](https://www.geonames.org/), used under CC BY 4.0.

```svelte
<settings>
  <place id="city" label="City" default="35.68,139.69"/>
</settings>

<div anchor="top-right" size="4">
  <p>{Settings.city.name}</p>
  <p>{Settings.city.tz}</p>
</div>
```

A place's value is a table:

| Field | Value |
|---|---|
| `lat`, `lon` | its latitude and longitude |
| `name` | its name in the lock screen language, such as `"Tokyo"` |
| `names` | its four names: `names["zh-Hans"]`, `names["zh-Hant"]`, `names.ja`, `names.en`. A language it has no name in has its English name |
| `tz` | its IANA time zone, such as `"Asia/Tokyo"` |
| `id` | a setting's only: `"latitude,longitude"` |

- A place given as coordinates (typed by the person, or in a `default` or a `sample`) takes the `name`, `names` and `tz` of the nearest city. Where cities with more people are within 5 km of the nearest one, it takes the one with the most.
- Where the lock screen language is other than Simplified Chinese, Traditional Chinese or Japanese, `name` is the English name.
- A name the person gives a place on the Component data page (such as "Home") stays as given, whatever the lock screen language.
- A theme keeps only `"latitude,longitude"` for a setting. The Component data page keeps a place as `{lat, lon, name, tz, names}`, `name` in the app's language when it was chosen; a background script reads what is kept, and the markup and the interface script read `name` in the lock screen language.
- In a `<fetch>`'s address, a setting's place is written as `.lat`, `.lon` or `.id`, and a Component data page's as `.lat`, `.lon` or `.name`; see [Network](#network).

<a id="settings-ready-made"></a>

### Ready-made groups

A ready-made group is a group whose settings AnimeLogon fixes, so that it knows how to draw with them: an element that names it in `extend` is drawn with its values, without any CSS for them. AnimeLogon names its settings on the page, in the person's own language.

Here is a whole component. The time and the date each have a page of text settings, the date can be turned off, and the background, the shadow and a gradient can be adjusted under Properties:

```svelte
<meta format="2" name="Time and date" category="time"/>

<settings>
  <font id="font" label="Font"/>
  <color id="color" label="Color" default="#FFFFFF"/>
  <properties>
    <textstyle id="time" label="Time" font={Settings.font} color={Settings.color} weight="600" figures="tabular"/>
    <textstyle id="date" label="Date" show="true" font={Settings.font} color={Settings.color} size="0.36" opacity="0.8"/>
    <texteffects/>
    <backdrop/>
    <shadow blur="0.08" opacity="0.3" y="0.02"/>
  </properties>
</settings>

<div anchor="top" size="10" extend="texteffects backdrop shadow">
  <p extend="time">{Time.text}</p>
  <p extend="date">{Time.date}</p>
</div>
```

The attributes of a ready-made group are its settings' defaults, written out or following another setting (`color={Settings.color}`). Its `id` is its tag unless it gives another, and its `label` the page's own name for it unless it gives one; only `<textstyle>` must give both. Its values are read as any group's, with `_` in an expression where the attribute has `-`: `Settings.shadow.opacity`, `Settings.backdrop.padding_x`.

| Element | Its settings, with their defaults | On an element that names it |
|---|---|---|
| `<textstyle>` | see [Text styles](#settings-textstyle) | The font, size, color and the rest of one text. |
| `<animation/>` | `effect` (`fade`, `rise`, `zoom` or `none`; `fade`), `delay` (0 to 5 seconds; 0), `duration` (0 to 3 seconds; 0.4) | How the panel comes in: its `enter`, `enter-delay` and `enter-duration`. In the theme editor's Entrance card, Delay is the panel's `delay` (see [Where the person puts it](#markup-placement)); this group's `delay`, the component's own wait, is not listed beside it unless the person changed it before. |
| `<shadow/>` | `opacity` (0.3), `blur` (0.1 em), `x` (0), `y` (0), `color` (`#000000`) | A shadow of all the panel draws, following the outlines of its words and graphics. |
| `<glow/>` | `strength` (1), `radius` (0.3 em), `softness` (0.5), `spread` (0 em), `whiten` (0), `tint` (`own` or `color`; `own`), `color` (`#FFFFFF`) | Light round all it draws; see [Glow](#settings-glow). |
| `<reflection/>` | `edge` (`none`, `bottom`, `top`, `left` or `right`; `none`), `turn` (`false`), `opacity` (0.4), `length` (0.6), `gap` (0.05 em), `angle` (0), `perspective` (1), `skew` (0), `blur` (0 em) | The panel mirrored beyond one edge; see [Reflection](#settings-reflection). |
| `<backdrop/>` | see [Background plate](#settings-backdrop) | A glow behind what it holds, or a plate round it. |
| `<texteffects/>` | see [Text effects](#settings-texteffects) | An outline, a glow and a gradient for all the words in it. |
| `<blend/>` | `mode` (`normal`, `overlay`, `soft-light`, `screen`, `multiply` or `difference`; `normal`) | How the panel is laid over the wallpaper: its `mix-blend-mode`. |
| `<datetime/>` | see [Date and language](#settings-datetime) | Named by no element: it is for the whole component. |

**The component's own CSS wins.** What a ready-made group gives is below the style sheet and the element's `style`. For an element that differs from its text style in one thing, write that one thing: `<p extend="date" style="font-weight: 700">`.

**The version they need.** AnimeLogon 1.2 and earlier do not import a component, or a theme package with one, that uses any of these: `<textstyle>`; the newer attributes of `<backdrop>`, such as `fill`, `outline`, `drop`, `toggle` and `without`, or settings written in it; `gradient` and its attributes on `<texteffects>`; `<glow/>`; `<blend/>`; `<datetime/>`; `Time.format()`; `extend` on an element other than a panel; `extend:<id>`; more than 256 settings. A component that writes `<backdrop/>` and `<texteffects/>` with the attributes they had before works there as ever, without the newer settings.

AnimeLogon 1.3 and earlier do not import one with: `fill="liquid"` and its attributes; `around="element"`; `<option>` in a `<backdrop>`; materials named in `sheen`; a `toggle` that compares a choice (`{Settings.look == "card"}`).

**Without ready-made groups.** A component may also write a group of its own and put its values into the panel's attributes or styles: in place of `<animation/>`, settings of its own for how it comes in, put into the panel's `enter`, `enter-delay` and `enter-duration`.

<a id="settings-textstyle"></a>

### Text styles

`<textstyle id="…" label="…">` holds all the settings for how one text looks. Write one for each text of the component that is to be adjusted on its own, each with an `id` and a `label`; several elements may name the same one.

| Attribute | Values | Default | Description |
|---|---|---|---|
| `font` | a font family | the component's default font | The font. |
| `weight` | 100 to 900 | `400` | The font's weight. |
| `size` | 0.05 to 2 | `1` | The font size, relative to the panel's. |
| `color` | a color | `#FFFFFF` | The color. |
| `opacity` | 0 to 1 | `1` | The opacity. |
| `tracking` | -0.2 to 0.5 | `0` | The space between letters, relative to this text's font size. |
| `rise` | -0.5 to 0.5 | `0` | How far it is raised in its line, or lowered when negative, relative to the panel's font size. |
| `max` | 0 to 30 | `0` | The most it may be wide, relative to the panel's font size. Longer text stays on one line and is cut short with an ellipsis; 0 is no limit. |
| `figures` | `proportional` `tabular` | `proportional` | The width of digits; with `tabular` it stays the same as a number changes. |
| `style` | `normal` `italic` | `normal` | Upright or italic. |
| `case` | `none` `upper` `lower` | `none` | Capitals or small letters, for Latin letters. |

A few more say what the page offers:

| Attribute | Description |
|---|---|
| `show="true"` or `show="false"` | Gives the text a switch, Show, and says whether it is on to begin with. While it is off, the elements that name the style are not there, as if written in an `{#if}`. Read as `Settings.<id>.show`. |
| `toggle={Settings…}` | Shows a switch there is already on the text's row. Whether the text is shown is still for the markup to say. Not together with `show`. |
| `without="max case"` | Settings not offered, apart by spaces. They are not on the page and have no key. One whose attribute is written keeps that value, which may follow another setting; for one whose attribute is not, the element keeps what its own CSS gives. |

**Declaring a setting again.** A setting written in the `<textstyle>` with the name of one of these attributes takes the place of the ready-made one, to change its range, its name or its options. It must be of the same kind.

**Settings of your own.** Any other setting written in the `<textstyle>` comes after the ready-made ones, for the component's own use.

```svelte
<settings>
  <properties>
    <textstyle id="quote" label="Quote" weight="300" without="rise case">
      <number id="size" label="Relative size" default="3" min="0.2" max="8" step="0.1" unit="times"/>
      <number id="gap" label="Space above" default="0.2" min="0" max="2" step="0.01" unit="em"/>
    </textstyle>
  </properties>
</settings>

<div anchor="center" size="4">
  <p extend="quote" style="margin-top: {Settings.quote.gap}rem">…</p>
</div>
```

<a id="settings-texteffects"></a>

### Text effects

`<texteffects/>` applies to all the words in the element that names it. As a rule the panel names it, and any component with words can offer it.

| Attribute | Default | Description |
|---|---|---|
| `outline`, `outline-color`, `outline-opacity` | `0`, `#000000`, `1` | The outline's width (0 to 0.5 em), color and opacity. |
| `glow`, `glow-color`, `glow-opacity` | `0`, `#FFFFFF`, `0.8` | How far the glow reaches (0 to 1 em), its color and opacity. |
| `gradient` | `false` | Whether a gradient takes the place of the text's color. |
| `gradient-colors`, `gradient-angle` | `#8FD3FF 0%, #C6B9FF 50%, #F3A6FF 100%`, `90` | The gradient's stops and angle; 0 degrees runs from bottom to top, 90 from left to right. |
| `gradient-span` | `text` | `text`: each text has a gradient of its own; `panel`: all the words in the element that names `<texteffects/>` share one. |

- A text is an element that names a `<textstyle>`; without one, the block the words are written in.
- Words whose own CSS sets `-webkit-text-stroke` or `text-shadow` keep their own outline or glow.
- The gradient takes the place of the text's color. An element that names a `<textstyle>` and whose own CSS sets `color` as well keeps that color, such as an "overdue" in the accent color; so does a part of a text that is given a `color` of its own. The `currentColor` that graphics and borders use is not affected.

<a id="settings-backdrop"></a>

### Background plate

`<backdrop/>` draws a glow or a plate behind the element that names it. Its opacity is 0 by default, so a component that writes `<backdrop/>` shows no background until the person turns it up.

| Attribute | Values | Default | Description |
|---|---|---|---|
| `opacity` | 0 to 1 | `0` | The opacity of all of it. |
| `shape` | `glow` `plate` | `glow` | A glow that fades out all round, or a plate with round corners. All that follows but `color` is for a plate. |
| `fill` | see below | `color` | What the plate is made of, its material. |
| `color` | a color | `#000000` | The base color, and the glow's. |
| `radius` | 0 to 2 | `0.35` | Its corners (em). |
| `padding-x`, `padding-y` | 0 to 3 | `0.6`, `0.4` | From the content to the plate's edge (em). The plate takes no room and moves nothing. |
| `blur` | 0 to 2 | `0` | Blurs what is under the plate (em). |
| `saturation` | 1 to 3 | `1.6` | How vivid what is blurred is, with `acrylic`, `clear`, `liquid` and `light`. |
| `outline` | 0 to 1 | `0` | How strong the line round the plate's edge is. |
| `outline-color`, `outline-width` | a color, 0.005 to 0.3 | `#FFFFFF`, `0.0625` | That line's color and thickness (em). |
| `outline-glow` | 0 to 2 | `0` | How far that line glows outward (em). |
| `drop` | 0 to 1 | `0` | How dark the shadow under the plate is. |

| `fill` | The plate | Settings shown while it is chosen |
|---|---|---|
| `acrylic` | What is under it, blurred, with the base color over it | `tint`: how strong the base color is, `0.4` by default |
| `clear` | Glass that is almost transparent | |
| `liquid` | Thick clear glass whose edge bends what is under it, the outline drawn as light on that edge | `refraction`: how far it bends, 0 to 2; `bevel`: how wide the edge is, 0.2 to 3; `1` for both is the usual amount. `dispersion`: how far apart the colors are at the edge, 0 to 1, `0.3` by default. `glass-tint`: how strong the base color is, `0.3` by default |
| `light` | Milky glass | `ink`: the color of dark text on it, `#16181D` by default; see `recolors` below |
| `color` | The base color | |
| `gradient` | A gradient | `colors`, `angle`: its stops and its angle, `135` degrees by default |
| `picture` | A picture the person chooses | `picture`: the picture; `picture-blur`, `picture-dim`: its blur (em) and brightness, `0` and `1` by default. The base color until one is chosen |

`acrylic`, `clear` and `light` need a `blur`; `liquid` bends what is under it without one, and takes a tenth of it, so that it stays clear. Its bevel and the light on it are as wide on every plate of a display, whatever the component's size, and smaller on a plate too small for them; `outline-width` makes that light wider or narrower. `<backdrop opacity="1" shape="plate" fill="acrylic" color="#101218" blur="1" outline="0.14" drop="0.3"/>` is the card of the built-in components.

**The theme's material.** A theme may have a material for the plates of all its components (**Theme material** in the settings app, [`<material>`](theme-package.md) in a theme package). A plate takes it in place of the component's default `fill` while nobody has chosen a material for that plate; its color, blur and other settings stay its own. Only a ready-made `fill` takes it, and only a `shape` of `plate`: a glow, a `fill` the component declares again and one left out with `without` stay as they are. `Settings.backdrop.fill` reads as the material drawn.

`toggle`, `without`, declaring a setting again and settings of your own work as in a [text style](#settings-textstyle), except that there is no background while the switch `toggle` names is off. `toggle={Settings.look == "card"}` is for a background that belongs to one option of a `<choice>`: it is drawn, and its row is on the page, while that option is chosen. A `<group>` takes it too.

**A material of the component's own.** An `<option>` written in `<backdrop>` is offered after AnimeLogon's materials. AnimeLogon draws it as `color`, and the component puts its own content on the plate (`position: absolute; z-index: -1`). The settings written in it are shown while it is chosen. An `<option>` with the `value` of one of AnimeLogon's materials and no `label` only adds settings to that material:

```svelte
<backdrop opacity="1" shape="plate" fill="cover">
  <option value="cover" label="Blurred cover">
    <number id="softness" label="Softness" default="2" min="0" max="5" step="0.1" unit="em"/>
  </option>
  <option value="acrylic">
    <toggle id="grain" label="Grain" default="true"/>
  </option>
</backdrop>
```

A `<choice id="fill">` written there instead takes the place of AnimeLogon's whole list, with the options it has.

These are the author's alone and are not on the page:

| Attribute | Description |
|---|---|
| `recolors={Settings.color}` | Gives the text the `ink` color while the plate is light; see below. |
| `glow-reach="0.4 0.3 1.5"` | How far a glow goes past the content: a share of its height, a share of its width, and em on top. |
| `sheen="0.07"` | How strong the light on the top of the plate is, 0 to 1. By default it depends on the material; `color`, `gradient` and `picture` have none. Names of materials after the number, as in `sheen="0.07 acrylic"`, limit it to those. |
| `around="content"` | Makes the plate wider where something the element holds stands out beside it, on that side alone, such as an AM/PM placed past the time with `position: absolute`. Nothing else moves. `box`, the default, goes round the element's own box. |
| `around="element"` | Makes the plate the element itself, for a card, a dial or a disc the component lays out: as large as its border box, with its `border-radius` and its `background-clip`, and with an outline as wide as its CSS border until the person sets another width. `shape`, `radius`, `padding-x` and `padding-y` are then neither attributes nor on the page; a setting of the component's own may have one of these names, such as a `radius` that it puts into the element's style. |

**Text on a light plate.** White text cannot be read on a light plate. With `recolors={Settings.color}`, `Settings.color` reads as the `ink` color whenever the plate is on and its fill is `light`; the markup, the styles and the text styles that follow it need nothing more.

**Every other color setting with the same value as `Settings.color` changes with it**, whether it follows `Settings.color` or happens to be set to the same color. So a date and a progress bar that follow the component's color turn dark together, and what is set to another color stays as it is. The colors of the ready-made shadow, reflection, text effects and background plate are not affected. For a text that must always keep its own color, write the color in its style instead of taking it from a setting: `<p extend="title" style="color: #FFFFFF">`.

<a id="settings-datetime"></a>

### Date and language

`<datetime/>` lets the person give one component a date format and a language of its own, whatever the clock settings say: 12.07, or Monday on a Chinese lock screen. It is written once, in `<settings>`, and no `extend` names it.

```svelte
<settings>
  <datetime/>
</settings>

<div anchor="top" size="4">{Time.date}</div>
```

| Attribute | Values | Default | Description |
|---|---|---|---|
| `format` | `auto` `MM.dd` `M/d` `yyyy.MM.dd` `EEEE` `MMMM` `custom` | `auto` | What `Time.date` is written by. `auto` is the clock settings' date style. |
| `pattern` | a [pattern](#runtime-data-time-format) | `MM.dd EEE` | The pattern for `custom`. While it is empty, the date is as with `auto`. |
| `language` | `auto` `en` `zh-Hans` `zh-Hant` `ja` | `auto` | The component's language. `auto` is the lock screen's. |

- `Time.date` follows the format, and so does `Time.format()` without a pattern.
- All the component's words follow the language: `Time.date`, `Time.long`, `Time.dayname`, `Time.monthname`, `Time.ampm`, `Time.language`, `Locale`, [`t()`](#translation-t) and the names of places. Whether the clock has 12 or 24 hours stays as the clock settings say.
- A component that puts its date together from `Time.month` and `Time.day` does not follow the format. Use `Time.date` where `Settings.datetime.format ~= "auto"`, or leave the format out: `<datetime without="format pattern"/>` has the language alone.

<a id="settings-extend"></a>

### extend

`extend` lists the ids of the ready-made groups an element is drawn with, apart by spaces, each once, at most 8.

| Written on | May name |
|---|---|
| A panel (a `<div>` at the top) | Every ready-made group but `<datetime/>` |
| `<div>`, `<p>`, `<span>`, `<b>`, `<strong>`, `<i>`, `<em>`, `<s>`, `<small>`, `<button>` in a panel | `<textstyle>`, `<texteffects/>`, `<backdrop/>`, `<glow/>` |
| `<spectrum>`, `<img>`, `<svg>`, `<chart>` in a panel | `<glow/>` |

```svelte
<settings>
  <properties>
    <shadow id="near" label="Near shadow" blur="0.04" opacity="0.5"/>
    <shadow id="far" label="Far shadow" blur="0.2" opacity="0.25" y="0.06"/>
  </properties>
</settings>

<div anchor="bottom" size="8" extend="near far">…</div>
```

`extend:<id>={condition}` names a group only while the condition holds: `<p extend="task" extend:late={task.overdue}>`.

- It names groups by `id`, not by kind: with two shadows, each has an id, and the panel names the one it wants, or both.
- `extend="…"` names at most one `<textstyle>`. With `extend:<id>={condition}` an element can name others, which go over the ones before while their conditions hold; what such a style does not say (left out with `without`, and no attribute written) stays as the ones before have it.
- An inline element (such as a `<span>`) that names a background plate, a glow, or a text style with a most width, is laid out as an `inline-block`.
- Shadows add up in the order named, 4 at most, and so do glows. They are apart from any `filter` or `box-shadow` in the sheet.
- A panel comes in one way and is blended one way: it names at most one `<animation/>` and one `<blend/>`.
- Naming anything else (a group of the component's own, or an id with no ready-made group) is an error where it is written. A ready-made group no element names is drawn with by none, and `parser` notes it.

<a id="settings-glow"></a>

### Glow

`<glow/>` draws light round what names it: a whole panel, or one element of it. The light follows the outlines of the words, pictures and graphics, in their own colors or in one you choose, and lies behind them. Declare it in `<settings>` (in `<properties>`, as a rule) and name it in an `extend`; the person adjusts it under Properties. The built-in components write `<glow strength="0"/>`, so that nothing glows until the person turns the strength up.

```svelte
<settings>
  <properties>
    <glow strength="2" radius="0.5"/>
  </properties>
</settings>

<div anchor="center" size="12">
  <spectrum shape="ring" mode="line" extend="glow" style="width: 3rem; height: 3rem"/>
</div>
```

| Setting | Values | Default | Description |
|---|---|---|---|
| `strength` | 0 to 10 | `1` | How dense the light is. 1 is a soft glow; from about 3 it is nearly solid close by, and keeps its colors. 0 draws none. |
| `radius` | 0.02 to 2 | `0.3` | How far the light reaches (em). |
| `softness` | 0 to 1 | `0.5` | 0 keeps the light close by; 1 spreads it evenly over the whole radius. |
| `spread` | 0 to 0.5 | `0` | Grows what glows by that much before it is blurred, which thickens the glow of thin lines and small text (em). |
| `whiten` | 0 to 1 | `0` | How far what glows, and the light close to it, turns white, as a neon tube does: the brighter its color the more, and black not at all. What shows a picture keeps its own colors, and only the light turns white. 0 keeps the colors. |
| `tint` | `own` `color` | `own` | The colors of what glows, or `color` for all of it. |
| `color` | a color | `#FFFFFF` | That one color. |

- On a panel, all its words and graphics glow, but not the background plate under them. On an element, that element and what it holds. To have only a spectrum glow, name the glow on the `<spectrum>`.
- The light takes no room and no presses, and a panel's shadows are not cast by the light of the panel or of a spectrum. It fades with what it is on, by its `opacity` and by a spectrum's `idle-opacity`.
- A glow is worked out again each time what it is on is drawn. Round a spectrum or an element that keeps changing, that is every frame: name it there only if it is meant to glow.

<a id="settings-reflection"></a>

### Reflection

A panel can stand on glass, mirrored beyond one edge of its box and fading away from it. Declare the ready-made `<reflection/>` in `<settings>` (in `<properties>`, as a rule) with its defaults, and name it in the panel's `extend`; the person can turn it on or off or change it for each placement under Properties in the theme editor.

```svelte
<settings>
  <properties>
    <reflection edge="bottom" opacity="0.45" length="0.7" gap="0.05" angle="-20"/>
  </properties>
</settings>

<div anchor="bottom" size="6" extend="reflection">…</div>
```

| Setting | Default | Description |
|---|---|---|
| `edge` | `none` | The edge of the box the reflection appears beyond: `bottom`, `top`, `left` or `right` (the box around a plate backdrop, if there is one). `none` draws none. |
| `turn` | `false` | For a panel that is turned: `true` mirrors it beyond its own edge, so that the reflection turns with it. With `false` it is mirrored beyond that side of the box around the turned panel, straight down, up or to a side of the screen, so that the reflection leans the other way, as in still water. |
| `opacity` | `0.4` | 0 to 1: its opacity right at the edge. |
| `length` | `0.6` | 0.1 to 1: how far it fades to nothing, as a share of the panel's size across that edge. It never shows more than the panel. |
| `gap` | `0.05` | 0 to 1 em: how far beyond the edge it starts. |
| `angle` | `0` | -75 to 75 degrees: folds it about the edge, in perspective. Positive folds it towards the viewer, like the floor in front of the panel or the other wall at a corner; negative folds it away. |
| `perspective` | `1` | 0 to 3: how strongly a folded reflection shows perspective, the parts nearer the viewer larger. `0` is none: the far end is as wide as the near one, and the reflection is only shorter. However strong it is, the far end is at most 5 times as wide. |
| `skew` | `0` | -60 to 60 degrees: slants it to a side, as with light from the side; it stays joined to the edge. Positive goes right beyond the top or bottom edge, and down beyond the left or right one; with `turn` on, as the panel itself has them. |
| `blur` | `0` | 0 to 0.5 em: softens it. |

The reflection shows all the panel draws, its backdrop and shadows too, but not the blur of frosted glass. It is not part of the panel's box, so it neither moves the panel nor takes presses. Only panels that name it have one: to mirror only a spectrum, give the words above it a panel of their own without `extend`. A short, wide panel such as a spectrum reflects best.

<a id="data"></a>

## Data

<a id="data-kinds"></a>

### Kinds of data

| Object | Declared in | Written by | Read by | One copy for |
|---|---|---|---|---|
| `Settings` | `<settings>` | the person alone, in the theme editor | the markup, the interface script, the background script | each placement |
| `Feed` | `<feed>` | the person (on the Component data page), the interface script, the background script | the markup, the interface script, the background script | the whole computer |
| `Store` | `<store>` | the interface script, the background script | the markup, the interface script, the background script | the whole computer |
| variables in `<var>` | `<var>` | the interface script | the markup, the interface script | each placement, kept across lock screens |
| `Private` | no declaration | the background script | the background script | the whole computer |
| `Time`, `Battery` and the rest | — | nobody | everywhere | — |

Which to use:

- **Look and layout** (colors, fonts, which parts show) are settings, which can differ for each placement; see [Settings](#settings).
- **What the person keeps** (tasks, a home town, a server's address) goes in the Feed, which the person fills in on the Component data page.
- **What the component works out or fetches** (a count, what a sync brought, a list from the network) goes in the store.
- **The interface's state** (the page shown, a filter) goes in `<var>`.
- **What the background script keeps off the screen** (remote ids, a sync cursor) goes in `Private`.
- What the system provides (the time, the battery, what plays and more) is in [Runtime data](#runtime-data).

AnimeLogon keeps the Feed and the store in the component's folder, and they go when the component goes. They are the same on every person's lock screen and on the sign-in screen at startup; a component decides with `Session.state` what it shows before anybody signs in. Whenever they change, even while the lock screen is up, the component is drawn again.

<a id="data-feed"></a>

### Feed: data the person fills in

`<feed>` declares what the person fills in for the component on the app's Component data page: a card for the component, with a control for each module. Everyone who uses the computer sees and changes the same data.

```svelte
<feed>
  <note text="Write today's tasks."/>
  <list id="tasks" label="Tasks" max="100">
    <text id="title" label="Task" max="200" required="true"/>
    <toggle id="done" label="Done"/>
  </list>
  <choice id="mood" label="Mood">
    <option value="calm" label="Calm"/>
    <option value="busy" label="Busy"/>
  </choice>
</feed>

<div anchor="top-left" size="4">
  {#each Feed.tasks as t}
    <p class:done={t.done}>{t.title}</p>
  {/each}
</div>

<style>
  .done { text-decoration: line-through; opacity: 0.5; }
</style>
```

| Module | Value of `Feed.<id>` | Attributes |
|---|---|---|
| `<list>` | a list of records, one for each item, by its fields' ids | `max` items (1 to 1000, 100 by default); its fields as children: `<text>`, `<number>`, `<toggle>`, `<choice>`, `<date>`, `<time>`, `<place>` |
| `<text>` | a string | `max` characters (1 to 16384, 1000 by default), `pattern`, `multiline="true"` for line breaks |
| `<number>` | a number | `min`, `max`, `step` (values from `min`, or from 0, in steps of it) |
| `<toggle>` | `true` or `false` | |
| `<choice>` | the chosen `<option>`'s `value` | `<option value="…" label="…"/>` children |
| `<date>` | `"YYYY-MM-DD"` | `min`, `max` as dates |
| `<time>` | `"HH:MM"`, 00:00 to 23:59 | `min`, `max` as times |
| `<place>` | a table `{lat, lon, name, tz, names}`; see [Places](#settings-places); the page shows a city search box | |
| `<status>` | a string a script writes; the page shows it | |
| `<note>` | no value: the author's words on the card; `http://` and `https://` addresses in `text` open in the browser | `text` (at most 1000 characters), `label` |
| `<host>` | `"scheme://host[:port]"`: the address of the person's own server | `schemes`: `http`, `https` or both (the default), apart by spaces |
| `<secret>` | not in `Feed`: read as `Secret.<id>`; see [Tokens](#network-secret) | `max` characters (1 to 4096), `pattern` |

- Every module but a `<note>` has an `id` (as a setting's) and a `label`, and may have a `detail`. The page shows a `detail` from an information icon beside the label, and a `<note>` from one beside its own label or, without one, the component's name; only a `<note>` with a web address in it is written out on the card. Let the labels say what to fill in.
- `required="true"`: it cannot be emptied. A list keeps an item, a text a character, and a list's field has a value in every item.
- `readonly="true"` (not on a list's fields): the component fills it in; the page shows it and does not change it.
- `pattern` is a regular expression the whole text must match, read as JavaScript reads it: characters, `.`, `[a-z]` and `[^…]`, `\d \w \s` and their opposites, `( )`, `(?: )`, `|`, `* + ?` and `{n,m}` (up to 100); no back references or look-arounds.
- At most 32 modules, and 16 fields to a list.
- A `<host>` is written by the person alone; a `<secret>` by the person alone, on the Component data page.
- A list's items may carry fields the list does not declare, such as a remote id a background script keeps; the page leaves them as they are.

The Component data page checks what the person types against these rules, and AnimeLogon checks every write again, wherever it comes from. The Feed has no defaults and starts empty: until the person adds a first task, `Feed.tasks` is `nil`, and the markup should fall back (`{#each Feed.tasks as t}…{:else}…{/each}`). Samples for the component library's preview are in [Publishing and theme packages](#packaging-samples).

<a id="data-store"></a>

### Store: the component's own data

`<store>` declares the type and default of each key the component keeps for itself:

```svelte
<store>
  <number id="ticked" default="0"/>
  <text id="day" default="" max="10"/>
  <toggle id="muted" default="false"/>
  <list id="history" max="50">
    <text id="title" max="200"/>
    <number id="at"/>
  </list>
  <record id="today">
    <number id="high"/>
    <number id="low"/>
  </record>
  <map id="temps" max="50">
    <number/>
  </map>
</store>
```

| Type | Value | Attributes |
|---|---|---|
| `<number>` | a number | `min`, `max`, `default` |
| `<text>` | a string | `max` characters (at most 65536, 1000 by default), `default` |
| `<toggle>` | `true` or `false` | `default` |
| `<list>` | a list. Its children are each item's fields; with one child and no `id`, each item is a value of that type | `max` items (at most 10000, 100 by default); default items written `<item …/>` |
| `<record>` | a record; its children are its fields | defaults on each field's `default` |
| `<map>` | a table keyed by text (at most 128 characters), every value of one type, written as a list's items are | `max` items; starts empty |

- Lists, records and maps nest in each other at most four deep. The whole store holds at most 1 MB, at most 64 keys, and at most 32 fields to a list or record.
- A list's default items: `<item title="…" at="0"/>` for records, `<item value="…"/>` for values.
- The defaults are there before any background script runs, so the markup shows them at the first lock screen.
- A store key never shares an id with a Feed module.
- When the component is updated, keys taken out of the declaration go, keys whose type changed go back to their defaults, and the rest stay as they are.
- Data with no fixed shape does not go in the store: a `<fetch type="json">` written in `<var>` keeps it whole; see [Network and fetching](#network-fetch).

<a id="data-var"></a>

### var: each placement's variables

```svelte
<var>
  <number id="page" default="1"/>
  <text id="filter" default="" max="40"/>
</var>
```

- Variables are read and set by their names alone: `{page}` in the markup, `page` and `page = page + 1` in the interface script.
- A variable is the value itself, so arithmetic and the value's own methods work: `page + 1`, `filter:upper()`, `#filter`. A list is a table, and `items[#items + 1] = {…}` works.
- Setting one is checked against its type and saved: `page = "two"` is an error on that line, such as "page holds a number".
- Each placement has its own, kept from one lock screen to the next, on this computer only; a placement copied into another theme starts from the defaults.
- The types are the store's; at most 16 variables, 16 KB in all for a placement.
- A `<fetch>` written in `<var>` is a variable too, one that holds what it fetched; nothing sets it, and it counts toward neither of those limits. See [Network and fetching](#network-fetch).
- `<var>` with variables of its own needs an interface script, and is refused without one; one that holds only `<fetch>`es does not. The background script does not see `<var>`.
- A variable is never a reserved name, nor the `id` of a `<fetch>` outside `<var>`. A `local page` in the interface script hides it, by Lua's own scoping.
- A plain global variable, not in `<var>`, is read by the markup too, but is not checked, and is gone when the lock screen goes.

<a id="data-private"></a>

### Private: the background script's own data

`Private` is the background script's alone. It needs no declaration and has any shape, within the store's size limit. It holds remote ids, sync cursors and the like that nothing shows.

<a id="data-writes"></a>

### Writing

These writes are errors on their line, which stop the handler, with the reason in the log:

- A write to a read-only object: "Settings is read-only: a component cannot change the person's settings".
- A write to a key not declared: "Store has no key foo: declare it in `<store>` first".
- A value of the wrong type: "Store.count holds a number, not text"; "Feed.mood is one of calm, busy".
- A write to a `<host>`: "Feed.ha is filled in by the person alone, on the Component data page".
- A write to a `<secret>`: "Secret.token is filled in by the person alone, on the Component data page".

**One queue.** Writes to the Feed and the store from the interface script, the background script and the Component data page go into one queue and take effect in the order they arrive:

- The last write to a key wins, replacing its whole value.
- A write takes effect at once where it is made: read back in the same handler, it is the new value. The service then confirms it and tells the other placements, the background script and the markup.
- A write larger than the size limits is refused by the service, the value goes back to what it was, and the log says so.
- The interface script writes at most 10 times a second for each placement.
- Changes inside a list or a record are checked as a whole when the handler finishes; one that does not match the declaration goes back to what it was, and the log says so.

<a id="runtime-data"></a>

## Runtime data

The built-in objects give the system's live data. Components read them and never write them. A field without a value is `nil`, words that would be empty included.

> The markup reads every object below. The interface script reads `Battery`, `Power`, `Media`, `System`, `Network`, `Keyboard`, `Wallpaper`, `User`, `Session` and `Settings`. The background script reads only `Session`, and each placement's settings (`Instances`). Both scripts have [`Time.at` and `Time.offset`](#runtime-data-time-zones); for the local time, they use `os.date`.

<a id="runtime-data-time"></a>

### Time

| Field | Description |
|---|---|
| `hour`, `minute`, `second` | Hours, minutes, seconds, as numbers. |
| `year`, `month`, `day` | Year, month, day, as numbers. |
| `weekday` | The day of the week, 1 for Monday to 7 for Sunday. |
| `text` | The time as AnimeLogon's clock settings format it (12- or 24-hour), without AM/PM. |
| `ampm` | The AM/PM marker while the clock is 12-hour and shows it; otherwise `nil`. |
| `date` | The date in the clock settings' date style. |
| `long` | The regional format's long date. |
| `dayname`, `monthname` | The name of the day, the name of the month. |
| `language` | The lock screen language, such as `zh-CN`, `ja-JP` or `en-US`; the same as `Locale.language`. A component's own words are shown with [t()](#translation-t). |
| `offset` | This computer's offset from UTC, in minutes, such as `480` for UTC+8. |
| `at(zone)` | A function: the time in a time zone now; see [Other time zones](#runtime-data-time-zones). |
| `format(pattern, language, zone)` | A function: the date and time written by a pattern; see [Dates by a pattern](#runtime-data-time-format). |

Fields of words are in the lock screen language: Chinese, Japanese or English. With a [`<datetime/>`](#settings-datetime) they are in the language the person chose for the component, and `date` is in the format chosen there.

<a id="runtime-data-time-format"></a>

#### Dates by a pattern

`Time.format(pattern, language, zone)` writes the date and time as the pattern says. AnimeLogon 1.2 and earlier do not import a component that uses it.

```svelte
<p>{Time.format("MM.dd")}</p>                          <!-- 12.07 -->
<p>{Time.format("EEEE", "en")}</p>                     <!-- Monday, also on a Chinese lock screen -->
<p>{Time.format("HH:mm", nil, "Asia/Tokyo")}</p>       <!-- the time in Tokyo -->
<p>{Time.format("d MMMM 'at' h:mm a", "en")}</p>       <!-- 7 December at 9:05 PM -->
```

| In the pattern | Gives |
|---|---|
| `yyyy`, `yy` | 2026, 26 |
| `MMMM`, `MMM`, `MM`, `M` | December, Dec, 12, 12; in January, `MM` gives 01 and `M` gives 1 |
| `dd`, `d` | 07, 7 |
| `EEEE`, `EEE` | Monday, Mon |
| `HH`, `H` | The hour from 0 to 23, with two digits or as it is |
| `hh`, `h` | The hour from 1 to 12, with two digits or as it is |
| `mm`, `m`, `ss`, `s` | Minutes and seconds, with two digits or as they are |
| `a` | AM or PM, in the language |
| `'words'` | The words as they are; `''` is a quote |

- Everything that is not a letter from A to Z stands as it is written: `yyyy年M月d日` needs no quotes. `alc check` warns of letters that are none of these.
- `language` is a language tag such as `en`, `ja` or `zh-Hant`. Left out, it is the component's.
- `zone` is a time zone, as for `Time.at`; one Windows does not know gives `nil`. Left out, it is this computer's.
- Without a pattern it gives the date as `Time.date` does, in the language given.
- A pattern has at most 128 characters. One with seconds in it works the component out once a second.

<a id="runtime-data-time-zones"></a>

#### Other time zones

`Time.at(zone)` gives the time in a time zone now. `zone` is a Windows time zone ID (such as `"Tokyo Standard Time"`, in any case) or an IANA time zone name (such as `"Asia/Tokyo"`). The time is worked out with Windows' own time zone data, daylight saving included. A zone Windows does not know gives `nil`.

| Field | Description |
|---|---|
| `hour`, `minute`, `second` | Hours, minutes, seconds there, as numbers. |
| `text`, `ampm`, `dayname` | As `Time`'s fields of those names are written: in the lock screen language, formatted by the clock settings. |
| `offset` | The zone's offset from UTC now, in minutes, such as `540` for Tokyo and `330` for India. |
| `day` | The zone's date against this computer's: `-1` the day before, `0` the same day, `1` the day after. |

```svelte
<p>Tokyo {Time.at("Asia/Tokyo").text}</p>
<p>New York {Time.at("America/New_York").text}{Time.at("America/New_York").day == -1 and " (yesterday)" or ""}</p>
```

A component that reads only the hours and minutes is worked out once a minute, one that reads `second` once a second; see [When it is worked out again](#expressions-updates).

<a id="runtime-data-battery"></a>

### Battery and Power

| Field | Description |
|---|---|
| `Battery.percent` | The charge, 0 to 100. `nil` without a battery. |
| `Battery.level` | The charge, 0 to 1. |
| `Battery.secondsLeft` | Seconds left on the battery, while discharging and Windows has an estimate. |
| `Battery.saver` | Whether energy saver is on. |
| `Battery.state` | `none`, `charging`, `discharging`, or `plugged` (on mains power and not charging: full, or held by a charge limit). |
| `Battery.remaining`, `Battery.remainingLong` | Time left as words: `h:mm`, or written out in hours and minutes. |
| `Battery.status` | Words saying it is charging or plugged in, while on mains power; `nil` on battery or without one. |
| `Battery.glyph` | An icon character for the charge and whether it charges; draw it with `font-family: "Segoe Fluent Icons"`. |
| `Power.source` | `none` (Windows cannot tell), `battery`, or `mains` (plugged in, or a computer without a battery). |
| `Power.status` | Words saying whether it runs on AC power or on battery; `nil` when Windows cannot tell. |

<a id="runtime-data-media"></a>

### Media

What plays, from Windows' media controls in the session of the person who locked the computer. Needs `<media allow="read">` in `<permissions>`, and `cover` for the cover. It has values only on that person's own lock screen.

| Field | Description |
|---|---|
| `state` | `none`, `playing`, `paused`. |
| `title`, `artist`, `album`, `app` | The title, artist, album, and the app playing it. |
| `position`, `duration` | Where it is and how long it is, in seconds. |
| `progress` | How far it has played, 0 to 1. |
| `positionText`, `durationText` | Where it is and how long it is as `m:ss` or `h:mm:ss`. |
| `glyph` | A solid play or pause icon character. |
| `status` | Words saying it is playing, paused or not playing. |
| `cover` | The cover, for an `<img>`'s `src` or a CSS background image's `url()`, while its app gives one. |

<a id="runtime-data-session"></a>

### Session and User

| Field | Description |
|---|---|
| `Session.state` | `locked`: a signed-in person has locked the computer; `startup`: the sign-in screen at startup, nobody signed in. |
| `Session.user` | The account name of the person who locked the computer, while `locked`. |
| `User.picture` | That person's account picture, for an `<img>`'s `src` or a CSS background image's `url()`. Needs `<user allow="picture">`. |

<a id="runtime-data-system"></a>

### System

| Field | Description |
|---|---|
| `volume`, `mute`, `device` | The system volume (0 to 1), whether it is muted, and the output device's name as Windows shows it, while there is an output device. |
| `brightness` | The built-in screen's brightness, 0 to 1. `nil` without a built-in screen. |
| `cpu` | Processor time over the last second, 0 to 1. |
| `memory`, `memoryUsed`, `memoryTotal` | Memory in use (0 to 1), and used and total in bytes. |
| `disk`, `diskFree`, `diskTotal` | Space in use on the drive Windows is on (0 to 1), and free and total in bytes. |
| `gpu` | The busiest engine of any graphics adapter, 0 to 1, as Task Manager counts it. `nil` where Windows keeps no such counts. |
| `uptime` | Seconds since Windows started. |
| `restart` | `true` while Windows waits for a restart to finish installing updates. |
| `cpuHistory`, `memoryHistory`, `gpuHistory` | Lists of the last 60 readings, one a second, oldest first, kept since the lock screen came up, for a [chart](#graphics-chart). |

<a id="runtime-data-network"></a>

### Network and Keyboard

| Field | Description |
|---|---|
| `Network.state` | `none`, `local` (a network, but not the internet), `internet`. |
| `Network.kind` | What carries the connection to the internet: `none`, `wifi`, `ethernet`, `cellular`, `other`. |
| `Network.name` | The Wi-Fi network's name, else the network's name as Windows shows it. |
| `Network.signal` | The Wi-Fi signal, 0 to 1. |
| `Keyboard.caps` | Whether Caps Lock is on. |
| `Keyboard.language` | The input language the password box would take, such as `zh-CN` or `en-US`. |

<a id="runtime-data-wallpaper"></a>

### Wallpaper, Component and Panel

| Field | Description |
|---|---|
| `Wallpaper.volume`, `Wallpaper.mute` | The theme's background music's volume (0 to 1, of what the theme and the settings give it) and whether it is muted, while the theme has background music. |
| `Component.page`, `Component.pages` | This placement's page and how many there are; see [Buttons, sliders and keys](#interaction-pages). |
| `Panel.width`, `Panel.height` | The width and height of the box of the panel it is in, in em; 0 where the panel is as large as what it holds. Read only inside a panel. |
| `Panel.tilted` | Whether the panel it is in is tilted, by angles or by its corners ([Tilt](#markup-tilt)). Read only inside a panel. |
| `Pointer.x`, `Pointer.y` | Where the pointer is on the box of the panel it is in, 0 to 1 with 0, 0 at the top left. `Pointer` is `nil` while the pointer is not over the panel; see [Pointer events](#interaction-pointer). Read only inside a panel. |

<a id="runtime-data-private-data"></a>

### Notifications, Calendar and Focus

The personal data of the person who locked the computer, with values only on that person's own lock screen, and only when declared in `<permissions>` (`<notifications allow="read">`, `<calendar allow="read">`, `<focus allow="read">`). Windows gives notifications and calendars only where Settings > Privacy & security > Notifications and > Calendar let apps read them; otherwise they have no value.

| Field | Description |
|---|---|
| `Notifications.count` | How many notifications are in the notification center. |
| `Notifications.latest` | The newest five, each `{app, title, text, minutesAgo}`: `title` is the first line, `text` the rest. |
| `Calendar.title`, `Calendar.location` | The title and place of the next event within a week that has not ended. |
| `Calendar.allDay` | Whether it is an all-day event. |
| `Calendar.minutes` | Minutes until it starts, rounded up; 0 once it has. |
| `Calendar.ongoing` | Whether it has started. |
| `Calendar.time` | When it starts, in the clock's style; not for an all-day event. |
| `Calendar.dayname`, `Calendar.today` | The name of the day it starts, and whether that is today. |
| `Focus.active` | Whether a focus session runs. |
| `Focus.doNotDisturb` | Whether Do not disturb is on. |

<a id="runtime-data-component-data"></a>

### The component's data

| Name | Description |
|---|---|
| `Settings` | This placement's settings; see [Settings](#settings). |
| `Feed`, `Store` | What the person fills in and the component's own data; see [Data](#data). |
| a `<fetch>` in `<var>`, `Fetch` | What it fetched, by its `id`, and how fetching went; see [Network and fetching](#network-fetch). |
| `Secret.<id>` | Whether a token is filled in; see [Tokens](#network-secret). |
| `Service.ready` | `true` while the background script runs and takes calls. |

<a id="frontend"></a>

## The interface script

An interface script is Lua 5.4 in `<script lang="lua">` (without `context`). It holds the state of the component's interface, such as which page shows, whether a part is open, or how far a little game has got; the markup reads its global variables by their names.

Most components need none: `<meta pages>`, built-in methods, the Feed and the background script do most things. Write one when what the interface does next depends on more than one press.

```svelte
<meta format="2" name="Notes" author="Your name" category="text"/>

<feed>
  <list id="notes" label="Notes" max="20">
    <text id="text" label="Note" max="200" required="true"/>
  </list>
</feed>

<var>
  <number id="page" default="1"/>
</var>

<permissions>
  <keys key="space" action={toggle()} description="Space opens or closes the note"/>
</permissions>

<script lang="lua">
  open = false                       -- a plain global: the markup reads it; gone when the lock screen goes
  count = #(Feed.notes or {})

  function turn(by)                  -- on:click={turn(1)} calls this
    page = (page - 1 + by) % math.max(count, 1) + 1   -- page is a <var> variable: checked, and kept across lock screens
  end

  function toggle()
    open = not open
  end

  onChange(function(object)          -- the Component data page or another placement changed the notes
    if object == "Feed" then
      count = #(Feed.notes or {})
      page = 1
    end
  end)
</script>

<div anchor="top-right" size="4">
  <p class="row">
    <button on:click={turn(-1)}>‹</button>
    <span>{page} / {count}</span>
    <button on:click={turn(1)}>›</button>
  </p>
  {#if open and Feed.notes}
    <p class="note" transition:fade>{Feed.notes[page] and Feed.notes[page].text}</p>
  {/if}
</div>

<style>
  .row { display: flex; gap: 0.3em; }
  .note { max-width: 10em; line-clamp: 3; }
</style>
```

<a id="frontend-where"></a>

### Where it runs

- Each placement's script runs in a Lua state of its own; the placements of one component on the screen share one isolated process, apart from the lock screen. That process has no access to files, other programs, the registry or the network.
- The script starts as a screen with the component comes up (the sign-in screen at startup and a lock screen alike) and ends as it goes.
- The markup is drawn at once, without waiting for the script. Until the script's first run ends, its global variables are `nil`. A `<var>` variable kept at the last lock screen has its kept value from the start; otherwise it has its default once the script has first run. Write the markup so that `nil` draws something sensible, such as `{@const p = page or 1}`.

<a id="frontend-globals"></a>

### What the markup reads

The markup reads the script's global variables as they are at the end of each run: the script's first run, a handler finishing, or a handler waiting for the background script. Only the names the markup reads are sent, and only when they change.

- A local (`local page = 1`) is invisible to the markup.
- A global is a number, a string, `true` or `false`, or a table that is a list or a record. Anything else (a function, a table holding itself) reads as `nil` in the markup, and the log says so.
- A global is never a reserved name; see [The file](#file-reserved).

<a id="frontend-lua"></a>

### The Lua it may use

Lua 5.4 with `string` (without `string.dump`), `table`, `math`, `utf8`, `coroutine`, `os.time`, `os.date`, `os.clock`, `load` of text only, and `require "name"`, which runs `lib/name.lua` of the component's folder (names of lowercase letters, digits and `_`). There is no `io`, no other `os` function, no `debug` and no `package`, and no precompiled Lua.

<a id="frontend-api"></a>

### What it has

| Name | Description |
|---|---|
| global variables, `<var>` variables | What the markup reads by name. `<var>` variables are checked against their types and kept across lock screens; see [Data](#data-var). |
| `Feed`, `Store` | Reads and writes of declared keys; for the rules, see [Data](#data-writes). |
| `Settings` | This placement's settings, read-only. |
| `Session`, `Battery`, `Power`, `Media`, `System`, `Network`, `Keyboard`, `Wallpaper`, `User` | Read-only, as the markup reads them. `Media` and `User` need their declarations. See [Runtime data](#runtime-data). |
| `Time.at(zone)`, `Time.offset` | The time in a time zone now, and this computer's offset from UTC in minutes, as the markup reads them; see [Other time zones](#runtime-data-time-zones). `Time` has these two alone: for the local time, use `os.date`. |
| a `<fetch>` in `<var>`, `Fetch` | What it fetched, by its `id`, and how fetching went, read-only; see [Network and fetching](#network-fetch). |
| a `<fetch>`'s `handler` | The function each new result is given to; see [Network and fetching](#network-fetch). |
| `Secret.<id>` | A token object once filled in, otherwise `nil`. In the interface script, `:read()` gives the empty string `""`. |
| `Service.name(…)` | Calls the background script; see [Calling the background script](#frontend-service). `Service.ready` is `true` while it runs. |
| built-in methods | Such as `Media.pause()` and `Component.nextPage()`: only those declared, at most 10 a second for each placement. See [Built-in methods](#interaction-methods). |
| `onChange(fn)` | `fn(object)` when data changes: `object` is `"Feed"`, `"Store"`, `"Session"`, `"Battery"`, `"Media"` and so on. |
| `every(seconds, fn)`, `after(seconds, fn)` | `fn` every so many seconds, or once after so many; at least 1 second. |
| `json`, `xml`, `rss`, `ics` | Decoders for text; see [Network and fetching](#network-decode). |
| `print(…)` | A line in the log: `%ProgramData%\AnimeLogon\logs\frontends\<component id>.log`. |

The script never runs once a frame. For motion, use CSS transitions and keyframes, and the markup's transitions and counting numbers; see [Motion](#motion).

<a id="frontend-from-markup"></a>

### Called from the markup

- A button's `on:click={name(…)}` and its other events run the script's global function `name`, with the values as the component shows them when it is pressed.
- `<keys action={name(…)}>` runs it when the declared key is pressed.
- `<input type="range" bind:value={name}>` sets the variable `name` from 0 to 1 as it is dragged, and the slider follows at once.

When a name the markup, a `<keys>` or a `<signal>` calls is not a function of the script, that call is not made, and the log says why.

<a id="frontend-service"></a>

### Calling the background script

`Service.name(…)` calls the background script's `Service.name` function and waits for its answer: what that function returns, or `nil` and why on a failure: `unavailable`, `timeout`, `undefined`, `error`, or the function's own reason.

- What the call changes in the Feed and the store is there before the answer arrives.
- It is called from a handler or the script's first run, not from a coroutine of the script's own.

<a id="frontend-signal"></a>

### Notices from the background script

The background script can tell the interface script of something that happened once, such as "synced" or "failed", with a signal. Declare the signal and its handler at the top of the file:

```svelte
<signal name="refresh" handler={onRefresh}/>

<script lang="lua">
  function onRefresh(value)
    note = value.text
  end
</script>
```

- `handler` names a function of the interface script, which takes the signal's value.
- The background script calls `Signals.refresh(value)` to send it to every placement of the component, or `Signals.refresh(value, instance)` to one. `value` may be any plain value.
- A signal not declared does not exist. At most 20 a second. It needs both a background script and an interface script. At most 32 signals.
- Keep what should last in the store or the Feed; a signal is only a notice.

<a id="frontend-limits"></a>

### Limits and failures

- Each placement's script has 16 MB of memory; each run may take a few million Lua instructions, some hundredths of a second, and is stopped beyond that.
- An error stops only the function it happens in, and is logged.
- An interface script that crashes, cannot start or runs too long three times in a row is not started again until the component is updated; the markup still shows, and `<var>` keeps what was kept.
- With Interactive lock screen content off, the scripts still run, but presses do nothing and no key is taken.
- `parser` refuses a script that does not compile, and notes variables the markup reads that the script does not seem to set.

<a id="backend"></a>

## The background script

A background script is Lua 5.4 in `<script lang="lua" context="service">`. It draws nothing, and does what the markup and the interface script cannot:

- fetch data from the network, or control devices in the local network; see [Network and fetching](#network);
- read the tokens the person fills in on the Component data page;
- answer other programs' calls and send them events; see [Talking to other programs](#namespace);
- work data out once for every placement.

To show what the person fills in, or to tick and count on the lock screen, no background script is needed: the markup reads the Feed itself, and the interface script writes the Feed and the store directly. To fetch from fixed addresses on a schedule, reach first for [`<fetch>`](#network-fetch), which needs no script.

```svelte
<meta format="2" name="Quote of the day" author="Your name" category="text"/>

<permissions>
  <http url="https://api.example.com/quotes/*" description="Fetches a random quote"/>
</permissions>

<store>
  <text id="quote" default="" max="500"/>
  <text id="by" default="" max="100"/>
</store>

<script lang="lua" context="service">
  local function load()
    local res, why = fetch("https://api.example.com/quotes/random")
    if not (res and res.ok) then
      print("no quote this time: " .. tostring(why or res.status))  -- the store keeps the last one
      return nil, why or "failed"
    end
    local q = json.decode(res.body) or {}
    Store.quote = q.text or ""
    Store.by = q.author or ""
    return true
  end

  function Service.next()          -- on:click={Service.next()} calls this
    return load()
  end

  load()
  every(3600, load)
</script>

<div anchor="bottom" size="3">
  <button on:click={Service.next()}>{Store.quote ~= "" and Store.quote or "…"}</button>
  <p class="by">{Store.by}</p>
</div>

<style>
  button { max-width: 20em; line-clamp: 3; transition: opacity 0.2s; }
  button:state(pending) { opacity: 0.5; }
  .by { margin-top: 0.3em; font-size: 0.6em; opacity: 0.7; }
</style>
```

<a id="backend-where"></a>

### Where it runs

- One background script runs for each component, however many placements of it the screens show.
- It starts as a screen with the component comes up: on a lock screen, in the session of the person who locked the computer, as that person; on the sign-in screen at startup, where nobody is signed in, as the system.
- Either way it runs in an isolated process with no access to files, other programs or the registry, and no network of its own (AnimeLogon makes its requests).
- It runs only while a lock screen or the sign-in screen at startup is up, never on the desktop, and ends a minute after the screen goes, unless the screen comes back first.
- A background script started for one screen is never used for another: when the sign-in screen at startup gives way to a person's lock screen, or the other way round, it ends and another starts.
- On the sign-in screen at startup, the background script never reaches the network.

<a id="backend-lua"></a>

### The Lua it may use

As the interface script's: Lua 5.4 with `string` (without `string.dump`), `table`, `math`, `utf8`, `coroutine`, `os.time`, `os.date`, `os.clock`, `load` of text only, and `require "name"` for `lib/name.lua`. There is no `io`, no other `os` function, no `debug` and no `package`.

The whole script runs once as it starts, to set up; then it waits for calls, timers and changes. Each call, timer and change runs as a coroutine of its own, so a handler waiting on the network holds nothing else up.

<a id="backend-api"></a>

### What it has

| Name | Description |
|---|---|
| `Store`, `Feed` | The component's data: reads and writes of declared keys; see [Data](#data-writes). |
| `Private` | Data only the background script reads and writes, with no declaration. |
| `function Service.name(…, caller)` | A function the markup, the interface script, keys and other programs call; see [Calls](#backend-calls). |
| `Instances` | The placements on the screens, each `{id, theme, display, settings}`, `settings` as the markup reads them. |
| `onInstances(fn)` | `fn(Instances)` when the placements change: a theme changed, a display came or went. |
| `onChange(fn)` | `fn(object, keys, from)` when someone else changes the Feed or the store while the background script runs: `object` is `"Feed"` or `"Store"`, `keys` the keys that changed, and `from` is `"page"` (the Component data page) or `"screen"` (an interface script). |
| `every(seconds, fn)`, `after(seconds, fn)` | `fn` every so many seconds, or once after so many; at least 1 second. |
| `onStop(fn)` | `fn()` as the background script ends; it has 5 seconds. |
| `Signals.<name>(value[, instance])` | A notice to the interface script; see [The interface script](#frontend-signal). |
| `Events.<name>(text)` | An event to other programs; see [Talking to other programs](#namespace-events). |
| `Session` | `state`: `"locked"` or `"startup"`; `user`: the account name of the person who locked the computer. |
| `Time.at(zone)`, `Time.offset` | The time in a time zone now, and this computer's offset from UTC in minutes, as the markup reads them; see [Other time zones](#runtime-data-time-zones). For the local time, use `os.date`. |
| `Secret.<id>` | A token the person filled in; `:read()` gives the value. See [Tokens](#network-secret). |
| `fetch(url, options)`, `ws.connect(url, options)` | An HTTP request, a WebSocket; see [Network and fetching](#network-fetch-function). On the sign-in screen at startup, always `nil, "offline"`. |
| `Fetch.<id>`, `Fetch.<id>.of(instance)` | How a `<fetch>` went, and what it fetched for a placement; a `<fetch>`'s `id` is not a name here. See [Network and fetching](#network-fetch). |
| `json.decode(text)`, `json.encode(value)` | JSON to Lua values and back; `nil` and why when it cannot. `null` reads as `nil`. |
| `xml.decode`, `rss.decode`, `ics.decode` | XML, an RSS or Atom feed, an iCalendar file, read into Lua values; see [Decoding text](#network-decode). |
| `picture(bytes, side)` | An image's bytes made into a picture the markup shows; see [Pictures from the network](#network-picture). |
| `print(…)` | A line in the log; see [Logs](#backend-logs). |

<a id="backend-calls"></a>

### Calls

A background script's `function Service.name(…)` is called from:

- a button's events in the markup: `on:click={Service.name(…)}`, and `on:longpress`, `on:wheel-up`, `on:wheel-down`;
- the interface script: `Service.name(…)`; see [The interface script](#frontend-service);
- `<keys action={Service.name(…)}>`;
- an `<action handler={Service.name}>` in `<namespace>`; see [Talking to other programs](#namespace).

Rules:

- The arguments are the values as the component shows them. The last argument, `caller`, is the placement that called: `{id, theme, display, settings}`.
- What the function returns is the answer; `return nil, "why"` is a failure.
- While the call is out, the button takes the sheet's `:state(pending)` styles (`button:state(pending) { opacity: 0.5; }`). The answer arrives after what the call changed in the Feed and the store, so the component already shows the new data when the button lets go of them.
- A call waits up to 3 seconds for a background script that is still starting, then up to 10 seconds for its answer.
- It fails with `unavailable` (no background script runs, it stopped, or the person's session is not there), `timeout` (it took too long), `undefined` (there is no such function) or `error` (the function failed).
- The markup reads `Service.ready`, `true` while the background script runs.
- `parser` notes functions the markup calls that the background script does not seem to define.

<a id="backend-limits"></a>

### Limits and failures

- A background script has 64 MB of memory and a share of the processor.
- Each run of it (the whole script as it starts, a call, a timer) may take some tens of millions of Lua instructions, a fraction of a second; one that takes more is stopped, and the call it was answering fails with `timeout`.
- An error stops only the function it happens in and is logged; the call it was answering fails with `error`.
- A background script that crashes, cannot start or runs too long three times in a row is not started again until the component is updated; the component still shows the data it has.

Try it on the desktop first with `parser dev`; see [Developing and debugging](#tools-dev).

<a id="backend-logs"></a>

### Logs

What `print` writes, errors with their place in the script, and every network request (its address, what it answered and how long it took) go to the background script's log:

| Screen | Log file |
|---|---|
| Lock screen | `%LOCALAPPDATA%\AnimeLogon\backends\<component id>.log`, in the profile of the person who locked the computer |
| Sign-in screen at startup | `%ProgramData%\AnimeLogon\logs\backends\<component id>.log` |

Each log holds at most 256 KB; beyond that, the older half is kept as an `.old` file. The app's Components page shows these logs and the last crash under Troubleshooting in a component's details; see [Developing and debugging](#tools-troubleshooting).

<a id="network"></a>

## Network and fetching

<a id="network-conditions"></a>

### When a component may use the network

A component reaches the network only while all of these hold:

- Somebody has signed in and locked the computer. On the sign-in screen at startup there is never a network: `fetch` and `ws.connect` answer `nil, "offline"`, a `<fetch>` fetches nothing, and the component shows what was fetched last.
- The address is one `<permissions>` declares.
- Settings › Components › Allow components to use the network is on (it is by default).

The requests leave from a separate AnimeLogon process in the person's session, with their proxy and VPN; the component's scripts have no network of their own. Requests to [programs on this computer](#network-this-computer) leave from another process, without a proxy.

<a id="network-addresses"></a>

### Declaring addresses

```svelte
<permissions>
  <http url="https://api.open-meteo.com/v1/*" description="Fetches the weather for the place you choose"/>
  <http url="https://*.example.com/feeds/*" description="Reads the example.com news feeds"/>
  <http url="http://192.168.1.20:8080/*" description="Reads the printer's status page"/>
  <http url="http://127.0.0.1:8085/data.json" description="Reads the hardware monitor's readings"/>
  <http host={Feed.ha} description="Your Home Assistant"/>
  <websocket url="wss://stream.example.com/*" description="Live scores"/>
</permissions>
```

- `<http>` is for `fetch` and `<fetch>` (`https`, `http`); `<websocket>` for `ws.connect` (`wss`, `ws`).
- Each needs a `description` (at most 200 characters) saying what it is for. The install confirmation lists every address, with its description behind a ⋯ button beside it; those in the local network and those of programs on this computer are each listed apart. At most 32.
- `url="scheme://host[:port][/path]"`: the scheme is always written. Without a port, the scheme's own (443 or 80); without a path, every path. `*` in the path stands for any characters, `/` included. A request is allowed when its scheme, host and port are the entry's and its path matches; its query is not looked at.
- The host may start with `*.`: `*.example.com` covers every subdomain of `example.com` at any depth, but not `example.com` itself, which is an entry of its own. What follows `*.` may not be a public suffix, a name under which anybody can register one (the [Public Suffix List](https://publicsuffix.org)): `*.com`, `*.co.uk`, `*.github.io` and `*.local` are refused. `*` stands only for the whole leftmost label: `a*.example.com` and `api.*.example.com` are refused.
- An IP address is written whole (`192.168.1.20`, `[fe80::1]`), never with a wildcard. A machine's name (`nas`, `homeassistant.local`) is written whole too.
- Private, loopback and link-local addresses, names of one label, and names under `.local`, `.lan`, `.home.arpa`, `.internal` or `.localhost` are local-network addresses. A request to an internet entry whose name leads to such an address is refused.
- `localhost`, `127.0.0.1` and `[::1]` are this computer's addresses: see [Programs on this computer](#network-this-computer) below.
- `host={Feed.<id>}` names a `<host>` module of the Feed: it allows the address the person fills in on the Component data page (such as `http://192.168.1.10:8123`), with every path. Until it is filled in, it allows nothing. The person alone writes that address.

The import and `parser` check all of these rules.

<a id="network-this-computer"></a>

#### Programs on this computer

Many programs offer an interface on this computer itself: hardware monitors, music players, streaming software. A component that declares an address of `localhost`, `127.0.0.1` or `[::1]` reaches them, with `fetch`, `<fetch>` and `ws.connect` written as ever:

```svelte
<permissions>
  <http url="http://127.0.0.1:8085/data.json" description="Reads the hardware monitor's readings"/>
  <websocket url="ws://localhost:4455/*" description="Reads the streaming software's current scene"/>
</permissions>
```

- The install confirmation lists these addresses apart, as Programs on this computer.
- Only the ports and paths declared are reached. A redirect may only stay on the same port: one to another port or another host gives `blocked`.
- Only these three are this computer. Another name is not, even one that leads here; other `127.x.x.x` addresses cannot be reached.
- These requests leave from another AnimeLogon process, without a proxy. It starts only while the computer is locked, at a component's first request to this computer, and it too needs Allow components to use the network on.
- The address the person fills in on the Component data page (`host={Feed.<id>}`) may be this computer's too, such as `http://127.0.0.1:8123`.

<a id="network-fetch"></a>

### fetch: fetching without a script

Most data from the network needs no background script: declare where it comes from with `<fetch>`, and AnimeLogon fetches it on a schedule while a lock screen is up and keeps it. Written in `<var>`, a `<fetch>` is a variable that holds what it fetched, and the component needs no script at all:

```svelte
<meta format="2" name="Weather" author="Your name" category="weather"/>

<settings>
  <place id="where" label="Place" default="31.23,121.47"/>
</settings>

<permissions>
  <http url="https://api.open-meteo.com/v1/*" description="Fetches the weather for the place you choose"/>
</permissions>

<var>
  <fetch id="wx" type="json" every="30m"
         url="https://api.open-meteo.com/v1/forecast?latitude={Settings.where.lat}&amp;longitude={Settings.where.lon}&amp;current=temperature_2m"/>
</var>

<div anchor="top-right" size="4">
  <p>{wx and wx.current and round(wx.current.temperature_2m) .. "°" or "--°"}</p>
</div>
```

What a `<fetch>` fetches goes where the component says:

- **Written in `<var>`:** the `<fetch>` is a variable, read by its `id` in the markup and the interface script, such as `wx.current.temperature_2m`. It holds the whole result, and nothing sets it.
- **`handler={fn}`:** a function of the interface script, which each placement calls with its own result: once the script's first run ends, with the result kept from before if there is one, and then once for each new result. It keeps what it needs in `<var>` or the Store, in the shape their declarations give. A failed try calls nothing. A `<fetch>` in `<var>` may have a handler too.
- **Neither:** only the background script reads it, with `Fetch.<id>.of(instance)`. Without a background script, a `<fetch>` that nothing reads is refused.

Outside `<var>`, a `<fetch>`'s `id` is not a name: the markup cannot read `news` below, and in a script `news` is an ordinary variable.

```svelte
<fetch id="news" type="rss" url="https://feeds.bbci.co.uk/news/rss.xml" every="1h" max="10" handler={onNews}/>

<var>
  <text id="source"/>
  <list id="headlines" max="10">
    <text/>
  </list>
</var>

<script lang="lua">
  function onNews(feed)        -- what rss gives: {title, link, items}
    source = feed.title or ""
    local titles = {}
    for i, item in ipairs(feed.items or {}) do
      titles[i] = item.title or ""
    end
    headlines = titles         -- checked against <var>, and kept across lock screens
  end
</script>
```

| Attribute | Description |
|---|---|
| `id` | Required. A lowercase letter, then lowercase letters, digits and `_`, at most 32 characters; never a reserved name, a `<var>` variable, a Feed module or a store key. In `<var>`, the name of the variable that holds the result. |
| `handler` | A function of the interface script that each placement gives its result to, written `handler={onNews}`. |
| `type` | Required. `json`, `text`, `xml`, `rss`, `ics` or `image`; see the table below. |
| `url` | Required. At most 512 characters, an address `<permissions>` declares; see [References in the address](#network-fetch-url). |
| `every` | How often: a whole number and `s`, `m`, `h` or `d`, from 5 minutes to 7 days, `30m` by default. |
| `max` | `text`: the most characters kept (1 to 65536, 65536 by default); `rss`: the most items (1 to 100, 20 by default); `ics`: the most events (1 to 200, 50 by default). |
| `days` | `ics`: how many days of events from today's midnight (1 to 62, 7 by default). |
| `size` | `image`: the most pixels on the picture's longer side (16 to 1024, 512 by default). |

| `type` | Result |
|---|---|
| `json` | The value the JSON reads as. |
| `text` | A string. |
| `xml` | What `xml.decode` gives; see [Decoding text](#network-decode). |
| `rss` | `{title, link, items}`, each item `{title, link, date, summary, image}`, summaries cut to 300 characters. |
| `ics` | `{name, events}`, each event `{summary, location, start, finish, allDay}`, recurring events expanded. |
| `image` | `{picture, width, height}`; `picture` is for an `<img>`'s `src` or a CSS background image's `url()`. |

- `<header name="…" value="…"/>` children send headers, at most 8. Headers AnimeLogon sends itself, such as `Host`, `Content-Length` and `Connection`, are refused.
- A component has at most 16 `<fetch>`es, those in `<var>` among them.
- A `<fetch>` made once for each setting (see below) gives each placement's handler that placement's result. Keep it in `<var>`, which each placement has its own of: the Store is one for the whole computer, and two placements writing the same key overwrite each other.
- The result must fit the store's limits (1 MB, nested 16 deep, 64 KB to a string), or the fetch counts as failed.
- A component with `<fetch>`es and no script shows no Background script on the install confirmation; a handler needs the interface script, which it lists. With a background script, both run in one background process, the `<fetch>`es first.

**How it went.** `Fetch.<id>.updated` is when it last succeeded and `Fetch.<id>.checked` when it was last tried (both `os.time()` seconds); while the last try failed, `Fetch.<id>.error` says why. A failure leaves the result as it was, and the lock screen goes on showing the last data.

**`every` counts across lock screens.** What was fetched ten minutes ago is not fetched again when the lock screen comes back; a failed fetch is tried again after two minutes.

<a id="network-fetch-url"></a>

#### References in the address

After the host, `url` may hold references, filled in when it is fetched:

- `{Settings.<id>}`, `{Settings.<id>.<field>}`: the placement's setting; a place as `.lat`, `.lon` or `.id`. A `<fetch>` that names a setting is fetched once for each different value among the placements on the screens, and each placement reads its own (two placements showing two cities read two temperatures). At most 16 are kept. The background script reads one placement's with `Fetch.<id>.of(instance)`.
- `{Feed.<id>}`, `{Feed.<id>.<field>}`: a Feed module's value (a text, number, toggle, choice, date or time; a place as `.lat`, `.lon` or `.name`). When the person changes it, it is fetched again at once.
- `{Secret.<id>}`: a token the person filled in, put in as it is by the background process. A private calendar link that is itself the token is written `url="{Secret.<id>}"`.

Values put into an address are percent-encoded; values put into a header go in as they are. A `<host>` module's address may start the `url`: `url="{Feed.ha}/api/states/sun.sun"`, with `<http host={Feed.ha} …/>` declared.

<a id="network-fetch-function"></a>

### fetch(): requests from the background script

`fetch(url, options)` sends an HTTP request and waits for the answer, without holding up anything else the background script does.

```lua
local res, why = fetch("https://api.open-meteo.com/v1/forecast?latitude=31.2&longitude=121.5&current=temperature_2m")
if res and res.ok then
  Store.temp = json.decode(res.body).current.temperature_2m
else
  print("no weather this time: " .. tostring(why or res.status))  -- the store keeps the last one
end
```

| `options` | Description |
|---|---|
| `method` | `GET` (the default), `HEAD`, `POST`, `PUT`, `PATCH`, `DELETE` or `OPTIONS`. |
| `headers` | A table of headers. Headers AnimeLogon sends itself are refused. |
| `body` | A string; not for `GET` or `HEAD`. |
| `timeout` | 1 to 8 seconds, 8 by default, so that a call waiting on a request is answered within its 10 seconds. |
| `binary` | `true`: the body comes back as the bytes it is, for `picture`. |

It answers `res`: `res.ok` (`true` for a status from 200 to 299), `res.status`, `res.headers` (by lowercase name), `res.body` (text, with bytes that are not UTF-8 read as U+FFFD; with `binary`, the bytes as they came; at most 4 MB) and `res.url` (where it ended up). At most 5 redirects are followed, each checked against the declared addresses.

A request that gets no answer gives `nil, why, detail`:

| `why` | When |
|---|---|
| `offline` | The sign-in screen at startup, Allow components to use the network off, or the network process is not there (the one for programs on this computer could not start, too) |
| `invalid` | The address or the options are not ones it takes |
| `blocked` | The address, or a redirect, is not declared, leads from an internet entry into the local network, or leaves the port of a program on this computer |
| `busy` | More than 4 requests of the component at once, or 60 in a minute |
| `timeout` | No answer in time |
| `too large` | An answer larger than 4 MB |
| `failed` | The name, the connection, the server's certificate or the server failed |

<a id="network-websocket"></a>

### WebSocket

`ws.connect(url, options)` opens a WebSocket (`wss://`, `ws://`; `options` may give `headers` and `timeout`) and waits until it is open. It answers a connection, or `nil, why, detail`:

| Method | Description |
|---|---|
| `c:send(text)` | Sends a text message. |
| `c:onMessage(fn)` | `fn(text)` for each text message that comes. Binary messages are not passed on; at most 1 MB a message, 20 a second on average. |
| `c:onClose(fn)` | `fn(why)` when the server or the network closes it. |
| `c:close()` | Closes it. |

A background script has at most 8 open; they all close when it ends.

<a id="network-secret"></a>

### Tokens

A personal token or a private link is a `<secret>` module of the Feed: the person fills it in on the Component data page, which never shows it again, and it is kept apart from the store, encrypted.

```svelte
<feed>
  <host id="ha" label="Home Assistant address" schemes="http https"/>
  <secret id="token" label="Access token"/>
</feed>

<permissions>
  <http host={Feed.ha} description="Reads and switches the lights in your Home Assistant"/>
</permissions>

<script lang="lua" context="service">
  if Secret.token then
    local res = fetch(Feed.ha .. "/api/states", {
      headers = { Authorization = "Bearer " .. Secret.token:read() },
    })
  end
</script>
```

- `Secret.<id>` is a token object once the person fills it in, and `nil` until then. The interface script and the markup can tell from it whether it is filled in: `{Secret.token and "Connected" or "Fill in the access token"}`.
- **`:read()` reads it.** In the background script it gives the value; in the interface script, the empty string `""`.
- **`tostring` hides it.** `tostring(Secret.token)`, `print` of it, a log line or the markup showing it all give `<secret token>`. Only `:read()` gives the value.
- A token object is not a string: call `:read()` to use it as one. The value it reads is a plain string, for `fetch` and `ws.connect`.
- A `<fetch>`'s `url` and a `<header value>` may hold `{Secret.<id>}` too, put in by the background process.
- The background script can send a token to any address `<permissions>` declares, so a component with tokens must declare its addresses. The install confirmation lists the tokens it uses.
- Tokens are never exported, and go when the component goes.

<a id="network-decode"></a>

### Decoding text

Besides `json.decode`, the background script and the interface script read text with these. Each gives `nil` and why for text it cannot read, never guesses, and reads at most 8 MB; none reads a DTD, expands an entity of its own or fetches anything.

| Function | Gives |
|---|---|
| `xml.decode(text)` | The root element: `{name, attr = {name = value}, text, children = {elements…}}`. `text` is the element's own character data (CDATA included), `""` when it is only white space. Names keep their prefixes (`media:thumbnail`). UTF-8, or ISO 8859-1 and Windows-1252 where the document says so. At most 100000 elements, 64 deep. |
| `rss.decode(text, {max})` | An RSS 0.9x, 1.0 or 2.0 feed, or an Atom feed: `{title, link, description, updated, items}`, each item `{title, link, id, date, summary, image}`, in the feed's order, at most `max` (100 by default, at most 1000). Dates are `os.time()` seconds; titles and summaries are plain text, HTML taken out; `image` is the address of an enclosure, a thumbnail or the like. |
| `ics.decode(text, {from, to, max})` | An iCalendar file: `{name, events}`, each event `{summary, location, description, uid, start, finish, allDay, recurring}`, sorted by `start`. With `from` and `to` (`os.time()` seconds, at most a year apart), each occurrence inside that window: recurring events expanded (`FREQ` from `DAILY` to `YEARLY`, with `INTERVAL`, `COUNT`, `UNTIL`, `BYDAY`, `BYMONTHDAY`, `BYMONTH`, `WKST`), with `RDATE`, `EXDATE` and changed and cancelled occurrences, at most `max` (200 by default, at most 2000). Without them, each event once, as written. Times in a time zone the file defines are read in it; an all-day event starts at this computer's midnight of its day. |

```lua
local res = fetch("https://example.com/news.xml")
if res and res.ok then
  local feed, why = rss.decode(res.body, { max = 5 })
  if feed then Store.headlines = feed.items else print("cannot read the feed: " .. why) end
end
```

<a id="network-picture"></a>

### Pictures from the network

The background script can turn an image it fetched into a picture the markup shows. `picture(bytes, side)` decodes the bytes in the background script's own isolated process (PNG, JPEG, WebP, BMP, and a GIF's first frame; made smaller first beyond 24 million pixels) and gives a value the store keeps, with its width and height; or `nil` and why. `side` is the most pixels on the longer side, 16 to 1024, 512 by default. Fetch the bytes with `binary = true`:

```lua
local res = fetch("https://example.com/cover.jpg", { binary = true })
if res and res.ok then
  Store.cover = picture(res.body, 256)   -- the store keeps the last one if this fails
end
```

```svelte
{#if Store.cover}
  <img src={Store.cover} style="width: 2em; height: 2em; object-fit: cover; border-radius: 0.2em"/>
{/if}
```

- A picture is a piece of text: declare the store key that holds one as a `<text>`, such as `<text id="cover"/>` (with no default, so that it is `nil` until there is a picture).
- Only the picture's pixels leave the background process. AnimeLogon keeps them beside the component's data, for every person's lock screen and the sign-in screen at startup, so the last picture shows there too.
- A component keeps at most 64 pictures, 16 million pixels in all; one the store no longer names goes after two minutes. One run makes at most 24.
- A `<fetch type="image">` does all of this without a script.

<a id="namespace"></a>

## Talking to other programs

A sync script, another app's plug-in or a scheduled task can talk to components through `animelogon.exe` on the command line: call an action a component declares and get its answer, or hear the events it sends. A sync tool, say, hands tasks to a component on the lock screen, and hears when the person ticks one there.

<a id="namespace-directions"></a>

### Four directions

| Direction | Written | Answered |
|---|---|---|
| Interface on the lock screen → background script | The background script defines `function Service.x(…)`; the markup or the interface script calls `Service.x(…)` | Yes |
| Background script → interface on the lock screen | `<signal name="x" handler={fn}/>`; the background script calls `Signals.x(value)` | No, a notice |
| Other program → background script | An `<action>` in `<namespace>`; `animelogon.exe call` | Yes, with text |
| Background script → other program | An `<event>` in `<namespace>`; the background script calls `Events.x(text)` | No |

The first two are inside the component; see [The background script](#backend-calls) and [The interface script](#frontend-signal). This page is about the other two.

<a id="namespace-namespace"></a>

### namespace

```svelte
<namespace name="you.today">
  <action name="set-tasks" handler={Service.setTasks} description="A sync tool replaces the task list"/>
  <event name="ticked" description="A task was ticked on the lock screen"/>
</namespace>
```

- `name`: parts joined by `.`, each a lowercase letter then lowercase letters, digits and `-`; at most 64 characters. Start it with your own name, such as `you.today`.
- A component has at most one namespace, and it is the component's alone: the import refuses one that an installed component already has, and says which.
- It holds at least one `<action>` or `<event>`, at most 16 of each. Each needs a `description`, which the install confirmation keeps behind a ⋯ button beside it.
- It needs a background script.

<a id="namespace-actions"></a>

#### action

An `<action>` is what other programs call:

- `name`: a lowercase letter, then lowercase letters, digits and `-`, such as `set-tasks`.
- `handler`: a function of the background script, written `handler={Service.<name>}`.
- The handler takes a string (at most 64 KB) and returns a string as its answer, or `nil, "why"` for a failure.

```lua
-- A sync tool runs: animelogon.exe call you.today set-tasks "[{\"title\":\"Buy milk\"}]"
function Service.setTasks(text)
  local tasks, why = json.decode(text)
  if not tasks then return nil, why end
  Feed.tasks = tasks              -- checked against the list's fields: a wrong one stops here
  return "ok"
end
```

<a id="namespace-events"></a>

#### event

An `<event>` is what the component sends other programs:

- `name`: a letter, then letters, digits and `_`, in camelCase (such as `taskDone`), because the background script calls it as `Events.<name>`.
- The background script sends it with `Events.ticked(text)`; `text` is a string of at most 16 KB.
- A component sends at most 10 events at once, then one a second.

```lua
onChange(function(object, keys, from)
  if object == "Feed" and from == "screen" then
    Events.ticked(json.encode(Feed.tasks))
  end
end)
```

<a id="namespace-cli"></a>

### The command line

Any program in a signed-in person's session can run these. What goes back and forth is always text.

<a id="namespace-call"></a>

#### call

```text
animelogon.exe call <namespace> <action> <text>
animelogon.exe call <namespace> <action> -        (reads the text from standard input)
```

Hands the text to the action's handler, and prints the answer on standard output.

- It works only while the component's background script runs: while somebody has locked the computer and the screen shows the component.
- When the background script is not running, it returns at once with exit code `6`; nothing is queued. A program that wants to try again does so itself.
- One person may call one namespace 10 times at once, then once a second.

| Exit code | Meaning |
|---|---|
| `0` | The handler answered, and the answer is printed. |
| `1` | The AnimeLogon service could not be reached (it is not installed or not running), or the connection was lost. |
| `2` | The command line is not as `call` takes it. |
| `3` | The text could not be read, or is longer than 64 KB. |
| `4` | No installed component has the namespace, or the namespace has no such action. |
| `5` | The handler failed; its reason is printed. |
| `6` | The component's background script is not running now; try again later. |
| `7` | Too many calls; try again in a moment. |
| `8` | The background script did not answer in time. |

<a id="namespace-listen"></a>

#### listen

```text
animelogon.exe listen <namespace> <event> [--once]
```

Prints each event the component sends as one line of standard output: a JSON string, in ASCII, other characters as `\u` escapes.

- Events wait for a listener: those sent while nothing listens are printed, oldest first, when `listen` next runs.
- Each event is printed for one listener, and only to the person on whose lock screen it happened; an event from the sign-in screen at startup goes to anybody.
- AnimeLogon keeps at most 256 events for a person, and drops the oldest first. An event is taken away once printed; one that could not be written stays for the next listener.
- With `--once`, it exits with `0` after the first event. Otherwise it runs until it is ended; when the service goes away (an update, say) it connects again for a minute and then exits with `1`. It exits with `1` when the service cannot be reached, and with `2` for a command line it does not take.

<a id="namespace-powershell"></a>

#### From PowerShell

`animelogon.exe` is a Windows program, not a console program. PowerShell waits for it, and sets `$LASTEXITCODE`, only when its output is piped:

```powershell
$animelogon = "$env:ProgramFiles\AnimeLogon\animelogon.exe"
$OutputEncoding = [System.Text.UTF8Encoding]::new($false)   # write standard input as UTF-8
Get-Content tasks.json -Raw -Encoding UTF8 | & $animelogon call you.today set-tasks - | Out-Host
& $animelogon listen you.today ticked | ForEach-Object { $_ | ConvertFrom-Json }
```

Hand text with quotes in it, such as JSON, through standard input (`-`): Windows PowerShell 5.1 does not escape the double quotes in arguments it passes to other programs.

In a batch file `cmd` waits for it; at a `cmd` prompt, use `start /wait`. Programs that start it with pipes of their own, such as Node.js `child_process` or Python `subprocess`, need nothing more.

<a id="namespace-security"></a>

### Security

Any program in a signed-in person's session can call any namespace and hear any event. AnimeLogon checks every write against the component's declarations, and a call from outside reaches only the handlers the component declares, never its data directly. The install confirmation lists each of a component's actions and events with their descriptions.

<a id="permissions"></a>

## Permissions and the install confirmation

Everything a component does beyond showing things must be declared first. A capability that is not declared does not exist: used in the markup it is refused at import, and used in a script it is an error on that line. The person sees a summary of these declarations before installing the component.

<a id="permissions-permissions"></a>

### permissions

```svelte
<permissions>
  <http url="https://api.open-meteo.com/v1/*" description="Fetches the weather for the place you choose"/>
  <http host={Feed.ha} description="Your Home Assistant"/>
  <websocket url="wss://stream.example.com/*" description="Live scores"/>
  <keys key="space" action={turn(1)} description="Space turns to the next page"/>
  <system allow="volume brightness" description="The bell turns the sound down"/>
  <media allow="read cover pause" description="Shows what is playing, and pauses it"/>
  <notifications allow="read" description="Shows how many notifications wait"/>
  <calendar allow="read" description="Shows your next meeting"/>
  <focus allow="read" description="Hides itself during a focus session"/>
  <user allow="picture" description="Shows your account picture"/>
</permissions>
```

- Every entry needs a `description` (at most 200 characters) saying what it is for. The install confirmation keeps it behind a ⋯ button beside the entry, and shows it in a bubble marked as written by the component's author.
- `<permissions>` may be written more than once; the entries add up. Each kind of `allow` declaration (`<media>`, say) is written once.
- Its attributes are literals and references only, never expressions.

| Element | What it allows |
|---|---|
| `<http url>`, `<http host>` | Addresses `fetch` and `<fetch>` reach; see [Declaring addresses](#network-addresses). |
| `<websocket url>`, `<websocket host>` | Addresses `ws.connect` reaches. |
| `<keys key action>` | Taking a key; see [Keys](#interaction-keys). |
| `<system allow>` | `volume`: `System.setVolume`, `stepVolume`, `toggleMute` and a slider on `System.volume`; `brightness`: `System.setBrightness`, `stepBrightness` and a slider on `System.brightness`. |
| `<media allow>` | `read`: `Media`'s data but the cover; `cover`: `Media.cover`; control: `play`, `pause`, `toggle`, `next`, `previous`, `seek`, `progress` (`setProgress`, `stepProgress` and a slider on `Media.progress`). |
| `<notifications allow="read">` | `Notifications`. |
| `<calendar allow="read">` | `Calendar`. |
| `<focus allow="read">` | `Focus`. |
| `<user allow="picture">` | `User.picture`. |

The words of `allow` are apart by spaces, each once.

**Private data.** `Media`, `User.picture`, `Notifications`, `Calendar` and `Focus` come from the session of the person who locked the computer. They must be declared even when only the markup reads them; undeclared, those objects are empty.

**Methods that need no declaration.** The methods of `Screen`, `Component` and `Wallpaper` need no declaration and are not on the install confirmation; see [Built-in methods](#interaction-methods).

<a id="permissions-other"></a>

### Other declarations of capabilities

These declarations extend what a component can do too, and are on the install confirmation:

- `<namespace>`: what other programs may call, and what events they hear; see [Talking to other programs](#namespace).
- `<feed>`: data shared by everyone, tokens, and the person's own server; see [Data](#data-feed).
- `<sound>` and a button's `sound`: playing sounds; see [Sounds](#interaction-sound).
- The two kinds of `<script>`: the background script and the interface script.

<a id="permissions-confirmation"></a>

### The install confirmation

Before a component, or a theme that brings components, comes in, the app shows Review component permissions, listing what each component can do on the lock screen as its declarations say. Nothing is installed until the person selects Install. A component that declares none of this shows no such dialog. The component's details in the component library list the same Permissions.

Under each entry the dialog shows AnimeLogon's own words for the permission and what it names: addresses, keys, actions. What the component's author wrote in `description` is behind a ⋯ button, shown in a bubble headed Written by the component's author. The Permissions in the component library's details are shown the same way.

| Shown as | From |
|---|---|
| What's playing | `<media allow="read">` |
| Album cover | `<media allow="cover">` |
| Account picture | `<user allow="picture">` |
| Notifications | `<notifications allow="read">` |
| Calendar | `<calendar allow="read">` |
| Focus and Do not disturb | `<focus allow="read">` |
| Media control | control words in `<media allow>` |
| System volume | `<system allow="volume">` |
| Screen brightness | `<system allow="brightness">` |
| Keys | `<keys>`, each key |
| Sounds | `<sound>` or a button's `sound` |
| Background script | `<script lang="lua" context="service">` |
| Interface script | `<script lang="lua">` |
| Internet access | Internet addresses, each listed |
| Local network access | Local-network addresses, each listed |
| Programs on this computer | This computer's addresses (`localhost`, `127.0.0.1`, `[::1]`), each listed |
| Your own server | `host={Feed.<id>}` |
| Shared component data | `<feed>` |
| Access tokens | `<secret>`, listing the tokens it uses |
| Called by other programs | `<action>`s in `<namespace>`, each listed |
| Events | `<event>`s in `<namespace>`, each listed |

The confirmation is shown at every import, a new version of the same component's too. `parser` prints the same list.

<a id="translation"></a>

## Translation

<a id="translation-two-languages"></a>

### Two places, two languages

A component's words show in two places, each looking them up in the same tables in its own language:

| Words | Shown in | In which language |
|---|---|---|
| The name and the description; settings' `label`, `detail` and options; groups' names; the Component data page's modules; what permissions are for | The component library, the theme editor, the Component data page, the install confirmation | The settings app's language |
| What the component draws (what `t()` gives) | The lock screen, previews in the settings app | The lock screen language |

The lock screen language is Lock screen language in the Clock section of the settings app, Regional format by default. The time, the date and the components' words are all in it.

An author writes one set of tables, which both places use.

<a id="translation-meta"></a>

### Name, description and the language written in

```svelte
<meta format="2" lang="zh-CN" name="问候" description="按一天中的时段问候。" author="Your name" category="text"/>
```

| Attribute | Description |
|---|---|
| `lang` | The language the file's words are written in, a BCP 47 language tag such as `zh-CN`, `en`, `ja` or `zh-Hant`. Required when the component has `<strings>`. |
| `description` | What the component is, in a sentence or two: plain text of 1 to 200 characters, on one line, without spaces at either end. Its card in the component library shows the first two lines; the details panel and the install confirmation show all of it. |

The name and the description are written in the component's own language, and translated through the tables as any other words are.

<a id="translation-strings"></a>

### strings

`<strings>` is one language's table, at the top of the file beside `<settings>`:

```svelte
<strings lang="en">
  <string key="问候">Greeting</string>
  <string key="按一天中的时段问候。">Greets you for the time of day.</string>
  <string key="早上好">Good morning</string>
  <string key="还有 {count} 天" one="{count} day to go">{count} days to go</string>
</strings>

<strings lang="ja">
  <string key="问候">あいさつ</string>
  <string key="早上好">おはようございます</string>
  <string key="还有 {count} 天">あと {count} 日</string>
</strings>
```

- **The key is the words as written.** `label`, `detail`, `name` and `description` are written in the component's own language as usual; where a table has the same key, its words are shown instead, and otherwise the words as written.
- Keys of your own (such as `greeting.title`) work the same way: write `label="greeting.title"` and give the component's own language a table too.
- One table for each language (tags compared without regard to case). Keys are unique within a table. A key and its words are at most 1000 characters.
- White space at either end of the words is dropped, and white space that breaks a line becomes one space, so long words may be written over several lines. Write `<` and `&` as `&lt;` and `&amp;`; a table holds nothing but `<string>`s.
- `{name}` is a placeholder, filled in from `t()`'s arguments. A translation may use only the placeholders of the words it translates.
- A table may be in a file of its own, imported whole with `<import>`, to hand to a translator:

`greeting/component.alc`:

```svelte
<meta format="2" lang="zh-CN" name="问候"/>
<import file="strings-ja.alc"/>

<div><p>{t("问候")}</p></div>
```

`greeting/strings-ja.alc`:

```svelte
<strings lang="ja">
  <string key="问候">あいさつ</string>
</strings>
```

<a id="translation-plurals"></a>

#### Plurals

The words between the tags are the form `other`; the attributes `zero`, `one`, `two`, `few` and `many` give the other forms, chosen by the argument `count` under the language's CLDR rules:

```svelte
<strings lang="pl">
  <string key="还有 {count} 天" one="Został {count} dzień" few="Zostały {count} dni" many="Zostało {count} dni">Zostało {count} dnia</string>
</strings>
```

- Each attribute must be a form the language has: English has `one`, Japanese and Chinese none (the words between the tags alone), Polish and Russian `one`, `few` and `many`. `parser check` reports any other.
- The rules come from the ICU that comes with Windows (Windows 10 1903 and later). Without it, the words between the tags are always used.
- Where the component's own language needs plural forms too, give it a table holding just those strings.

<a id="translation-choosing"></a>

### Which table

For the language to show (the app's language or the lock screen language), the words as written count as a table too, the table of `<meta lang>`. The tables are looked for in this order:

1. A table of the same language and script: the same tag first (`en-GB`), then the language alone (`en`), then another region's. `zh-TW`, `zh-HK` and `zh-MO` are written in Traditional characters (`zh-Hant`); `zh-CN`, `zh-SG` and `zh` in Simplified (`zh-Hans`).
2. Any table of the same language (Simplified where Traditional is asked for and there is none).
3. The `en` table.
4. The words as written.

**One string at a time:** a string the chosen table lacks is looked for down the same list, ending with the words as written. Where the settings app comes to the words as written and AnimeLogon has words of its own for them (a common setting's name such as 「颜色」, Color), it shows AnimeLogon's.

<a id="translation-t"></a>

### t()

```svelte
<p>{t("早上好")}</p>
<p>{t("还有 {count} 天", {count = left})}</p>
```

- `t(key, args)` gives `key`'s words in the lock screen language. `args` is a table that fills in the placeholders; its `count` chooses the plural form.
- It works in expressions, in interface scripts and in background scripts.
- The key may be worked out: `t(names[i])`. It is looked up in the component's own tables only.
- Where no table has it, `t` gives the key itself, its placeholders filled in.
- In an expression, `t(…)` is the function only where it is called, so `{@const t = …}` and `{#each list as t}` work as before. In a script, `t` is a reserved global function: `local t` is fine, and setting the global `t` is an error.
- What it gives changes only with the language, so it costs no extra redrawing.

<a id="translation-locale"></a>

### Locale

`Locale` gives the lock screen language and the region's ways, in the markup and in both scripts:

| Field | Value |
|---|---|
| `Locale.language` | The lock screen language, such as `en-GB`; the same as `Time.language`. |
| `Locale.resolved` | The language of the table `t()` chose; `<meta lang>` where it shows the words as written. Lay out by this rather than by `language`: a Japanese reader of a component without a Japanese table reads English. |
| `Locale.region` | The region, such as `GB` or `CN`. |
| `Locale.hour12` | Whether the clock shows 12 hours: as Time format says, and where it follows the regional format, as that does. |
| `Locale.firstWeekday` | The day a week starts on, 1 for Monday to 7 for Sunday, as the language's regional format has it. |
| `Locale.units` | `metric` or `us`, as the language's regional format measures. |

```svelte
{#if Locale.resolved == "ja"}
  <p class="vertical">{t("早上好")}</p>
{:else}
  <p>{t("早上好")}</p>
{/if}
```

Branches that only swap words become `t()`; branches that say things differently in each language (how each tells the time, say) test `Locale.resolved`.

<a id="translation-checks"></a>

### Checks

`parser check`, and the import, check that:

- `<meta lang>` and `<strings lang>` are BCP 47 language tags, and a component with `<strings>` has `<meta lang>`;
- `<meta description>` is plain text of 1 to 200 characters;
- each language has one table, a table's keys are unique, and no words are empty;
- a translation's placeholders are among those of the words it translates;
- plural attributes are CLDR forms the table's language has.

<a id="packaging"></a>

## Publishing and theme packages

<a id="packaging-library"></a>

### In the component library

The app's Components page lists every installed component by category, with a preview of each. `<meta>` gives the category and the preview image:

```svelte
<meta format="2" name="Today" author="Your name" category="tasks" preview="assets/preview.png"/>
```

`category` is one of these words:

| `category` | Category |
|---|---|
| `time` | Time and date |
| `weather` | Weather |
| `media` | Media and music |
| `tasks` | Schedule and tasks |
| `system` | System status |
| `text` | Text and greetings |
| `picture` | Pictures and decoration |
| `control` | Controls |

The description in `<meta description>` shows on the component's card (its first two lines) and in the details panel, in the app's language from the component's own tables; see [Translation](#translation-meta).

A component that gives no category, or a word this version does not know, is listed under Other. Where a component came from (built in, installed on its own, with a theme or a plug-in) and its permissions are worked out by AnimeLogon, not declared.

`preview` names an image in `assets/`, shown in place of the component as it draws: a screenshot of it on a lock screen, at 16:10 or wider. Without one, AnimeLogon draws the component on its own over the wallpaper in use, with made-up battery and music and with its Feed modules' samples; the component library never starts a background script.

<a id="packaging-samples"></a>

### Samples

A Feed module gives its sample as `sample`, and a list as `<item>`s whose attributes are its fields' samples:

```svelte
<feed>
  <text id="city" label="City" sample="Shanghai"/>
  <list id="tasks" label="Tasks">
    <text id="title" label="Task" required="true"/>
    <toggle id="done" label="Done"/>
    <item title="Hand in the report" done="true"/>
    <item title="Call home"/>
  </list>
</feed>
```

- A sample is written as the value it stands for: a toggle's `true` or `false`, a number, a place's `"lat,lon"` or `"lat,lon,name"`, any other module's text as it is.
- A sample is a value the module takes. A list gives at most 20 items.
- Samples are only for the previews of the component library and the theme editor: they are never written to the Feed and never shown on the lock screen.

<a id="packaging-alcomp"></a>

### Packing an .alcomp

```powershell
parser pack my-component my-component.alcomp
```

`parser` checks the folder as an import would, then writes the `.alcomp` file. A component's folder can also be shared as it is, for others to import its `component.alc`.

No file name in a component or theme package, and no part of its path, is a name Windows keeps for a device: `con`, `prn`, `aux`, `nul`, `com1` to `com9` and `lpt1` to `lpt9`, in any case, with or without an extension (such as `nul.png` or `components/con.alcomp`). Windows 10 cannot make such a file, so the import refuses it and says why.

A component is installed by:

- double-clicking its `.alcomp` file;
- Import… in Components, choosing the `.alcomp` file or the `component.alc` in the component's folder;
- Add component in the theme editor.

The [install confirmation](#permissions-confirmation) comes first. Components are kept where only administrators can write, because the lock screen shows them before anyone signs in, so Windows asks for administrator approval once when one is installed for real. Importing in a sandbox window needs no approval; see [Developing and debugging](#tools-sandbox).

<a id="packaging-manifest"></a>

### The manifest

`parser pack` writes a `manifest.json` into the `.alcomp`, worked out from `component.alc`, for whatever shows packages without reading components, a store or a web page, to show the name, the description and the permissions. When the settings app exports a theme package, each `.alcomp` in it carries the same.

`manifest.json`:

```json
{
  "manifest": 1,
  "format": 2,
  "lang": "zh-CN",
  "text": [
    {"lang": "zh-CN", "name": "问候", "description": "按一天中的时段问候。"},
    {"lang": "en", "name": "Greeting", "description": "Greets you for the time of day."},
    {"lang": "ja", "name": "あいさつ", "description": "Greets you for the time of day."}
  ],
  "author": "Your name",
  "category": "text",
  "preview": "",
  "permissions": [
    {"id": "network", "of": ["https://api.met.no/*"]},
    {"id": "backend", "of": []}
  ],
  "sha256": "…"
}
```

| Field | What it holds |
|---|---|
| `manifest` | The version of the manifest's layout, now `1`. |
| `format` | The component format, `2`. |
| `lang` | `<meta lang>`; empty where it says none. |
| `text` | The name and the description in each language: the language it is written in first, then each `<strings>` table's, in the order written. Each language's words are what a reader in that language sees: a string a table lacks is taken in [the order tables are chosen](#translation-choosing), so above the Japanese table has no description and the English one is given. |
| `author`, `category`, `preview` | `<meta>`'s attributes of those names; empty where not given. |
| `permissions` | What the [install confirmation](#permissions-confirmation) lists, in its order: `id` the line, `of` the addresses, keys or namespace calls it is about; the author's words for them are left out. |
| `sha256` | The SHA-256 of `component.alc`, 64 lowercase hex digits. |

- The manifest comes from packing; never write one by hand: `parser check` and `parser pack` report a component folder that holds a `manifest.json`.
- An import still reads the whole component, and compares the manifest with it: a package without one, or with one that says anything else (its permissions too), is refused. So a manifest cannot misstate what a component may do.
- Reading a manifest needs nothing of the component format. A later version may add fields, which a reader passes over; a manifest of a later `manifest` version needs a newer AnimeLogon.

<a id="packaging-updating"></a>

### Revising a published component

When revising a component people already use, keep their adjustments working:

- **Keep settings' ids.** What the person and themes set is kept by `id`.
- **Add new panels after the existing ones.** Where the person moved a panel and how large they made it is kept by the panels' order.
- **Changes to the store's declaration reach the data kept.** Keys taken out go, and keys whose type changed go back to their defaults.
- **A namespace is the component's alone.** Another component with the same namespace is refused.

<a id="packaging-theme-package"></a>

### Shipping components in theme packages

A theme package (`.altheme`) can carry components, to be shared with the wallpaper. In its `theme.xml`, `<component>` places a component and `<set>` gives the placement's settings:

`theme.xml`:

```xml
<?xml version="1.0" encoding="utf-8"?>
<theme format="2" name="Evening" author="Your name">
  <wallpaper ref="wallpaper.mp4" fit="fill"/>
  <component id="clock" ref="clock">
    <set key="p1.anchor" value="bottom-left"/>
    <set key="time.weight" value="300"/>
  </component>
  <component id="today" ref="components/today.alcomp">
    <set key="ink" value="#FFE0B0"/>
  </component>
</theme>
```

- `<component id ref visible?>`, at most 64 in a theme.
  - `id` names this placement: a lowercase letter, then lowercase letters, digits and `-`, at most 16 characters, unique in the theme, and never `wallpaper` or `fit`. One component may be placed several times under different ids.
  - `ref` is a built-in component's id (`parser builtin` lists them all) or a file in the package, `components/<name>.alcomp`, where `<name>` is 1 to 32 characters of lowercase letters, digits, `_` and `-`, starting with a letter or digit. A theme that places a format 2 component, or a built-in component other than the five AnimeLogon 1.0 has (`clock`, `battery`, `media`, `countdown`, `spectrum`), says `format="2"`.
  - `visible`: `true` (the default) or `false`.
- `<set key value>`, at most 128 for a component. `key` is:
  - a setting's key: `<id>` for a top-level setting, `<group>.<id>` for one in a group;
  - a panel's place, size, rotation, tilt, entrance delay and whether it is pinned: `p1.anchor`, `p1.offset-x`, `p1.offset-y`, `p1.margin`, `p1.size`, `p1.rotate`, `p1.rotate-y`, `p1.rotate-x`, `p1.perspective`, `p1.plane`, `p1.reflection-plane`, `p1.delay`, `p1.pin` (`p1` is the first panel, and so on; a panel with `resize="none"` has no `size`), and `p1.width`, `p1.height` for a panel with `resize="free"`.

  Values a component does not take are ignored when the theme is shown. To see a built-in component's setting keys, print its `component.alc` with `parser builtin clock`. A theme that gives a key of format 2's own (a setting in a group, `<group>.<id>`, or an id with `_`) says `format="2"` too: AnimeLogon 1.0 does not know those keys.
- In the package, each format 2 component is its own `.alcomp` file in `components/`, stored as it is, at most 256 MB each, and at most 1 GB in total with their pictures and sounds decoded.

Pack the theme's folder into a theme package:

```text
evening\
  theme.xml
  wallpaper.mp4
  components\
    today.alcomp
```

```powershell
parser pack evening Evening.altheme
```

An `.altheme` is a zip file whose entries are stored without compression. For its wallpaper, background music, layers and fonts, see [Theme package format](theme-package.md). `parser check Evening.altheme` checks a finished package as the import does, and reports `<set>` values its components do not take.

<a id="tools"></a>

## Developing and debugging

<a id="tools-sandbox"></a>

### The sandbox

A sandbox is an AnimeLogon window that works on separate data (themes, components, settings), for testing: importing there needs no administrator approval, and the lock screen never uses it.

```powershell
& "$env:ProgramFiles\AnimeLogon\animelogon.exe" --sandbox D:\component-test
```

Import a component in the sandbox and place it in a theme to see it in the preview, change its settings and fill in its data on the Component data page. Give `--sandbox` and an `.alcomp` file together on the command line to import the package straight into the sandbox:

```powershell
& "$env:ProgramFiles\AnimeLogon\animelogon.exe" --sandbox D:\component-test D:\my-component.alcomp
```

The app's previews run no scripts and fetch nothing. To run a background script, an interface script or a `<fetch>`, use [alc dev](#tools-alc).

<a id="tools-alc"></a>

### alc

alc is the command line for developing components and theme packages. It knows nothing of the formats itself: every check, package, picture and preview is the work of the parser of the AnimeLogon installed on the computer (`parser.exe`, installed from AnimeLogon 1.1 on), so what alc accepts is what that AnimeLogon accepts.

```powershell
irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex   # install it
alc update                                                   # bring it up to the newest version
alc info                                                     # the AnimeLogon, parser and WebView2 it found
alc lsp                                                      # the language server, for an editor (AnimeLogon 1.2 on)
alc new my-clock --template clock                            # a folder from a template (alc templates lists them)
cd my-clock
alc dev                                                      # see parser dev below; type help in it for its commands
alc check                                                    # as an import checks it
alc shot -o out.png                                          # no window: saves what it shows
alc pack                                                     # into .alc\build\my-clock.alcomp
alc app                                                      # packs it and opens it in the app's sandbox, as a person would import it
```

- alc works on the project the folder is in: the nearest folder upwards with `component.alc` or `theme.xml`, stopping at one with `.git`. Run in `assets\` it works on the same project.
- While `alc dev` runs, its terminal takes the session's commands typed without `alc dev`: `feed get|set|remove|samples`, `secret <module> <value>`, `call <namespace> <action> [text]`, `listen <namespace> <event> [--once]` (until `unlisten`), `reload`, `shot [file]` and `quit`; `help` lists them. After `feed set <key>`, `call <namespace> <action>` and `secret <module>` the rest of the line is taken as typed, so JSON needs no quotes. Up and Down bring back earlier lines, and Tab completes a command. Another terminal gives the session the same commands after `alc dev`: `alc dev feed set <key> <json|->`, `alc dev call <namespace> <action> [text|-]`, `alc dev listen <namespace> <event>`, `alc dev quit` and so on, where `-` reads the value from stdin. A script or an agent that runs `alc dev` with its input or output redirected reaches it the same way, as such an `alc dev` takes no commands itself. A project folder named like one of the commands is given to `alc dev` as `.\feed`.
- alc keeps its work in the project's `.alc\`, which can be deleted whole and is not to be committed; `alc new` puts it in `.gitignore`.
- Every command takes `--json`. `alc help <command>` says how each is used.
- Where GitHub is out of reach, use a mirror: an `https://` address under which the files of the release `alc-latest` are found by their own names (`install.ps1`, `alc-x64.exe`, `alc-arm64.exe`, `SHA256SUMS.txt`). Set `$env:ALC_MIRROR = '<mirror>'`, then run `irm "$env:ALC_MIRROR/install.ps1" | iex`; the install script keeps it as your `ALC_MIRROR` environment variable, and `alc update` downloads from it too (or `alc update --mirror <mirror>`). Given a mirror, only the mirror is used, and the files are checked against its own `SHA256SUMS.txt`. A released alc is signed, and a signed alc updates itself only to a file whose signature Windows trusts and that comes from the same publisher, whichever source it came from; when it refuses a download, install alc again with `install.ps1`.
- With a build of AnimeLogon from source, set `ALC_PARSER` to `build\x64\bin\Release\parser.exe` and alc uses that parser.

<a id="tools-build"></a>

### The development tools

`parser` is installed with AnimeLogon from 1.1 on, as `parser.exe` in its install folder, and alc runs that one. The commands below call it `parser`; run it by its path in the install folder, for instance `& "$env:ProgramFiles\AnimeLogon\parser.exe" check my-component`.

`skin_preview` and `feed_cli` are built with AnimeLogon's source code, not shipped with its installer; such a build has a `parser` of its own as well. [Building AnimeLogon](https://github.com/helloyork/AnimeLogon/blob/develop/documentation/building.md) in its repository says how; the programs end up in `build\x64\bin\Release\`:

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release --target parser skin_preview
```

<a id="tools-parser"></a>

### parser

The parser: AnimeLogon's own readers, checking components and theme packages as an import does, with the file and line of each error.

```powershell
parser check my-component                     # a component's folder (or its component.alc)
parser check my-component.alcomp              # a packed component
parser pack my-component my-component.alcomp  # checked, then packed
parser check theme-folder                     # a theme package's folder
parser pack theme-folder out.altheme
parser builtin clock                          # a built-in component's component.alc, to start from
parser builtin clock --lang en                # the same with its words in English alone, half as long
parser templates                              # the templates a new project can start from
parser template clock my-clock                # the clock template, written into the folder my-clock
```

- What begins with a dot in a folder (`.alc\`, `.git\`, `.gitignore` and the like) is neither checked nor packed, and the same folder always packs into the same bytes.
- Every command takes `--json`, for editors and scripts to read what it says.
- It decodes every asset, and says how an animated image plays and which parts a Lottie animation names. It warns of a `segment` naming a part the image does not have.
- It prints the component's [install confirmation](#permissions-confirmation).
- It notes things to look at: a ready-made group outside `<properties>`, a ready-made group no panel names, functions the markup calls that a script does not seem to define, and the like.
- It warns of what is accepted and then shows nothing, or not what was meant: a value in a style that its property never takes, such as a length without a unit; an expression in a `style="..."` that can be `nil`, `true` or `false`; a font's name without quotes; a field an object does not have, such as `{Time.txt}`; a picture that is not in `assets/`; a `<number>` whose slider moves in steps too large for its default. Each warning says what to write instead.

<a id="tools-templates"></a>

#### Templates

`alc new <folder> --template <name>`, or `parser template <name> <folder>`, starts a component from one of these:

| Template | What it is |
|---|---|
| `minimal` | Words of the person's own in a colour they pick: the smallest start. |
| `clock` | The time and date in a corner, with settings for the seconds, the colour and the corner. |
| `adjustable-clock` | The time and date, each with a text style of its own, and text effects, a shadow and a background plate: the ready-made groups. |
| `picture-ring` | A picture the person chooses, with the sound that plays as bars around it. |
| `todo` | Tasks filled in on the Component data page and ticked on the lock screen, with a background script. |
| `weather` | The temperature from a public weather service, with a `<fetch>` and no script. |
| `theme` | A theme package's folder. |

<a id="tools-skin-preview"></a>

### skin_preview

Draws a component over a picture, as on a lock screen or the sign-in screen at startup:

```powershell
skin_preview wallpaper.jpg out.png --skin my-component\component.alc --time 21:05:30 seconds=true
```

| Option | Description |
|---|---|
| `--skin <component.alc>` | The component to draw. Without it, the built-in clock. |
| `--startup` | As on the sign-in screen at startup, nobody signed in. |
| `--data sample` | Sample battery and music. |
| `--time 21:05:30`, `--date 2027-01-01`, `--hours 12`, `--locale ja-JP` | The clock's time, date, 12-hour clock and language. |
| `--store store.json` | A JSON object as the component's data (an array is a list, an object a table), as the Component data page would have filled it. |
| `--motion 0.5` | Draws the component 0.5 seconds after it appeared. Without it, animations show one frame, still, as in the app's previews. |
| `setting=value` | The placement's settings, such as `seconds=true` or `time.weight=300`. |

<a id="tools-dev"></a>

### parser dev and parser shot

`parser dev` runs a component from its folder on the desktop, with no lock screen and without installing it. Develop any component with a background script, an interface script, `<fetch>`es, Feed modules, a namespace or network addresses with it.

```powershell
parser dev my-component                                     # the folder that holds component.alc
parser dev my-component --startup --wallpaper D:\pictures\sea.jpg --display 2560x1440 rows=4
parser shot my-component out.png --seconds 5                # no window: runs 5 seconds, then saves the picture
```

- The window draws the component as the lock screen does, on a screen of the given size (the primary display's by default), over a dark, light or picture backdrop. Buttons hover, press, hold and call the background script; sliders drag; the one key a component may take each time the lock screen comes up goes to it. A press elsewhere or any other key would wake the lock screen, and the log says so.
- The background script, the interface script and the requests run as on a lock screen: in the same sandboxed processes (`backend.exe`, `frontend.exe`, `fetcher.exe`), with the same address limits. They run from your account, on your desktop; AnimeLogon itself never runs a component there.
- `<fetch>`es run in the background process as on a lock screen; run as the sign-in screen at startup, nothing is fetched. A `<fetch>` that names a setting keeps one result for each value, and the picture shows the placement's own; change the setting under **Settings** and it is fetched for the new value.
- Pictures the background script makes are checked, kept and let go as AnimeLogon does, in the session's own folder.
- Saving any file in the folder loads the component again and starts its scripts afresh; the store is kept. A `component.alc` with an error leaves the last good one on the screen and shows the error. Each version is checked as an import would check it. Changes to what begins with a dot (`.alc\`, `.git\` and the like) load nothing again.
- At the top of the panel, switch between **Lock screen** and **Start-up screen**, and make the background script stop (**Backend down**: calls answer `unavailable`, `Service.ready` is `false`) or the network go (**Network off**: every request fails with `failed`). **Restart** brings the screen up again and forgets the crash counts; **Empty store** empties the store and `Private`, as for a component just installed; **Sample data** writes the Feed modules' samples.
- The tabs: **Log** has what the scripts print and what the sandboxes and the screen say; **Calls & requests** lists each call with its answer and how long it took, each request with its status and size or why it failed, and how each `<fetch>` went; **Store** shows and edits the store and `Private`; **Feed** fills in each module with the Component data page's rules; **Namespace** calls the component's actions and shows the events it sends; **Settings** sets the placement's settings, which the background script hears in `onInstances`. Each line is printed in the console too.
- What the lock screen does to the machine (`System.setVolume(0.3)`, `Media.toggle()`, `Wallpaper.toggleMute()`) changes the sample data instead, so that what shows it moves; anything else is only logged. Sounds are not played.
- The session keeps the store, the pictures, `<var>` values, the crash counts and the tokens you fill in in the component folder's `.alc\dev` (`--scratch <folder>` for another), never in AnimeLogon's data. Tokens there are encrypted for your Windows account. The `.alc` folder can be deleted whole; do not commit it.
- A folder has one session at a time: running `parser dev` on it again brings the open window to the front.
- The session has a control pipe, through which another terminal fills in the Feed, calls actions and listens to events; only the account that started the session can connect to it.
- `parser shot` runs with no window or panel for `--seconds` (3 by default), saves the picture as a PNG and ends, printing the scripts' log: a way to look at a component from a script or an AI assistant. A component with `<fetch>`es is given up to `--wait` seconds more (15 by default), until the first request of each has ended and what it brought is drawn; any still unanswered by then are listed, and `--wait 0` does not wait. It uses `.alc\shot`; `--store store.json` starts it with a JSON object as the store.
- With `--json`, every line printed is a JSON object.

`parser dev` needs `backend.exe`, `frontend.exe`, `fetcher.exe` and `WebView2Loader.dll` beside it, as they are in AnimeLogon's install folder and in a build's `bin\Release` folder. Its panel needs the WebView2 runtime, which keeps the panel's browser data in `%LOCALAPPDATA%\AnimeLogon\dev\WebView2`.

<a id="tools-feed-cli"></a>

### feed_cli

`feed_cli read|write|remove <component id> …` reads and writes an installed component's Feed as the Component data page does, through the AnimeLogon service and its checks. `feed_cli --sandbox <folder>` works on a sandbox's components.

<a id="tools-troubleshooting"></a>

### Troubleshooting installed components

For a component with a background script or an interface script, its details on the app's Components page show Troubleshooting: when it last crashed, which script and why, and View logs, which shows each log read-only, with Copy.

| Log | File |
|---|---|
| Background script (lock screen) | `%LOCALAPPDATA%\AnimeLogon\backends\<component id>.log`: your own lock screens only; another person's are in their profile |
| Background script (sign-in screen at startup) | `%ProgramData%\AnimeLogon\logs\backends\<component id>.log` |
| Interface script | `%ProgramData%\AnimeLogon\logs\frontends\<component id>.log` |

A crash or timeout is a line of its own, such as `backend failure (2 in a row): a call was not answered within 10 seconds` or `frontend failure: …`; the details show the newest. Once a script has failed three times in a row, the details say it will not start until the component is updated. What a script prints itself never counts as a crash.

<a id="examples"></a>

## Examples

Every component on this page passes the import's checks and can be copied as it is. The pictures are drawn by `skin_preview`.

<a id="examples-dial"></a>

### Dial: absolute placing and turning

An analog clock whose hands turn with the time. The person can change its color, turn the second hand off, and adjust its shadow under Properties.

`dial/component.alc`:

```svelte
<meta format="2" name="Dial" author="Your name" category="time"/>

<settings>
  <color id="ink" label="Color" default="#FFFFFF"/>
  <toggle id="seconds" label="Second hand" default="true"/>
  <properties>
    <shadow blur="0.06" opacity="0.4"/>
  </properties>
</settings>

<div anchor="top-right" size="5" extend="shadow" class="dial" style:color={Settings.ink}>
  {#each {0, 30, 60, 90, 120, 150, 180, 210, 240, 270, 300, 330} as a}
    <span class="mark" style:transform={"rotate(" .. a .. "deg) translateY(-1.45em)"}></span>
  {/each}
  <span class="hand hour" style:rotate={Time.hour % 12 * 30 + Time.minute / 2 .. "deg"}></span>
  <span class="hand minute" style:rotate={Time.minute * 6 .. "deg"}></span>
  {#if Settings.seconds}
    <span class="hand second" style:rotate={Time.second * 6 .. "deg"}></span>
  {/if}
</div>

<style>
  .dial { position: relative; width: 4em; height: 4em; }
  .dial::before { content: ""; position: absolute; inset: 0.1em; border: 0.05em solid currentColor; border-radius: 50%; opacity: 0.5; }
  .mark, .hand { position: absolute; left: 2em; bottom: 2em; background: currentColor; transform-origin: 50% 100%; }
  .mark { width: 0.08em; height: 0.3em; margin-left: -0.04em; }
  .hand.hour { width: 0.12em; height: 1.1em; margin-left: -0.06em; border-radius: 0.06em; }
  .hand.minute { width: 0.07em; height: 1.6em; margin-left: -0.035em; border-radius: 0.035em; }
  .hand.second { width: 0.03em; height: 1.7em; margin-left: -0.015em; background: #FF6060; }
</style>
```

- The panel is a box 4 em square with `position: relative`; the marks and hands are placed absolutely with their foot at the middle, and `transform-origin: 50% 100%` turns them about it.
- The marks come from `{#each}`: `rotate(…) translateY(-1.45em)` moves each out to the edge, then turns it about the middle.
- The ring round the edge is a round border drawn by `::before`.
- The shadow is the ready-made `<shadow/>` group, which the panel names in `extend="shadow"`.

<a id="examples-water"></a>

### Water: counting without a background script

Each press adds a glass, and the count starts again each day. The interface script writes the store directly: one copy for the whole computer, pressed on anybody's lock screen, and on the sign-in screen at startup too. The install confirmation lists only Interface script.

`water/component.alc`:

```svelte
<meta format="2" name="Water" author="Your name" category="tasks"/>

<store>
  <number id="glasses" default="0"/>
  <text id="day" default="" max="10"/>
</store>

<script lang="lua">
  function drink()
    local today = os.date("%Y-%m-%d")
    if Store.day ~= today then
      Store.day = today
      Store.glasses = 0
    end
    Store.glasses = Store.glasses + 1
  end
</script>

<div anchor="bottom-right" size="3">
  {@const today = string.format("%04d-%02d-%02d", Time.year, Time.month, Time.day)}
  <button on:click={drink()}>{Store.day == today and Store.glasses or 0} / 8</button>
</div>

<style>
  button { font-variant-numeric: tabular-nums; transition: scale 0.1s; }
  button:active { scale: 0.95; }
</style>
```

<a id="examples-today"></a>

### Today: the Component data page, variables, fetching and a namespace

Shows the time, the weather and the tasks the person writes on the Component data page; pressing a task ticks it, buttons or the space bar turn the page, and the bell pauses the music or turns the volume down. A sync tool on the computer can replace the task list from the command line, and hears when the person ticks a task on the lock screen.

`today/component.alc`:

```svelte
<meta format="2" name="Today" author="Your name" category="tasks"/>

<settings>
  <color id="ink" label="Color" default="#FFFFFF"/>
  <toggle id="seconds" label="Show seconds" default="false"/>
  <place id="where" label="Place" default="31.23,121.47"/>
</settings>

<feed>
  <list id="tasks" label="Tasks" max="100">
    <text id="title" label="Task" max="200" required="true"/>
    <toggle id="done" label="Done"/>
    <item title="Hand in the report" done="true"/>
    <item title="Call home"/>
  </list>
</feed>

<store>
  <number id="ticked" default="0"/>
</store>

<var>
  <number id="page" default="1"/>
  <fetch id="wx" type="json" every="30m"
         url="https://api.open-meteo.com/v1/forecast?latitude={Settings.where.lat}&amp;longitude={Settings.where.lon}&amp;current=temperature_2m"/>
</var>

<permissions>
  <http url="https://api.open-meteo.com/v1/*" description="Fetches the weather for the place you choose"/>
  <media allow="read pause" description="The bell pauses what is playing"/>
  <system allow="volume" description="The bell turns the sound down when nothing plays"/>
  <keys key="space" action={turn(1)} description="Space turns to the next page of tasks"/>
</permissions>

<namespace name="you.today">
  <action name="set-tasks" handler={Service.setTasks} description="A sync tool on this computer replaces the task list"/>
  <event name="ticked" description="A task was ticked on the lock screen"/>
</namespace>

<script lang="lua" context="service">
  -- A sync tool runs: animelogon.exe call you.today set-tasks "[{\"title\":\"Buy milk\"}]"
  function Service.setTasks(text)
    local tasks, why = json.decode(text)
    if not tasks then return nil, why end
    Feed.tasks = tasks              -- checked against the list's fields: a wrong one stops here
    return "ok"
  end

  -- A task was ticked on the lock screen: tell whoever listens (animelogon.exe listen you.today ticked)
  onChange(function(object, keys, from)
    if object == "Feed" and from == "screen" then
      Events.ticked(json.encode(Feed.tasks))
    end
  end)
</script>

<script lang="lua">
  function turn(by)
    local pages = math.max(1, math.ceil(#(Feed.tasks or {}) / 5))
    page = (page - 1 + by) % pages + 1
  end

  function tick(i)
    local t = Feed.tasks and Feed.tasks[i]
    if not t then return end
    t.done = not t.done             -- written straight to the Feed: the Component data page shows it too
    if t.done then Store.ticked = Store.ticked + 1 end
  end

  function hush()
    if Media.state == "playing" then Media.pause() else System.setVolume(0.2) end
  end
</script>

<div anchor="top-left" size="4" label="Today" class="today" style:color={Settings.ink}>
  <p class="row">
    <span class="time">{Time.text}</span>
    {#if Settings.seconds}
      <span class="seconds">{string.format("%02d", Time.second)}</span>
    {/if}
    <span class="temp">{wx and wx.current and round(wx.current.temperature_2m) .. "°" or "--°"}</span>
  </p>
  <p class="date">{Time.date}</p>
  {@const p = page or 1}
  {#each Feed.tasks as t, i}
    {#if i > p * 5 - 5 and i <= p * 5}
      <button class="task" class:done={t.done} on:click={tick(i)}>{i}. {t.title}</button>
    {/if}
  {:else}
    <p class="task empty">Nothing to do today</p>
  {/each}
  <p class="row bar">
    <button on:click={turn(-1)}>‹</button>
    <span class="page">{p}</span>
    <button on:click={turn(1)}>›</button>
    <button class="hush" on:click={hush()}>&#xE74F;</button>
    <span class="ticked">{Store.ticked} done</span>
  </p>
</div>

<style>
  .today { padding: 0.4em 0.6em; border-radius: 0.35em; background: rgba(0, 0, 0, 0.25); backdrop-filter: blur(0.15em); }
  .row { display: flex; align-items: baseline; gap: 0.3em; }
  .time { font-weight: 600; font-variant-numeric: tabular-nums; }
  .seconds { font-size: 0.4em; opacity: 0.7; }
  .temp { font-size: 0.45em; opacity: 0.8; }
  .date { margin-top: 0.15rem; font-size: 0.35em; }
  .task { display: block; margin-top: 0.1rem; font-size: 0.4em; transition: scale 0.1s; }
  .task:active { scale: 0.97; }
  .task.done { text-decoration: line-through; opacity: 0.5; }
  .empty { opacity: 0.6; }
  .bar { margin-top: 0.15rem; font-size: 0.35em; }
  .page { opacity: 0.7; }
  .hush { margin-left: 0.5em; font-family: "Segoe Fluent Icons"; }
  .ticked { margin-left: 0.5em; font-size: 0.86em; opacity: 0.5; }
</style>
```

- Ticking needs no background script: the interface script writes `Feed.tasks[i].done` directly, and the Component data page shows it too.
- The page is kept in `<var>`'s `page`, read and set by its name; each placement has its own, and it is still there at the next lock screen. The markup's `{@const p = page or 1}` covers `page` being `nil` before the script first runs.
- The weather comes from a `<fetch>` in `<var>`, which no script sets, fetched for each placement's own Place setting.
- The background script does only what it must: answer calls from outside and send events out. A sync tool uses it like this:

  ```powershell
  $animelogon = "$env:ProgramFiles\AnimeLogon\animelogon.exe"
  $OutputEncoding = [System.Text.UTF8Encoding]::new($false)
  Get-Content tasks.json -Raw -Encoding UTF8 | & $animelogon call you.today set-tasks - | Out-Host
  & $animelogon listen you.today ticked
  ```

  where `tasks.json` holds something like `[{"title":"Buy milk"},{"title":"Pay the bills","done":true}]`.

<a id="examples-lights"></a>

### Lights: your server, a token and import

Lists the lights in Home Assistant, each switched on or off with a press. The person fills in the server's address and a long-lived access token on the Component data page.

`lights/component.alc`:

```svelte
<meta format="2" name="Lights" author="Your name" category="control"/>

<import file="feed.alc"/>

<permissions>
  <http host={Feed.ha} description="Reads and switches the lights in your Home Assistant"/>
</permissions>

<store>
  <list id="lights" max="20">
    <text id="entity" max="100"/>
    <text id="name" max="100"/>
    <toggle id="on"/>
  </list>
</store>

<script lang="lua" context="service">
  local function auth()
    return "Bearer " .. Secret.token:read()
  end

  local function load()
    if not Secret.token then Feed.status = "Fill in the access token" return end
    local res, why = fetch(Feed.ha .. "/api/states", { headers = { Authorization = auth() } })
    if not (res and res.ok) then
      Feed.status = "Cannot reach Home Assistant: " .. tostring(why or res.status)
      return
    end
    local lights = {}
    for _, s in ipairs(json.decode(res.body) or {}) do
      if s.entity_id:sub(1, 6) == "light." and #lights < 20 then
        lights[#lights + 1] = { entity = s.entity_id, name = s.attributes.friendly_name or s.entity_id, on = s.state == "on" }
      end
    end
    Store.lights = lights
    Feed.status = "Updated " .. os.date("%H:%M")
  end

  function Service.switch(i)
    local l = Store.lights[i]
    if not l then return nil, "gone" end
    local res, why = fetch(Feed.ha .. "/api/services/light/toggle", {
      method = "POST",
      headers = { Authorization = auth(), ["Content-Type"] = "application/json" },
      body = json.encode({ entity_id = l.entity }),
    })
    if not (res and res.ok) then return nil, why or tostring(res.status) end
    l.on = not l.on
    return true
  end

  load()
  every(60, load)
</script>

<div anchor="top-right" size="3">
  {#each Store.lights as l, i}
    <button class:off={not l.on} on:click={Service.switch(i)}>{l.name}</button>
  {:else}
    <p class="empty">{Service.ready and "No lights" or "Lights"}</p>
  {/each}
</div>

<style>
  button { display: block; margin-top: 0.1em; transition: opacity 0.2s, scale 0.1s; }
  button.off { opacity: 0.5; }
  button:active { scale: 0.97; }
  button:state(pending) { opacity: 0.35; }
  .empty { font-size: 0.5em; opacity: 0.6; }
</style>
```

`lights/feed.alc`:

```svelte
<feed>
  <note text="Fill in your Home Assistant address and a long-lived access token."/>
  <host id="ha" label="Home Assistant address" schemes="http https"/>
  <secret id="token" label="Access token"/>
  <status id="status" label="Status"/>
</feed>
```

- `<host>` lets the person fill in their own server's address, and `<http host={Feed.ha}>` allows it.
- Only the background script reads the token's value, with `Secret.token:read()`; the markup and the interface script can only tell whether it is filled in.
- The background script writes the `<status>`, which the Component data page shows on the card, so the person can see how the connection is.
- While a button's call of the background script waits for an answer, `:state(pending)` fades it.
- `<import>` reads `feed.alc` in its place.

<a id="examples-more"></a>

### More examples

The `skills/animelogon-components/examples/` folder of the AnimeLogon repository has more format 2 components (`format2-*`), each of which passes the import's checks:

| Example | Shows |
|---|---|
| `format2-dial` | A dial placed absolutely and turned, with a breathing dot |
| `format2-pages` | Pages turned with a button |
| `format2-volume` | Sliders for the system volume and brightness |
| `format2-media` | Playing, pausing and seeking |
| `format2-cover` | The album cover and the account picture cut to circles |
| `format2-details` | More shown when space is pressed |
| `format2-wallpaper` | Muting the background music and setting its volume |
| `format2-chime` | A chime on the hour and a click on a button |
| `format2-system` | The processor, memory and network, with a chart of the last minute |
| `format2-reflection` | A spectrum with a reflection |
| `format2-animated` | Lottie animation parts that follow whether music plays |
| `format2-todo` | Tasks from the Component data page |
| `format2-todo-backend` | Ticking handled by a background script |
| `format2-pushed-todo` | Tasks synced through a namespace with a PowerShell script |
| `format2-weather-sources` | The weather for each placement with a `<fetch>` in `<var>` |
| `format2-headlines` | A feed's headlines with `<fetch>` and a handler that keeps them in `<var>` |
| `format2-weather` | The weather from a background script, with an optional token |
| `format2-flip` | Cards flipped by an interface script that remembers the card and takes a key |

The built-in components are good references too: `parser builtin` lists them all, and `parser builtin <id>` (`parser builtin clock`, for one) prints its `component.alc`; `--lang en` prints it with its words in English alone.
