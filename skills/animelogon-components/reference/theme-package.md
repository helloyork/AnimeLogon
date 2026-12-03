# Themes and theme packages

A theme is one wallpaper and up to 64 components placed over it, and the background music the lock
screen plays with it. A theme package (`.altheme`) carries a theme with its wallpaper, component,
music and font files, for sharing. AnimeLogon exports and imports them; you can also build one by hand.

## theme.xml (format 1 or 2)

```xml
<?xml version="1.0" encoding="utf-8"?>
<theme format="2" name="Evening" author="Your name">
  <wallpaper ref="wallpaper.mp4" fit="fill" focus="0.3,0.4" brightness="0.8" blur="0" crossfade="0"/>
  <wake style="slide" duration="0.6"/>
  <music ref="music.m4a" volume="0.7" crossfade="2"/>
  <component id="clock" ref="clock">
    <set key="position" value="bottom-left"/>
    <set key="p1.l1.t1.weight" value="600"/>
  </component>
  <component id="day" ref="components/weekday.xml"/>
  <component id="music" ref="media" visible="false"/>
</theme>
```

- `<theme format name author?>`: `format` is `2` for a theme with `<music>`, a wallpaper `focus`, a wallpaper
  `crossfade` other than the default or more than 8 components, otherwise `1`; AnimeLogon versions from before them read only format 1 and say that a
  format 2 theme needs a newer AnimeLogon. `name` 1–40 characters; `author` up to 40. At most 64 KB. Unknown elements and
  attributes are refused.
- `<wallpaper ref fit focus? brightness? blur? crossfade?>`, exactly once.
  - `ref`: `wallpaper.mp4`, `wallpaper.png`, `wallpaper.jpg` or `wallpaper.webp` in the package;
    `default` for AnimeLogon's built-in wallpaper; `none` for black.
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
- `<music ref volume?>`, at most once, format 2 only: the background music the lock screen loops
  while it shows the theme. Only one plays at a time: with several displays, the main display's
  theme's.
  - `ref`: `music.wav`, `music.mp3`, `music.m4a` or `music.flac` in the package, at most 20 minutes;
    `video` for the wallpaper's own audio (a video wallpaper, or a scene's video); `none` for
    silence.
  - `volume`: 0 to 1, default 1.
  - `crossfade`: 0 to 5 seconds, default 1. How a music file gets back to its start, as the
    wallpaper's `crossfade` does; at most a third of the file crossfades. The wallpaper's own audio
    loops with its video instead.
  - Without `<music>`, the wallpaper's own audio plays, if it has any. The person can always choose
    other music, or none, for the theme in AnimeLogon.
- `<component id ref visible?>`, up to 64.
  - `id` names this placement: a lowercase letter, then up to 15 lowercase letters, digits or `-`.
    It is unique in the theme and is not `wallpaper` or `fit`. One component may be placed twice
    under different ids.
  - `ref`: a built-in component (`clock`, `battery`, `media`, `countdown`, `spectrum`) or a file in
    the package: `components/<name>.xml` for a format 1 component, or `components/<name>.alcomp`
    for a format 2 one ([format-2.md](format-2.md)), where `<name>` is 1–32 characters of lowercase
    letters, digits, `_` and `-`, starting with a letter or digit. A theme that places a format 2
    component says `format="2"`.
  - `visible`: `true` (default) or `false`.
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

## The .altheme file

An `.altheme` is a zip file whose entries are all stored, without compression. It holds exactly
these entries, with these lowercase names, and nothing else:

| Entry | |
|---|---|
| `theme.xml` | required, at most 64 KB |
| `wallpaper.mp4`, `.png`, `.jpg` or `.webp` | the one `theme.xml` names; none when it names `default` or `none` |
| `components/<name>.xml` | each component file `theme.xml` names, and no others; up to 64 in all, each at most 64 KB |
| `components/<name>.alcomp` | likewise, a format 2 component as its own `.alcomp` (stored inside as it is), each at most 256 MB |
| `music.wav`, `.mp3`, `.m4a` or `.flac` | the one `theme.xml`'s `<music>` names, at most 256 MB; none otherwise |
| `fonts/<sha256>.ttf`, `.otf` or `.ttc` | font files a `<set>` value names, up to 16, each at most 32 MB: named by the SHA-256 of the file's bytes in lowercase hex, and of the format its extension says (TrueType, OpenType with PostScript outlines, or a collection). AnimeLogon keeps each in its own library when the package is imported, where every theme can use it and it stays, even after the theme is deleted, until the user deletes it. |
| `pictures/<id>.png` | pictures a `<picture>` setting's `<set>` value names, up to 16, each at most 256 MB: a PNG (its transparency kept) named by that value. AnimeLogon decodes each when the package is imported, as it decodes a picture the person chooses (at most 2048 pixels on its longer side), and keeps it in its own library under the id of what it decoded to, which the values that named it then take. A picture no theme names any more is removed. |
| `preview.png` | optional, at most 16 MB |

AnimeLogon refuses a package with compressed entries, folders as entries, other files, encryption,
or zip64. The whole file is at most 1 GB; a picture at most 256 MB.

## Building one

Lay the package out in a folder:

```text
evening\
  theme.xml
  wallpaper.mp4            optional
  music.m4a                optional
  fonts\
    3f1c…e9.ttf            optional: a font file named by the SHA-256 of its bytes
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

- Select **Import…** in the AnimeLogon app and choose **Theme package**. Windows asks for
  administrator approval once. The theme and its components get new ids; component files are
  stored as AnimeLogon read them, without comments. A component already installed with the same
  content is used again rather than installed twice.
- To share a theme as it is now, open its menu in the theme library and select **Export theme
  package…**. The
  user's changes are written into `theme.xml` as `<set>` values, and the wallpaper and the
  components it uses go with it. Font files do not: the values still name them, so share a font
  file alongside the package for others to import, or put it in `fonts/` yourself and pack the
  package with `parser pack`. A theme published to the Steam Workshop from AnimeLogon
  (planned) carries its font files. Pictures the person chose for `<picture>` settings go with it
  only when they say so as they export it; otherwise those settings have no value in the package.
- `certutil -hashfile <font file> SHA256` prints a font file's SHA-256 (in Command Prompt; make it
  lowercase and remove the spaces).
