---
name: animelogon-scenes
description: Write, fix, check and package AnimeLogon scenes, the animated lock-screen wallpapers described by a scene.xml (root element <scene format="3">) with its pictures, masks, frame sequences, particles, effects, rigs of bones, Lottie animations, HLSL shaders and greeting sounds, packed as an .alscene. Use when asked to create or change an AnimeLogon scene or animated wallpaper, bring an illustration to life (swaying hair, breathing, blinking, falling petals, glowing lights), add a welcome voice played at the desktop, write a scene layer or effect shader, or find out why AnimeLogon refuses a scene.
license: MIT. See LICENSE in this folder.
---

# AnimeLogon scenes

A scene is an animated wallpaper: one XML file, `scene.xml`, and the files it names. It declares
nodes drawn in order (pictures, fills, particle emitters, groups), motions that move their
properties, effects that bend, light and colour them, a camera that gives depth, and settings the
user can change in the AnimeLogon app. It may also bring short sounds and suggest them for the
theme's greeting, which AnimeLogon plays when the user reaches their desktop. Every frame is a
function of the moment and the inputs
(clock, battery, what is playing, the sound, waking), so any moment can be drawn directly. Nothing
in it runs but its shaders, which keep to a fixed contract.

AnimeLogon 1.3 and later import scenes: on their own with **Import… › Theme › Animated picture
(scene)**, or as the wallpaper of a theme package. Earlier versions refuse both.

Read these as you need them:

- [reference/scene-format.md](reference/scene-format.md): the package, the stage, assets, nodes and
  placing them, the camera, motions, time (the main timeline, clips, keys along an input), effects, particles, data, settings, the shader contract, and
  what makes a scene fast. Read it before writing a scene from scratch.
- [reference/attributes.md](reference/attributes.md): every attribute of every node, particle
  emitter and built-in effect with its values, default and meaning, the particle presets, the data
  names and the limits. Generated from AnimeLogon's reader.
- [examples/](examples/): complete scenes that AnimeLogon accepts.

## Workflow

1. **Pin down the brief.** What the picture is, what should move and how much, what the user should
   be able to change. For an illustration, find out which parts move (hair, clothes, eyes, lights,
   weather) and get the picture in layers: a background, the character, and the moving parts on
   their own layers or with grey masks painted over them. Ask for the layers or masks you need
   rather than guessing at a flat picture.
2. **Start from something close.** Copy the nearest example below.
3. **Write `scene.xml`** by the rules below. Check each attribute's values in `attributes.md`.
4. **Check it** with `scene_check` (next sections) and fix every error. Errors name the line. Read
   the warnings: they point at what will look wrong or run slowly.
5. **Look at it** with `scene_preview`: the still moment, other moments (`--time`), a few frames
   (`--frames 8 --fps 4`), other screen shapes (`--width 2560 --height 1080`) and other values of
   the settings (`id=value`).
6. **Deliver it** as an `.alscene` packed with `scene_check --pack`. To share it with components placed
   over it, put it in a theme package as `wallpaper.alscene`.

| Example | Shows |
|---|---|
| `examples/night-sky/` | A gradient the user recolours, twinkling stars they can thin or turn off, a drifting camera. |
| `examples/snowfall/` | Snow at two depths, a choice of how heavily it falls, a ground, film grain. |
| `examples/aurora/` | A layer shader fed by colour settings, a `drive` from the music, stars. |
| `examples/ripple/` | An effect shader reading the node's picture, with a setting in a parameter slot. |

The examples draw only fills, particles and shaders so they carry no pictures; real scenes are
usually built from pictures. A picture bent by bones is written out under Rigs in `scene-format.md`.

## Skeleton

```xml
<?xml version="1.0" encoding="utf-8"?>
<scene format="3" name="Garden" author="Your name" width="1920" height="1080" still="3" length="12">
  <settings>
    <toggle id="petals" label="Falling petals" default="on"/>
    <number id="sway" label="Hair sway" min="0" max="1" step="0.05" default="0.5"/>
  </settings>
  <assets>
    <image id="sky" file="art/sky.png"/>
    <image id="girl" file="art/girl.png"/>
    <mask id="hair" file="art/hair-mask.png"/>
    <frames id="eyes"><frame file="art/eyes-open.png"/><frame file="art/eyes-half.png"/><frame file="art/eyes-shut.png"/></frames>
    <image id="petal" file="art/petal.png"/>
  </assets>
  <camera>
    <wander property="x" amplitude="16" period="40"/>
  </camera>
  <layer source="sky" full="true" depth="0.1"/>
  <group x="1200" y="1080" anchor="bottom" height="980" depth="0.6">
    <layer source="girl">
      <effect type="bend" mask="hair" strength="$sway" period="3.4" root="top"/>
    </layer>
    <layer source="eyes" x="236" y="214" fps="24" repeat="bounce" gap="2.5-6"/>
    <keys property="y"><key at="0" value="1080" ease="auto"/><key at="6" value="1072" ease="auto"/><key at="12" value="1080"/></keys>
  </group>
  <particles preset="petals" source="petal" when="$petals" depth="0.9"/>
</scene>
```

