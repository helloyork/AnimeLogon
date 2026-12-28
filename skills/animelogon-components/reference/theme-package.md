# Themes and theme packages

A theme is one wallpaper and up to 64 components placed over it, the background music the lock
screen plays with it, and the greeting AnimeLogon plays at the desktop after each sign-in and unlock.
Pieces of the wallpaper can stand in front of components: [layers](#layers).
The wallpaper is a video, a picture, from AnimeLogon 1.1 on a web page
([web wallpapers](#web-wallpapers-wallpaperalweb)) or, from 1.3 on, a scene
([scene wallpapers](#scene-wallpapers-wallpaperalscene)). A theme package (`.altheme`) carries a theme
with its wallpaper, component, music, greeting, font and layer files, for sharing. AnimeLogon exports and imports them; you can also build one by hand.

## theme.xml (format 1, 2 or 3)

```xml
<?xml version="1.0" encoding="utf-8"?>
<theme format="2" name="Evening" author="Your name">
  <credit name="Evening over the Bay [4K]" workshop="3012345678"/>
  <wallpaper ref="wallpaper.mp4" fit="fill" focus="0.3,0.4" brightness="0.8" blur="0" crossfade="0"/>
  <wake style="slide" duration="0.6"/>
  <music ref="music.m4a" volume="0.7" crossfade="2"/>
  <greeting volume="0.8">
    <sound ref="greeting/morning.wav" name="Good morning"/>
    <sound ref="greeting/back.m4a"/>
  </greeting>
  <component id="clock" ref="clock">
    <set key="position" value="bottom-left"/>
    <set key="p1.l1.t1.weight" value="600"/>
  </component>
  <component id="day" ref="components/weekday.xml"/>
  <component id="music" ref="media" visible="false"/>
</theme>
```

- `<theme format name author?>`: `format` is `2` for a theme with `<credit>`, `<music>`, `<greeting>`, a wallpaper `focus`, a wallpaper
  `crossfade` other than the default or more than 8 components. Write `2` as well, as AnimeLogon does when
  it exports a theme, for a theme AnimeLogon 1.0 cannot read: one with a web wallpaper, a format 2
  component, a built-in component other than 1.0's five, or a `<set>` key 1.0 does not know (a format 2
  component's, such as `time.size` or `shadow.opacity`). Otherwise `1`. AnimeLogon versions from before
  format 2 read only format 1 and say that a format 2 theme needs a newer AnimeLogon; a format 1 theme with
  any of these they call damaged. A theme with a `<layer>`, or with a component whose panel is tilted, fitted
  by its corners or delayed (`p1.rotate-x`, `p1.rotate-y`, `p1.perspective`, `p1.plane`, `p1.reflection-plane`,
  `p1.delay`), says `3`: AnimeLogon 1.2 and earlier do not read it, and say that it needs a newer AnimeLogon. A
  theme with `<material>` says `4`, which AnimeLogon 1.3 and earlier do not read. A theme whose wallpaper is an HDR
  picture (`wallpaper.jxr`) or an HDR video (`wallpaper.hdr.mp4`) says `5`, which AnimeLogon 1.4 and earlier do not read. A theme
  with a component whose panel is pinned to its anchor (`p1.pin`) says `6`, which AnimeLogon 1.5.1 and earlier do not read. `name` 1–40 characters; `author` up to 40. At most 64 KB. Unknown elements and
  attributes are refused.
- `<credit name? workshop?>`, at most once, format 2 only, with at least one of the two: where the
  wallpaper comes from. `name` is what the work is called there, 1–128 characters; `workshop` is its
  Steam Workshop item id, a whole number without leading zeros. `author` on `<theme>` is then the
  name of whoever made it. AnimeLogon fills all three in when it imports a wallpaper from Wallpaper
  Engine, asking Steam for the author's name; the person can change or clear them in the settings app
  (the theme's Credits… command). The settings app shows them, with a link to the Workshop page;
  the logon screen does not. AnimeLogon 1.1 and earlier do not read a theme with `<credit>`.
- `<wallpaper ref fit focus? brightness? blur? crossfade?>`, exactly once.
  - `ref`: `wallpaper.mp4`, `wallpaper.png`, `wallpaper.jpg` or `wallpaper.webp` in the package;
    `wallpaper.alweb` for a web wallpaper in the package (AnimeLogon 1.1 and later,
    [below](#web-wallpapers-wallpaperalweb)); `wallpaper.alscene` for a scene in the package
    (AnimeLogon 1.3 and later, [below](#scene-wallpapers-wallpaperalscene)); `wallpaper.jxr` for an HDR picture in the
    package, format 5 only: a JPEG XR picture of linear scRGB light, which AnimeLogon shows in HDR on displays in HDR
    and brings within SDR on the others (a JPEG XR picture no brighter than SDR white goes as `wallpaper.png` and the
    like instead); `wallpaper.hdr.mp4` for an HDR video in the package, format 5 only: an MP4 whose video is AV1 or VP9
    of 10 bits, 4:2:0, in BT.2020 colours with PQ or HLG (with AAC sound or none), which AnimeLogon plays in HDR on
    displays in HDR and brings within SDR on the others. The package holds the video only: the picture shown where it
    cannot be played, and the SDR copy a graphics card that cannot decode it needs, are made by the importing machine.
    An SDR video goes as `wallpaper.mp4`, and one that is not HDR is refused under this name; `default` for AnimeLogon's
    built-in wallpaper; `none` for black.
  - `fit`: `fill` (cover the display, cropping), `fit` (whole wallpaper, with bars) or `stretch`.
  - `focus`, format 2 only: the focal point, `x,y`, each from 0 to 1 measured from the wallpaper's
    top-left corner, with no spaces; default `0.5,0.5`, the middle. Where `fill` crops the wallpaper
    to a display of another shape, the crop keeps this point in view and brings it as near the
    middle of the display as the wallpaper allows; spanning, the middle of all the displays
    together. `fit` and `stretch` ignore it.
  - `brightness`: 0.1 to 1, default 1. `blur`: 0 to 5 percent of the display's height, default 0.
  - `crossfade`, format 2 only: 0 to 5 seconds, default 1. How a video wallpaper gets back to its
    start: over this long its end fades out while its start fades in, its audio crossfading with
    it, and each loop is that much shorter; at most a third of the video crossfades. 0 jumps
    straight back, as a video made to loop seamlessly wants; a theme of format 1, which cannot say
    it, gets the default.
- `<wake style? duration?>`, at most once: how the lock screen gives way to the sign-in screen.
  `style` is `fade`, `zoom`, `slide` or `cut`; `duration` 0.1 to 2 seconds. Default: a fade over
  0.5 seconds.
- `<music ref? volume? crossfade?>`, at most once, format 2 only: the background music the lock
  screen plays while it shows the theme. Only one theme's plays at a time: with several displays,
  the main display's theme's.
  - `ref`: `music.wav`, `music.mp3`, `music.m4a` or `music.flac` in the package, at most 20 minutes,
    which loops; `video` for the wallpaper's own audio (a video wallpaper, a scene's video, or the
    sound a web wallpaper's page plays); `none` for silence.
  - Instead of `ref`, 1 to 32 `<sound ref name?>`: music files played one after another in random
    order, never the same one twice in a row, every one once before any plays again; each lock goes
    on where the last one left off. Each `ref` is `music/<name>.wav`, `.mp3`, `.m4a` or `.flac`
    (`<name>` matching `[a-z0-9][a-z0-9_-]{0,31}`), each at most 20 minutes and named once; `name`,
    optional, is what the track is called in AnimeLogon (1 to 128 characters; the file's name
    without it). AnimeLogon 1.1.0 and earlier refuse a theme whose `<music>` holds `<sound>`s.
  - `volume`: 0 to 1, default 1.
  - `crossfade`: 0 to 5 seconds, default 1. How a music file gets back to its start, or into the
    next one, as the wallpaper's `crossfade` does; at most a third of either file crossfades. The
    wallpaper's own audio loops with its video instead.
  - Without `<music>`, the wallpaper's own audio plays, if it has any. The person can always choose
    other music, or none, for the theme in AnimeLogon.
- `<greeting on? volume?>`, at most once, format 2 only: the greeting AnimeLogon plays once the person
  reaches the desktop, after every sign-in and every unlock, while the theme is the one shown. Each
  time it plays one of its sounds at random, never the same one twice in a row.
  - It holds 1 to 16 `<sound ref name?>`. `ref` is a file in the package,
    `greeting/<name>.wav`, `.mp3`, `.m4a` or `.flac`, where `<name>` is 1–32 characters of lowercase
    letters, digits, `_` and `-`, starting with a letter or digit; each at most 30 seconds, and named
    once. `name` is what AnimeLogon shows the sound as once it is imported, up to 128 characters; without
    it, the file's name.
  - `on`: `true` (default) or `false`. With `false` the theme comes with these sounds but its greeting
    is off until the person turns it on.
  - `volume`: 0 to 1, default 1.
  - Without `<greeting>`, the theme has no greeting (or what a scene wallpaper suggests). The person can
    turn it on or off, change its volume, and add or remove sounds for the theme in AnimeLogon.
- `<material ref>`, at most once, format 4 only: what the background plates of the theme's components are made of,
  where the theme does not set it for a component with a `<set>` (`backdrop.fill` for most) and the person has
  not chosen it. `ref` is `acrylic`, `clear`, `liquid`, `light` or `color`
  ([Background plate](format-2.md#settings-backdrop)). `gradient` and `picture`, whose colors and picture are chosen for
  each plate, and a name this version does not know change nothing. Without `<material>`, each component's plates
  are as the component says. The person can choose another, or none, for the theme in AnimeLogon.
- `<component id ref visible?>`, up to 64.
  - `id` names this placement: a lowercase letter, then up to 15 lowercase letters, digits or `-`.
    It is unique in the theme and is not `wallpaper` or `fit`. One component may be placed twice
    under different ids.
  - `ref`: a built-in component, by its id (`parser builtin` lists them), or a file in the package:
    `components/<name>.xml` for a format 1 component, or `components/<name>.alcomp` for a format 2
    one ([format-2.md](format-2.md)), where `<name>` is 1–32 characters of lowercase letters, digits,
    `_` and `-`, starting with a letter or digit. A theme that places a format 2 component, or any
    built-in component but `clock`, `battery`, `media`, `countdown` and `spectrum`, the five
    AnimeLogon 1.0 has, says `format="2"`.
  - `visible`: `true` (default) or `false`.
- `<layer id name shape own>`, up to 8, format 3 only, among the components and not counted with them: a piece
  of the wallpaper that covers the components written before it ([below](#layers)).
  - `id`: as a component's, and not the id of any component or other layer of the theme.
  - `name`: what the piece is, 1–40 characters, such as `Far hills`. Whoever arranges the theme sees it.
  - `shape`: `layers/<name>.png` in the package, where `<name>` is 1–32 characters of lowercase letters,
    digits, `_` and `-`, starting with a letter or digit. Two layers may name one file. Left out only for a
    layer of a moving picture ([below](#layers)).
  - `own`: `true` when the file is the layer itself and not its shape ([below](#layers)); `false` (default).
    Only over a picture.
- `<set key value>`, up to 128 per component: a setting id of the component with one of its values,
  or an adjustment such as `p1.l1.t1.weight` with a value of that attribute
  ([component-format.md](component-format.md#element-keys-and-adjustments)). Values the component
  does not take are ignored when the theme is shown.
  - A font's value is a font family installed for all users, or a font file: the SHA-256 of the
    file's bytes in lowercase hex, which is how AnimeLogon names a font file imported into it. The
    package may carry that file (`fonts/`, below); without it, a PC whose AnimeLogon does not have
    the file draws the text in the default font.
  - A `<picture>` setting's value ([format-2.md](format-2.md#settings-kinds)) is the id of a
    picture AnimeLogon keeps: 64 lowercase hex digits. The package may carry it (`pictures/`,
    below); without it, a PC whose AnimeLogon does not have the picture shows none there.

### Layers

A layer is an irregular piece cut out of the wallpaper, a character or a line of hills, that stands in
front of components: a ring spectrum behind a character's head, a clock that the hills hide the foot of.
The layers and the components of a theme are one stack, drawn over the wallpaper in the order `theme.xml`
has them, from the bottom up:

```xml
<theme format="3" name="Evening">
  <wallpaper ref="wallpaper.png" fit="fill"/>
  <component id="ring" ref="spectrum_ring"/>
  <layer id="hills" name="Far hills" shape="layers/hills.png"/>
  <component id="moon" ref="moon"/>
  <layer id="girl" name="Girl" shape="layers/girl.png"/>
  <component id="clock" ref="clock"/>
</theme>
```

Here the ring is behind the hills and the girl, the moon is in front of the hills and behind the girl, and
the clock is in front of everything.

- What a layer shows is the wallpaper itself, as it is at that moment: the theme holds only the layer's
  shape. Where the shape is white, the wallpaper covers what is under the layer; where it is black, it does
  not; greys cover in part, for soft edges and hair. A component's glass shows the wallpaper and what is
  under the component, and a layer over it covers the glass too.
- The shape is a PNG, best an 8-bit greyscale one. It lies over the whole of the wallpaper's picture,
  whatever the size of either, so give it the picture's proportions; a longer side over 4096 pixels is made
  smaller. A PNG with transparency serves as well: then what is not transparent is the layer, so a cut-out
  of the character is its own shape. A half-covered pixel at an edge shows some of what was behind the edge
  in the wallpaper: if a bright rim appears around a layer, make its shape a pixel or two smaller.
- With `own="true"` the file holds the layer as it is drawn, which the Editor writes for a project in which
  nothing moves: an 8-bit RGBA PNG whose longer side is at most 4096 pixels. Its alpha is how far the layer
  covers what is under it, and its colors are the light it gives, already multiplied by that (premultiplied).
  Light without alpha is added to what is under it, as a glow is. The wallpaper's picture has the layers in it
  too, so a theme without components between them shows the same.
- In a theme the Editor makes of a moving picture, the layers are those of the picture: `<layer id name>`
  without a shape, up to 64, `id` being that of the layer in the picture. Each covers what is under it as it
  is drawn at that moment, its motion included. They are written in the order the picture has them.
- All the layers of a theme are of one kind: with a shape, with `own`, or of a moving picture.
- The shape goes where the wallpaper goes: with its `fit` and `focus`, over several displays, and blurred
  with it. It does not move: in a video, cut out what stays in its place.
- A picture, a video or a web wallpaper can have layers. `default`, `none` and a plug-in's wallpaper cannot.
- Whoever uses the theme can move the components anywhere in the stack, and the layers past components, but
  no layer past another. This is kept in `settings.ini` as `theme.<theme id>.order`: the ids of components and
  layers from the bottom up, comma-separated, each once. A component it does not name goes on top; a layer it
  does not name goes directly over the topmost component it names that `theme.xml` has under that layer, or at
  the bottom when it names none of them; and where it has the layers in another order than `theme.xml`, they
  take those places in `theme.xml`'s order.
- With another wallpaper in place of the theme's own, its layers are not drawn. They are back when the
  theme's own wallpaper is.
- A layer whose shape cannot be read is left out, and the rest of the stack is drawn.

## The .altheme file

An `.altheme` is a zip file whose entries are all stored, without compression. It holds exactly
these entries, with these lowercase names, and nothing else:

| Entry | |
|---|---|
| `theme.xml` | required, at most 64 KB |
| `wallpaper.mp4`, `.hdr.mp4`, `.png`, `.jpg`, `.webp`, `.jxr`, `.alweb` or `.alscene` | the one `theme.xml` names; none when it names `default` or `none`. `wallpaper.alweb` is a web wallpaper's own archive ([below](#web-wallpapers-wallpaperalweb)), `wallpaper.alscene` a scene's ([below](#scene-wallpapers-wallpaperalscene)). |
| `components/<name>.xml` | each component file `theme.xml` names, and no others; up to 64 in all, each at most 64 KB |
| `components/<name>.alcomp` | likewise, a format 2 component as its own `.alcomp` (stored inside as it is), each at most 256 MB. With the pictures and sounds decoded, one component is at most 512 MB and 1024 files, and all of a package's together at most 1 GB: a picture decodes to four bytes a pixel, every frame of an animated one counted. AnimeLogon 1.5.0 and earlier have no limit for all of them together. |
| `music.wav`, `.mp3`, `.m4a` or `.flac` | the one `theme.xml`'s `<music ref>` names, at most 256 MB; none otherwise |
| `music/<name>.wav`, `.mp3`, `.m4a` or `.flac` | each file `theme.xml`'s `<music>` names as a `<sound>`, and no others; up to 32, each at most 256 MB |
| `greeting/<name>.wav`, `.mp3`, `.m4a` or `.flac` | each sound `theme.xml`'s `<greeting>` names, and no others; up to 16, each at most 32 MB and 30 seconds. AnimeLogon decodes each when the package is imported and keeps it in its own library, as it keeps a sound the person adds to a greeting. |
| `fonts/<sha256>.ttf`, `.otf` or `.ttc` | font files a `<set>` value names, up to 16, each at most 32 MB: named by the SHA-256 of the file's bytes in lowercase hex, and of the format its extension says (TrueType, OpenType with PostScript outlines, or a collection). AnimeLogon keeps each in its own library when the package is imported, where every theme can use it and it stays, even after the theme is deleted, until the user deletes it. |
| `pictures/<id>.png` | pictures a `<picture>` setting's `<set>` value names, up to 16, each at most 256 MB: a PNG (its transparency kept) named by that value. AnimeLogon decodes each when the package is imported, as it decodes a picture the person chooses (at most 2048 pixels on its longer side), and keeps it in its own library under the id of what it decoded to, which the values that named it then take. A picture no theme names any more is removed. |
| `layers/<name>.png` | the shape of each layer `theme.xml` names, and no others; up to 8, each at most 64 MB. AnimeLogon decodes each when the package is imported and keeps it in its own library until no theme names it. AnimeLogon 1.2 and earlier refuse a package with any as not a valid theme package. |
| `preview.png` | optional, at most 16 MB |

AnimeLogon refuses a package with compressed entries, folders as entries, other files, encryption,
or zip64. The whole file is at most 1 GB; a picture at most 256 MB.

## Web wallpapers (wallpaper.alweb)

A web wallpaper is a web page that AnimeLogon shows as the wallpaper, live, on the lock screen and the
sign-in screen: a folder with an HTML page and what it loads, as Wallpaper Engine's web wallpapers
are. It is imported with **Import… › Theme › Web wallpaper (folder)**, or from Wallpaper Engine's
list. The page is the one the folder's `project.json` (Wallpaper Engine's) names in `file`, or
`index.html`; it is `.html` or `.htm`. The whole folder is copied into the library as one file,
`web.pak`, with the page's settings beside it as `settings.xml`, which the import makes from
`project.json`'s `general.properties`. A folder may hold up to 20,000 files, 32 folders deep, each at
most 1 GB, 2 GB in all, and no links.

In a theme package, a web wallpaper is `wallpaper.alweb`: an archive of the same kind as the
`.altheme` (a zip file whose entries are all stored), holding exactly these two entries:

| Entry | |
|---|---|
| `web.pak` | the folder as AnimeLogon keeps it (below), byte for byte |
| `settings.xml` | its settings (below), at most 1 MB. When AnimeLogon exports a theme, each setting's `default` is the value the theme gives it. |

AnimeLogon writes `wallpaper.alweb` when it exports a theme with a web wallpaper; the theme package
is then at most 1 GB, as any is. Importing the package draws the page again for its still picture:
its first frame with something on it once it has loaded, as a video wallpaper's still is its first
frame, so that the lock screen fading from the still into the page shows no jump. The person may
choose another frame for a theme from its preview in the settings app; that choice stays on their
computer.
What a theme does not carry: the files the person chose for the page's file settings (each keeps its
default, none), and whether the wallpaper takes clicks, which the person turns on for each theme
(**Interactive** on the theme page, while **Settings › Interactive lock screen content** is on).

### web.pak

Little-endian, with nothing before, between or after its parts:

| Part | |
|---|---|
| Header, 32 bytes | `ALWEBPAK` (8 bytes), version `1` (uint32), the number of files (uint32), the index's length in bytes (uint64), zero (uint64) |
| Index | for each file: the length of its path in bytes (uint16), the path (UTF-8, `/` between folders), its size in bytes (uint64) |
| Data | the files' bytes, one after another in the index's order |

A file starts where the sizes before it say, and the pack is exactly as long as its header, index and
files together. The index is sorted by the paths in lowercase, by byte value, and no two paths are
the same ignoring case. A path is at most 512 bytes; none of its names is empty, `.`, `..`, a
Windows device name or ends in a dot or a space, and none holds a control character or any of
`\ : * ? " < > |`.

### settings.xml

```xml
<?xml version="1.0" encoding="utf-8"?>
<web-settings format="1">
  <toggle id="showclock" name="showClock" default="true" label="Show the clock" label.zh-Hans="显示时钟"/>
  <group label="Look">
    <color id="schemecolor" name="schemecolor" default="#AB47BC" label="Colour"/>
    <number id="speed" name="speed" min="0" max="5" step="0.01" precision="2" default="2.5" label="Speed"
            when="showclock == true"/>
    <choice id="mode" name="mode" default="1" numeric="true" label="Mode">
      <option value="1" label="One"/>
      <option value="2" label="Two"/>
    </choice>
  </group>
  <text id="name" name="userName" default="" label="Your name"/>
  <file id="bgm" name="bgmFile" label="Music"/>
  <note label="Made by …"/>
</web-settings>
```

- `<web-settings format="1">` holds settings and `<group>`s, at most 256 of them together, shown in
  their order. A `<group label when?>` holds settings, one or more, and no groups.
- Every element may have `label`, the words shown, and `label.zh-Hans`, `label.zh-Hant`, `label.en`
  and `label.ja` for those interface languages; up to 300 characters each.
- `id`: the setting's key, 1–32 lowercase letters, digits and `-`, not `ref` or `visible`; a theme
  keeps its value as `theme.<theme id>.wallpaper.<id>` in `settings.ini`. `name`: the property's name
  as the page knows it, 1–64 letters, digits, `_` and `$`. Both are unique in the file.
- The settings, and what each one's values are:
  - `<toggle default>`: `true` or `false`.
  - `<number min max step precision default>`: a number from `min` to `max`, written as plain
    decimals; `precision` is the decimals shown, 0 to 6.
  - `<choice default numeric?>` with up to 100 `<option value label…>`: one of the values. With
    `numeric="true"` the values are numbers and the page gets them as numbers.
  - `<color default>`: `#RRGGBB`. The page gets it as Wallpaper Engine gives colours, `"r g b"` with
    each from 0 to 1.
  - `<text default>`: one line of at most 128 characters.
  - `<file accept?>`: a picture, a video or a sound the person picks; `accept` is `image` or `video`
    (a video or a sound), or absent for any. It has no default.
  - `<note>`: words shown among the settings, with nothing to set; it needs a `label`.
- `when`, on a setting or a group: it is shown only while the condition holds, over other settings'
  ids: `!`, `&&`, `||`, parentheses, `==` and `!=` against `true`, `false`, a number or `'text'`,
  compared as the page's script would compare the values. Up to 512 characters.

The page gets the settings as Wallpaper Engine gives them: each `name` with `{ "type": …, "value": … }`
through `window.wallpaperPropertyListener.applyUserProperties` once it has loaded, and again with
those that changed. A file setting's value is `animelogon-files/<name>`, which the page may load as it
is or after `file:///`, as Wallpaper Engine's pages load a file's path; it is empty when no file is
chosen.

### What the page can use

- `wallpaperPropertyListener.applyUserProperties(properties)`; `applyGeneralProperties({ fps,
  language })`, the frame rate the lock screen asks for (at most 60) and the language AnimeLogon is
  shown in, as Wallpaper Engine names it (`en-us`, `zh-chs`, `zh-cht` or `ja-jp`); `setPaused(paused)`,
  while the display is dark, the person's performance settings hold the wallpaper still, or nobody
  looks at the settings app's preview. Half a second later the page is frozen: nothing in it runs,
  not its timers, sound or video, until it is shown again and goes on from where it stopped.
- `window.wallpaperRegisterAudioListener(callback)`: 128 levels, the first 64 the left channel and
  the rest the right, of what the lock screen plays, every 31 ms; in the settings app's previews, of
  what the computer plays. They are made as Wallpaper Engine makes them, measured against it: each
  level as loud as the sound is at that moment, nothing carried over from the call before, twice as
  high for a sound twice as loud, and exactly 0 in silence. Like Wallpaper Engine's they are not held
  under 1: the bass reads about 0.5 for a tone at -12 dBFS, the treble over 10 for the same tone, and
  nothing above about 15 kHz is heard. As in Wallpaper Engine the callback keeps coming while nothing
  plays, with zeros; so it does while the wallpaper's still is drawn, which hears nothing.
- Wallpaper Engine's media listeners, on the lock screen and in its preview in the settings app while
  **Settings › Media** is on: the status listener is told `{ enabled: true }`, then the properties
  (title, artist, album), the thumbnail (the cover as a PNG `data:` URL, at most 256 pixels a side,
  with colours taken from it), the playback state and the timeline (position and duration in seconds,
  about once a second while it plays), each once as it registers and again when it changes. On the
  boot screen, in the theme page's preview and while the switch is off, the status listener is told
  `{ enabled: false }` and the others are not called. `window.wallpaperMediaIntegration` has the
  `PLAYBACK_STOPPED`, `PLAYBACK_PLAYING` and `PLAYBACK_PAUSED` constants. Folder settings and
  `wallpaperRequestRandomFileForProperty` do nothing.
- The pointer: moves while the lock screen's content takes input, and the left button, held down
  through a drag (`buttons` is 1), while the theme is interactive. No keyboard.
- `window.animelogon.setClickableRegions([{ x, y, width, height }, …])`, AnimeLogon's own: up to 32
  rectangles, in CSS pixels, where the page takes clicks while its theme is interactive. Without
  them, the whole page takes clicks; anywhere else a click wakes the lock screen. A key always wakes
  it, and so does a swipe up from the bottom of a touch screen.
- Sound, which is the wallpaper's own audio: it plays while the theme's music is `video`, the
  default, as a video wallpaper's does, and not while other music or none is chosen.
- `localStorage`, kept from one run to the next: one for the lock and logon screens, shared by every
  account on the computer, and one for each account's previews in the settings app, so what is
  stored in a preview does not reach the lock screen. Up to 5 MB, counted as browsers count it;
  removing the wallpaper removes them too. `sessionStorage`, IndexedDB and cookies start empty every run.
- The page runs in a sandbox with no network: it can load only its own files, `data:` and `blob:`
  URLs, and the files its file settings name. Its video and sound cannot be H.264, HEVC or AAC;
  WebM plays. All its processes together may use 3 GB of memory and half the processor; one that
  shows nothing within 15 seconds, stops answering or goes over is ended, and its still picture
  stays until someone has been at the desktop. After three locks in a row that end so, it shows its
  still picture until another wallpaper has been shown in its place.

## Scene wallpapers (wallpaper.alscene)

A scene is an animated wallpaper described by one XML file: pictures, effects, particles, bones and
keyframes. In a theme package it is `wallpaper.alscene`, a zip file whose entries are all stored, holding
`scene.xml` and the files it names. The same file imports on its own with **Import… › Theme › Animated
picture (scene)**. A theme package that the Editor exports holds one when the project has effects, animation
or particles. The `animelogon-scenes` skill describes how to write one by hand.

When AnimeLogon exports a theme, each of the scene's settings has the value the theme gives it as its
default. Importing the package draws the scene once, for its still picture and to measure how fast the PC
draws it. AnimeLogon 1.2 and earlier refuse a package with a scene.

## Building one

Lay the package out in a folder:

```text
evening\
  theme.xml
  wallpaper.mp4            optional
  music.m4a                optional: one music file that loops
  music\
    rain.m4a               or several, as <sound>s of theme.xml's <music>
  greeting\
    morning.wav            optional: a sound theme.xml's <greeting> names
  fonts\
    3f1c…e9.ttf            optional: a font file named by the SHA-256 of its bytes
  layers\
    girl.png               optional: the shape of a <layer> of theme.xml
  components\
    weekday.xml
    greeting.alcomp   a format 2 component: parser pack greeting greeting.alcomp
```

Then pack it, by one of:

- `parser pack evening Evening.altheme`, with the `parser.exe` AnimeLogon 1.1 and later install
  in their install folder, or a build's; `alc pack` in the folder does the same. It checks the
  folder first and writes a package AnimeLogon accepts.
- In Command Prompt, from inside the folder, name every file (not the `components` folder itself,
  which would add a folder entry):

  ```bat
  tar -c --format zip --options zip:compression=store -f ..\Evening.altheme theme.xml components\weekday.xml
  ```

- In 7-Zip: archive format zip, compression level **Store**, then rename the file to `.altheme`.

`parser check Evening.altheme` checks a finished package as AnimeLogon's importer does, except
that it does not decode the wallpaper; it also reports `<set>` values the components do not take.

## Importing and exporting

- Select **Import…** in the theme library, then **Theme** › **Theme package**, or open the
  `.altheme` file. Windows asks for administrator approval once. The theme and its components get new ids; component files are
  stored as AnimeLogon read them, without comments. A component already installed with the same
  content is used again rather than installed twice.
- To share a theme as it is now, open its menu in the theme library and select **Edit › Export theme
  package…**. The
  user's changes are written into `theme.xml` as `<set>` values, and the wallpaper and the
  components it uses go with it. So do its music and, when the greeting has sounds, the greeting as
  the theme page shows it: `<greeting>`, on or off, with its volume, and each of its sounds as
  `greeting/<n>.wav`, named as the theme page shows it. So do its layers, where the user has them, unless
  the user has another wallpaper in place of the theme's. Font files do not: the values still name them, so share a font
  file alongside the package for others to import, or put it in `fonts/` yourself and pack the
  package with `parser pack`. A theme published to the Steam Workshop from AnimeLogon
  (planned) carries its font files. Pictures the person chose for `<picture>` settings go with it
  only when they say so as they export it; otherwise those settings have no value in the package.
- `certutil -hashfile <font file> SHA256` prints a font file's SHA-256 (in Command Prompt; make it
  lowercase and remove the spaces).