## Rules the reader enforces

Most refusals come from these. The full rules are in `scene-format.md`.

- Root `<scene format="3" name="...">`; `name` is required. `<settings>`, `<assets>`, `<clips>` and
  `<camera>` come at most once each; nodes follow in drawing order. Format 2 is still read, as 3.
- Unknown elements and attributes are errors, not ignored. Each node takes only its own attributes
  and the common ones (`attributes.md`); effects take only their own and `mix`, how much of one shows.
- Every asset has a unique id and one `file` (a `<frames>` has 1 to 120 `<frame file>`). File paths
  are up to four parts of letters, digits, `.`, `_` and `-`. Pictures are PNG or JPEG; sounds are
  WAV, MP3, M4A or FLAC, at most 30 seconds.
- A layer needs a `source`; a `mask` must name a `<mask>` asset; a particle `source` is one to eight
  images or frame sequences apart by spaces; `emit="mask"` goes with an `emit-mask`, a `<mask>`; an
  `<over-life>` curve (one each for size, opacity, colour, 1 to 32 keys at 0 to 1) replaces that
  value's `-end` attribute; an effect has a `type` or a `source` (a `kind="effect"` shader), not both.
- A value is either written out or a whole `$id`; `$id` must suit the attribute for every value the
  setting can take. `"$strength 14"` is refused: put the parts in separate slots.
- A motion's `property` must be one that moves (`attributes.md`, **Moves**), and one `<keys>` or
  `<drive>` at most sets each property; additive `<keys add="true">` add as many as you like. An
  effect's properties move as `<effect id>.<name>`, so give it an `id`.
- A `<keys>` follows at most one of `duration` (with `repeat`, `delay`, `gap`), `clip` and `by`;
  with none it runs along the main timeline, `length` seconds. Its keys' `at` go up, within the
  length it follows (any values along an input).
- A key with `ease="bezier"` has `handles="x1 v1 x2 v2"` or `bezier="x1 y1 x2 y2"`, not both; `handles`
  only where the keys are one number each.
- A `rig` goes on a layer whose source is an image or frames of the scene's own, and `<bone>`s inside that
  layer, one for each bone, with ids the rig has; `<shape id weight>`s beside them weigh the rig's shapes
  (0 to 1), up to 16, with ids the rig has.
- `attach="layer/bone"` or `attach="layer"` (its mesh) on any node names a layer with an `id` and a `rig`; no
  circles, at most four one to another, and in an attached group only to a layer of that group. The node's
  `x`, `y`, `width` and `height` are then in the units of that layer's box.
- `when` takes one condition: a data name, `$id`, either with `=`/`!=` a word or value, or `!` in
  front. Settings' own `when` may only name another toggle or choice, never in a circle.
- `<tr lang label [detail]/>` inside a setting, a group or an option names it in `zh-Hans`, `zh-Hant`,
  `en` or `ja`; the app shows the one in its language, else `label`.
- Limits: 64 nodes, 4 levels of groups, 8 effects a node and 32 in all, 8 emitters and 20 000
  particles, 32 pictures, 1 video, 4 Lottie animations, 8 shaders, 8 rigs, 16 sounds, 64 settings,
  64 motions a node, bone, shape or camera, 256 keys a `<keys>` and 8192 in all, 64 clips, 512 KB of
  `scene.xml`, 512 MB of textures.
- At most one `<greeting sounds="a b" volume="0.8"/>`: literal `<sound>` ids and a volume, no `$id`
  and no `when`. It only suggests the theme's greeting, which the user changes on the theme's page.
  It is not a node: a scene still draws at least one node.

## Design

- **Work at the screen's shape.** By default the stage covers each screen and is cut at its sides on
  other shapes; keep faces and focal points away from the stage's edges. Corner marks belong on
  `space="screen"`.
- **Gentle motion reads as alive; big motion tires.** A lock screen is looked at for seconds, often
  in the dark: keep periods long (3 to 40 seconds), amplitudes small, and leave most of the picture
  still.
- **Characters:** `bend` with a mask over the hair or hem, `breathe` with a mask over the chest,
  blinking as a frame sequence with `gap`. Paint masks soft, over what moves and where it moves to.
  Long hair, ribbons and sleeves: a rig with a chain of bones down each strand and a `<sway>` on its
  first bone, strands side by side 0.05 to 0.1 apart in `phase`. Put bones that nothing moves in what
  stays still. Eyelids and mouths: shapes of the rig (`shape` lines in `rig_preview`), their `weight` in
  a `<clip>` with a `gap` for blinking; the bones still turn them with the head. A picture that goes with a
  figure is a layer of its own with `attach`: to the mesh where it must fit the picture under it (an eyelid, a
  blush), to a bone for what is worn and keeps its shape (a hairpin, glasses).
- **Time:** put most keys on the main timeline (`<keys>` without `duration`), so that what moves
  keeps in step, and make its last key the first one's value with `ease="auto"` for a seamless loop.
  A breath or a sway out and back needs two keys of the same value: `ease="bezier"` with `handles`
  bulges between them (`scene-format.md`), where every other ease is flat.
  What has its own rhythm, such as a blink at random moments, goes in a `<clip>`: every `<keys>` in it
  moves at once, both eyelids, or the lids and a bone of the head. A clip `by="clock.day"` or
  `by="wake"` follows the day or the wake-up instead of time.
- **Light and shade** painted on layers of their own: `blend="multiply"` for shade, `screen` or `add` for glow,
  `soft-light` or `overlay` for a colour cast over the whole picture, `color-dodge` for small strong highlights. All but
  `normal`, `add`, `screen` and `multiply` read what is below, so crop those layers to what they show.
- **Depth:** give far layers a low `depth` and near ones a high one, and move the camera slowly.
  Overlays that cover the screen say `depth="0"`.
- **Particles that look painted, not pasted:** give them a wide `size-random` and some
  `opacity-random`, and a `distance` such as `0 0.8` so that one emitter has near and far ones. A
  little `defocus` with `focus` on the far ones blurs the few large near ones. Keep them off faces:
  put the emitter under the figure's layer, or give it a `mask`. Let them grow and fade with
  `<over-life>` curves, mix two or three pictures in `source`, pour them from a painted `emit-mask`
  (petals off branches, sparks off a blade), and stir dust or smoke with a little `turbulence`.
- **Give the user settings** for what they will want to change: weather on or off and how much,
  colours, how strongly things move. Group them, and hide dependent ones with `when`.
- **Keep it fast:** keep textures under 300 MB and prefer a few effects on the parts that need them
  to effects over everything. The importer cuts transparent margins and shrinks pictures larger than
  any screen shows them, but not what particles wear or what sits under a moving size; size those
  to the stage yourself. `scene_check` reports the video memory, which pictures get smaller, and
  warns about oversized pictures it cannot shrink.
- **Greetings are heard by whoever is in the room, at every unlock.** Keep them short and quiet
  (`volume` around 0.5 to 0.8), and suggest several lines so the random draw has something to vary;
  label each so the user can tell them apart.
- **Shaders:** a layer shader returns straight colour; an effect shader reads premultiplied
  `source` and returns premultiplied colour. Write `main(float2 uv : TEXCOORD0)` only.

## Checking and previewing

With a build of AnimeLogon (`cmake --preset x64`, then
`cmake --build --preset x64-release --target scene_check scene_preview rig_preview scene`; the programs are in
`build\x64\bin\Release\`):

```powershell
scene_check my-scene                          # the reader's verdict, with the line of each error
scene_check --pack my-scene my-scene.alscene  # checked, then packed as a stored zip
scene_preview my-scene still.png --time 3     # the scene at 3 s, drawn by AnimeLogon's renderer
scene_preview my-scene frames --frames 8 --fps 4 --width 2560 --height 1080 petals=false
```

`scene_preview` imports the scene as AnimeLogon does, in the sandboxed renderer, and draws it at
full quality. `--day`, `--wake`, `--month`, `--battery`, `--progress` and `--state` set the inputs,
and `--audio sound.wav` is what it hears.
Look at the pictures before you deliver.
