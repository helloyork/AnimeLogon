# The scene format

A scene is an animated wallpaper described by one XML file, `scene.xml` (format 3, or 4 with
[HDR highlights](#hdr-highlights)), and the
pictures, masks, video, Lottie animations and shaders it names. Every frame is worked out from
the moment and the inputs alone, so any moment can be drawn directly: the still picture, a
preview at a chosen time and the lock screen all draw the same thing. Nothing in a scene runs
code but its shaders, which are checked against a fixed contract and run in a sandbox; there are
no scripts, expressions, links or text.

Every attribute of the nodes, particles and built-in effects, the data names and the limits are in
[attributes.md](attributes.md), generated from AnimeLogon's reader.

## The package

A scene travels as an `.alscene`: a zip of stored (uncompressed) entries holding `scene.xml` at
its root and the files it names, by paths of up to four parts of letters, digits, `.`, `_` and `-`,
such as `art/sky.png`. `scene_check --pack <folder> <out.alscene>` writes one.

| File | Kinds |
|---|---|
| Pictures and masks | PNG or JPEG. Imported as compressed textures (BC7; BC4 for masks). |
| Video | MP4, MOV, MKV or WebM, transcoded as AnimeLogon's video wallpapers are. |
| Lottie | JSON, drawn with ThorVG. Expressions are not run. |
| Shaders | HLSL source, compiled when imported (see Shaders below). |
| Rigs | `.rig`, a mesh over a picture with its bones and weights (see Rigs below). Kept as they are. |
| Sounds | WAV, MP3, M4A (AAC) or FLAC, at most 30 seconds. Imported as 48 kHz stereo WAV. |

When it is imported, AnimeLogon draws the scene once in its sandboxed renderer at the moment `still`
for the still picture and thumbnail, and measures how fast this PC draws it. It also keeps each
picture no larger than it is needed, without changing how the scene looks: fully transparent margins
are cut away, and a picture with more detail than a 4K screen (or this PC's largest, when larger)
can show of it is made smaller. A picture is still laid out by its own size.

## `<scene>`

```xml
<scene format="3" name="Snowfall" author="Your name" width="1920" height="1080" still="12" length="12">
  <settings>...</settings>
  <assets>...</assets>
  <clips>...</clips>
  <camera>...</camera>
  ...nodes...
</scene>
```

| Attribute | Value |
|---|---|
| `format` | `3`, or `4` when anything in it says `hdr` ([HDR highlights](#hdr-highlights)). A scene written as format 2 is read as format 3 and means the same. AnimeLogon writes the lowest format that holds the scene. |
| `name` | 1 to 64 characters. |
| `author` | Up to 64 characters. |
| `width`, `height` | The stage: the scene's own size in points, 16 to 16384. Default 1920 x 1080. |
| `still` | The moment, in seconds, the still picture and thumbnail show. Default 0. |
| `length` | The main timeline, in seconds, 0.1 to 3600 (see Time below). Default 12. |

**The stage lies on each screen as the theme's fit says**, as a picture wallpaper does. **Fill**, which
a theme starts with, scales it until it covers the screen, so on a screen of another shape its sides
(or top and bottom) are cut, around the theme's focal point; **Fit** shows the whole stage between
bars, and **Stretch** gives it the screen's shape. Keep what matters away from the stage's edges, or
pin it to the screen with `space="screen"`. With several screens, each draws the scene at its own
shape, at the same moment.

## Assets

```xml
<assets>
  <image id="sky" file="art/sky.png"/>
  <image id="pixel" file="art/pixel.png" exact="true"/>
  <mask id="hair" file="art/hair-mask.png"/>
  <frames id="blink"><frame file="art/eyes-0.png"/><frame file="art/eyes-1.png"/></frames>
  <video id="sea" file="sea.mp4"/>
  <lottie id="badge" file="badge.json"/>
  <shader id="aurora" kind="layer" file="aurora.hlsl"/>
  <shader id="ripple" kind="effect" file="ripple.hlsl"/>
  <rig id="girl-rig" file="rigs/girl.rig"/>
  <sound id="hello" file="voice/hello.mp3"/>
</assets>
```

- `<image>`: a picture. `exact="true"` keeps it uncompressed (pixel art, fine gradients); it takes
  four times the memory.
- `<mask>`: a grey picture. White is where a mask lets something through, black where it does not;
  greys are in between. Paint soft edges.
- `<frames>`: 1 to 120 pictures played in order (blinking eyes, a flame). `exact` is taken here too.
- `<video>`: at most one in a scene.
- `<lottie>`: at most four.
- `<shader>`: `kind="layer"` draws a layer; `kind="effect"` is an effect on a node. At most eight.
- `<rig>`: what bends a layer. At most eight.
- `<sound>`: a short sound for the theme's greeting (below), with an optional `label`. At most 16,
  30 seconds and 32 MB each.

Ids are letters, digits, `-` and `_`, starting with a letter, and unique across the scene.

## Nodes

Nodes are drawn in the order written, later ones on top.

| Element | Draws |
|---|---|
| `<layer source="...">` | A picture, frame sequence, video, Lottie animation or layer shader. |
| `<fill color="...">` | A colour, or a gradient with `colors`. |
| `<particles>` | A particle emitter (see Particles). |
| `<group>` | Its child nodes, moved, scaled, turned and faded together. Groups nest up to four deep. |

**Placing a node.** A node has a box. `x` and `y` place the box's `anchor` point: on the stage, or
within its group. The box's size is `width` and `height`; left out, a layer takes its source's size,
a fill or emitter the box it is in, and a group the extent of its children as written; with only one
of the two written, the other keeps that natural shape. `full="true"` makes the node cover the box
it is in (the stage, at the top level), as `fit` says. `rotation` and `scale` turn and grow the box
about its `pivot`.

**Groups** scale their children with their box: a group 980 points tall whose children reach 490
points draws them twice their size. A group with an `opacity` below 1, a `blend` other than
`normal` or a `mask` is drawn as one picture first and then composited, so its children do not
show through each other.

**Pinned to the screen.** `space="screen"` places a node against the screen instead of the stage,
so it is never cut: `anchor` picks the screen's corner or edge, and `x` and `y` are in percent of
the screen's height from there. Its size still follows the stage's scale.

**Masks.** `mask="id"` hides the node where the mask is black. The mask covers the node's box.

**Attached.** `attach` makes a node go with a bone of a layer, or with its mesh; see
[Attaching a layer](#attaching-a-layer).

**Blending.** `blend` says how the node's colours are combined with what is below it; see
[Blend modes](#blend-modes).

**Highlights.** `hdr` makes a node brighter than white on an HDR display; see
[HDR highlights](#hdr-highlights).

**Conditions.** `when` on a node or an effect shows it only while a condition holds: a data name
(`media.state=playing`, `clock.period!=night`, `battery.level`) or a setting (`$snow`,
`$style=night`, `!$stars`). One condition an element.

**Hidden.** `hidden="true"` on a node or an effect leaves it out of the picture, whatever its `when` says,
while it keeps its room in its group. It is for trying a scene without something: take out what a finished
scene does not show.

### Blend modes

| `blend` | What it does |
|---|---|
| `normal` | Covers what is below. |
| `darken` `multiply` `color-burn` `linear-burn` | Darken: shadows, stains, night. White changes nothing. |
| `lighten` `screen` `color-dodge` `add` | Lighten: light, glow, sparks. Black changes nothing. `add` is Photoshop's Linear Dodge (Add). |
| `overlay` `soft-light` `hard-light` `vivid-light` `linear-light` | Darken with dark colours and lighten with light ones, from gentle to strong. Middle grey changes nothing. |
| `difference` `exclusion` | How far the colours are apart. Black changes nothing. |
| `hue` `saturation` `color` `luminosity` | Take that part of the colour from the node and the rest from below. |

The formulas are Photoshop's, worked out on the colours as they are stored (sRGB), as Photoshop does unless it
is set to blend in linear light. Opacity has the outcome show less, except in `color-dodge`, `color-burn` and
`difference`: there, as in Photoshop, a fainter node dodges, burns or differs by less. A `mask` counts as opacity in
these three too, where Photoshop's layer masks fade the outcome.

- **Inside a group** that is drawn as one picture (above), a child is blended with the children below it in the
  group, not with what is under the group.
- **Particles** in `normal`, `add`, `screen` and `multiply` are blended one by one. In the other modes all of an
  emitter's are first drawn over one another, then blended as one picture.
- **Components between the layers.** A theme can have components under a layer. What a mode makes of the layers below is
  exact there too, but a component is drawn by another program and its colours are not known: the layer lets
  through as much of it, in one amount for all colours, as makes a white one come out as bright as it should,
  and no more than the darkened layers leave room for. A white clock under a `multiply`, `soft-light` or `hard-light`
  layer is right, or nearly; a coloured one is tinted less than it would be; `difference` and `exclusion` do not invert it;
  and where `color-burn`, `linear-burn`, `vivid-light` or `difference` makes the layers nearly black, it nearly goes. Put
  such layers under the components.

## HDR highlights

```xml
<scene format="4" name="Lanterns" width="1920" height="1080">
  <layer source="night" full="true"/>
  <layer source="lanterns" hdr="4">
    <wave property="hdr" amplitude="0.5" period="3"/>
  </layer>
</scene>
```

On a display in HDR a scene can be brighter than SDR white, the white of everything else on the screen.
`hdr` on a node, 1 to 20 and 1 when left out, is how bright its light is as a multiple of SDR white: at
`hdr="4"` the node's white is four times as bright, and its other colours brighter alike, as light is, not
as a brighter colour is. It can move (`keys`, `wave`, `wander`, `drive`) and be a setting (`hdr="$glow"`).
On a group it multiplies its children's, and the group is drawn as one picture first, as with an `opacity`
below 1.

Every display shows the scene within what it can. A display in HDR whose brightest is known brings the
scene's brightest within it, and leaves SDR white and everything darker where it is. A display in SDR, the
settings app and the still picture bring the scene's brightest to white instead, so there the whole scene is
a little darker near white than without `hdr`; light colours that were white are only near it. Give `hdr`
to what should glow (lights, the sun, sparks) and leave the rest at 1.

- A scene with `hdr` anywhere is format 4, which AnimeLogon 1.4 and earlier do not import: they say a newer
  version is needed. A scene without it stays format 3 and is drawn exactly as before.
- Its frames are drawn with more than eight bits a colour, which takes twice the graphics memory of a
  scene without highlights.
- Light past white is kept through `normal` and `add` blending and through `blur`, `glow` and the other
  effects that move light about. The other blend modes and the effects that work a colour out from one between
  black and white, such as `grade`, are made for colours up to white: put the bright node above them, or give
  `hdr` to a group that holds them.
- A node at `hdr="1"` is exactly as it would be without it.

## The camera

```xml
<camera>
  <wander property="x" amplitude="24" period="40"/>
  <drive property="scale" by="wake" from="1" to="1.04"/>
</camera>
```

At most one `<camera>`. It draws nothing; its motions move `x`, `y`, `scale` and `rotation`, and
each top-level node follows by its `depth`: 0 stays put, as if far away; 1 moves fully. Different
depths give parallax. A fill or overlay that covers the stage moves too unless it says
`depth="0"`, and then an edge of the screen shows past it; `scene_check` warns about this.

## Motions

Motions sit inside a node (or the camera) and move one of its properties: an attribute whose
**Moves** column in [attributes.md](attributes.md) says yes, an effect's attribute as
`<effect id>.<attribute>` (`glow.strength`), a layer shader's parameter as `param.<slot>`, an
effect shader's as `<effect id>.<slot>`, or a Lottie layer's slot as `slot.<id>`. Inside a `<bone>` they
move that bone (see Rigs).

| Element | Does |
|---|---|
| `<keys property>` with `<key at value ease>` | Sets the value from key frames, along time or an input (see Time). |
| `<keys property add="true" weight id>` | Adds the value from key frames, times its weight. |
| `<wave property amplitude period phase>` | Adds a sine. |
| `<wander property amplitude period>` | Adds a smooth random drift. |
| `<drive property by from to range smoothing>` | Sets the value from data or a setting. |

A property takes at most one `<keys>` or `<drive>` that sets it; any number of additive `<keys>`,
`<wave>` and `<wander>` add on top. Values, weights and amplitudes may be `$id`. At most 64 motions
on a node, a bone or the camera, 256 keys in a `<keys>` and 8192 in the scene.

**In what order.** Whatever order they are written in, a property is worked out so:

1. its value as written, or its default;
2. replaced by the one `<keys>` or `<drive>` that sets it, if there is one;
3. plus each additive `<keys>`, its value times its weight (0 to 1);
4. plus each `<wave>` and `<wander>`.

So a wave can sway what keys move, and additive keys can shake what a drive sets.

- **`<keys>`**: keys go in order of `at`, along what the keys follow (see Time): seconds, or the
  values of an input. A key's `ease` shapes the way from it to the next key: `linear` (default),
  `smooth`, `in`, `out`, `step` (holds, then jumps), `bezier`, or `auto`.
  **`bezier`** goes through two control points, written in one of two ways. `handles="x1 v1 x2 v2"`
  gives their heights in the property's own value: the first is `x1` of the way to the next key and
  `v1` above this key's value, the second `x2` of the way and `v2` above the next key's. So one
  stretch can rise and come back between two keys of the same value, as a breath does:
  `<key at="0" value="0" ease="bezier" handles="0.35 8 0.65 8"/><key at="4" value="0"/>` rises
  6, three quarters of 8. `bezier="x1 y1 x2 y2"` gives them as CSS's `cubic-bezier` does, as parts
  of the change from this value to the next (`y` from -10 to 10): between two keys of the same value
  it is flat. The Editor writes `handles`. They shape keys of one number; colours, and a shader's
  parameters of several numbers, take `bezier`.
  **`auto`** makes a smooth curve through the keys, as an animation program's automatic tangents do:
  at each key it keeps the slope between the keys either side, so there is no corner there, but it
  is flat at the first and last key and where the values turn, and never goes past either key of a
  stretch. A loop whose last key has the first one's value joins smoothly.
- **Additive keys**, `add="true"`, add their value to whatever the property is otherwise: a sway
  baked as keys over keys someone placed, or a beat on top of a slow drift. Their values are amounts
  to add, not places: of a property with a range, as much as that range below nothing or above it
  (an additive opacity from -1 to 1). `weight`, 0 to 1 (default 1), says how much: it can be `$id`, so the user turns
  it up or down, and with an `id` on the keys it is moved by a motion beside them as `<id>.weight`
  (`<drive property="gust.weight" by="$wind" from="0" to="1"/>`). Additive keys move numbers, not
  colours. At rest, as the Editor lays a scene out, they add nothing.
- **`<wave>`**: `amplitude` either side, `period` in seconds, `phase` 0 to 1.
- **`<wander>`**: drifts up to about `amplitude` either side, changing direction every `period`
  seconds or so.
- **`<drive>`**: maps `by`, a number data name (`audio.bass`, `wake`, `clock.day`) or a number
  setting (`$amount`), onto `from`..`to`. `range="a b"` is the input range, by default the setting's
  `min` and `max`, 1 to 12 for `date.month`, and 0 to 1 otherwise. With `audio.*`, `smoothing` (0 to 1,
  default 0.5) says how gently the value follows: it rises quickly and falls more slowly, both slower
  with more. At 0 a beat moves the value most of the way within a few frames, which suits a light; at
  0.5 the value is about a tenth of a second late, at 1 about a third, which suits slow things.

## Time

```xml
<scene format="3" name="Garden" width="1920" height="1080" length="12">
  <clips>
    <clip id="blink" length="0.3" repeat="once" gap="3-6"/>
    <clip id="day" by="clock.day"/>
  </clips>
  <layer id="hero" source="hero">
    <keys property="y"><key at="0" value="820" ease="auto"/><key at="6" value="812" ease="auto"/><key at="12" value="820"/></keys>
  </layer>
  <layer id="lid-left" source="lid" x="980" y="310">
    <keys property="scale-y" clip="blink"><key at="0" value="0" ease="out"/><key at="0.12" value="1" ease="in"/><key at="0.3" value="0"/></keys>
  </layer>
  <layer id="lid-right" source="lid" x="1060" y="312">
    <keys property="scale-y" clip="blink"><key at="0" value="0" ease="out"/><key at="0.12" value="1" ease="in"/><key at="0.3" value="0"/></keys>
  </layer>
  <layer id="sky" source="sky" full="true">
    <effect id="warm" type="tint" color="#FF9040"/>
    <keys property="warm.amount" clip="day"><key at="0" value="0"/><key at="0.25" value="0.6"/><key at="0.5" value="0"/><key at="0.75" value="0.6"/><key at="1" value="0"/></keys>
  </layer>
</scene>
```

A `<keys>` follows one of four things:

- **The main timeline**, when it says none of the others: the scene's `length` seconds, over and over
  from the moment the scene starts. Its keys are from 0 to `length`. Keys that all follow it keep in
  step with each other, however many there are: the place to put most of a scene's motion.
- **A run of its own**, `duration` seconds long, with `repeat`, `delay` and `gap` as a clip has
  them (below). Its keys are from 0 to `duration`. Its rests are its own: two such `<keys>` with the
  same `gap` rest at different moments.
- **A clip**, `clip="blink"`: the clip's time, which every `<keys>` that names it shares, wherever in
  the scene they are. Two eyelids in one clip blink at the same moments, and a bone and a layer move
  together.
- **An input**, `by="audio.bass"`, a number data name or a number setting: the keys' `at` are values
  of it, in order, any numbers, and the value follows the curve the keys and their eases make, holding
  below the first and above the last. Where a `<drive>` maps its input onto a straight line, keys make
  any curve: a light that answers the bass only above a threshold, a colour through the day. With
  `audio.*`, `smoothing` is as a drive's. An input not known now (no battery) holds the keys at their
  first.

`<clips>`, at most one, holds up to 64 `<clip>`s, each with a unique `id`:

| Attribute | Value |
|---|---|
| `length` | Seconds of one run, 0.01 to 3600; its keys are from 0 to this. Needed unless the clip has `by`. |
| `repeat` | `once` holds the last keys after one run; `loop` (default) runs again; `bounce` runs there and back. |
| `delay` | Seconds after the scene starts before the first run. Default 0. |
| `gap` | `3-6`: rests at the first keys for a time from 3 to 6 seconds between runs, picked anew each time. |
| `seed` | 0 to 1000000: other rests. Default 0. |
| `by` | Instead of time, an input whose values the keys' `at` are: `clock.day`, `wake`, `battery.level`, `$setting`. Takes none of the attributes above. |
| `smoothing` | With `by="audio.*"`, as a drive's. |

The rests are worked out from the moment, so they are the same every time that moment is drawn, and
from the clip's `id` and `seed`, not from where the clip or its keys are written: adding a layer does
not move them. A `<wander>`'s drift and the rests of keys with their own `gap` come likewise from the
layer's `id` (or bone's, or the camera), the property and how many motions of that property come
before it: adding or removing a layer, or a motion of another property, leaves them as they were.
`by="wake"` runs as the lock screen fades in once the user wakes it, 0 to 1;
`by="clock.day"` through the local day, 0 at midnight, 0.5 at noon.

The still picture is the scene at `still` seconds, whatever its timeline: keys on it, and clips, are
where they are at that moment. It is drawn at noon (`clock.day` 0.5), with no battery known, nothing
playing, and silent. Where the lock screen shows a still in place of a scene that follows the time of
day, the date or the battery, it draws that one for the time it is shown at, and again as they change.

## Effects

```xml
<layer source="hero">
  <effect type="bend" mask="hair" strength="0.5" period="3.2" root="top"/>
  <effect id="glow" type="glow" mask="lamp" radius="0.2" color="#FFC070"/>
  <drive property="glow.strength" by="audio.bass" from="0.6" to="1.4"/>
</layer>
```

Effects sit inside a node, up to eight, and run in the order written on the node's own picture.
Each can take a `mask` (only where it is white), a `when`, and an `id` so motions can move its
attributes. The built-in effects and their attributes are in [attributes.md](attributes.md).

**Part of an effect.** Every effect, an author's shader too, takes `mix`, from 0 to 1: how much of it shows
over the picture as it was before that effect. 1, unwritten, is all of it; motions move it as any other
attribute (`glow.mix`), to bring an effect in and take it out. For an effect that colours or lights, half is
half as strong. One that pushes the picture is not pushed half as far: the picture where it was and the pushed one are
blended, and what moved is seen twice, faintly. Use its own `strength` (or `amount`, `angle`) for a smaller
movement. With a `mask`, only the masked part changes anyway, and `mix` is how much of that shows. At 0 the
effect is not worked out, and one that stays at 0 costs nothing.

How effects are drawn, which matters when you design with them:

- **Distances are fractions of the node's box height** (a bend's, of the box's length from its
  root), so an effect looks the same at any size.
- **The node is drawn into its own picture**, at the size it covers on the screen, with a margin for
  what its effects move or spread outward; then the effects run in the node's own frame (a turned
  node's bend still hangs from its own top) and the result is composited. A group with effects is
  drawn whole into that picture: children outside its box and margin are cut.
- **A `full` node repeats its edges** outward instead of reading transparency there, so blurring a
  backdrop never shows what is below at the screen's edges.
- **At the picture's end nothing is pushed away from it.** Where a node's picture reaches the side of a
  `full` node, or a side of its box that lies along the edge of the stage, `bend`, `wave`, `rings`,
  `flow`, `water`, `jitter`, `haze`, `split` and a rig's bones ease out towards that side, so that a
  figure cut off there shows no gap and no streaks. Along the side it moves as everywhere. A box that
  goes on past the edge of the stage may move in by as much. Anywhere else a node moves whole. The same
  holds in a group with effects of its own, unless the group is turned.
- **Masks on moving effects** scale the movement, so edges blend instead of tearing. What moves
  outside the mask is cut off: paint the mask over what moves and over where it moves to.
- **Blur, glow and rays** work at a lower resolution at the user's lower qualities (half at high and
  automatic, a quarter at medium and low) and look about the same.

**Water** is `water` with the horizon where the picture has it, even if something stands in front of
it, and a mask that leaves out the shore and whoever is in the water:

```xml
<layer source="lake" full="true">
  <effect id="lake" type="water" horizon="0.42 0.42" strength="0.5" glints="0.5" mask="surface"/>
  <drive property="lake.glints" by="audio.level" from="0.3" to="0.8"/>
</layer>
```

It stays inside the node's own outline. Only `strength` and `glints` can be moved by motions: the
others lay out the ripples, and would make them jump.

**Bringing a character to life** often needs no bones: `bend` with a mask over the hair or a hem,
`breathe` with a mask over the chest, and a frame sequence with `gap` for blinking. Long hair in
several strands, ribbons and sleeves look better with a rig.

### Effect shaders

```xml
<effect id="water" source="ripple" mask="pond">
  <param slot="0" value="$strength"/>
  <param slot="1" value="14 1.5"/>
</effect>
```

`source` names a `kind="effect"` shader. `<param slot="0".."15" value>` fills `param[slot]`, a
number, up to four numbers, or a colour; a value is either written out or a whole `$id`.

## Rigs

```xml
<layer source="girl" rig="girl-rig" x="1200" y="1080" anchor="bottom" height="1000">
  <effect type="sheen" mask="hair"/>
  <bone id="hair-1">
    <sway strength="$wind" period="12" swings="3" lag="0.35" phase="0.1"/>
    <drive property="sway.lean" by="audio.bass" from="0" to="2"/>
  </bone>
  <bone id="breast"><wave property="scale-y" amplitude="0.01" period="4"/></bone>
</layer>
```

A rig is a mesh over a layer's picture, bones in it, and how much each place of the mesh follows each
bone. `rig_preview` makes one from a picture and a few lines of text. Its bones are fixed, as the mesh
was made for them: the scene only names those it moves, and one the rig does not have is an error.
The rig's picture is an `<image>` or `<frames>` of the scene's own (or a choice between some), of the
shape the rig was made for; not an `<image>` setting, whose picture has another outline.

- **`<bone id>`**, one for each bone that does anything: `rotation`, `x`, `y`, `scale-x` and `scale-y`
  are how it is held, and motions inside it move them. What hangs from a bone goes with it. `x` and `y`
  are in widths and heights of the layer's box.
- **`<sway>`** in a bone moves it and all that hang from it as hair does in a light wind: nothing at the
  root, most at the tip, and the tip late. It is the same however many bones there are, and repeats
  exactly after `period`. Motions of the bone move its numbers as `sway.<attribute>`, but for `period`,
  `swings` and `seed`.
- **With sound**, drive `sway.strength` or `sway.lean`, over a small range and with the default
  `smoothing` or more: a tip that is thrown about looks wrong. `sway.phase` and `sway.lag` say where
  in its swing the strand is, so sound makes them shake.
- **Only what is drawn bends.** The layer's box, its anchor and its pivot stay as they are. What swings
  out of the box is drawn.
- **Effects and the layer's mask come first, then the bones**, so a painted area stays on the hair as it
  moves. `glow`, `rays` and `blur` go past the outline: from the first of them on, the effects work on
  the bent picture, and their masks are bent with it. A layer's `mask` is applied before that, so with a
  rig its glow may spread past the mask.
- **Effects that push the picture outward** (`bend`, `wave`, `haze` and the like) are cut off where the
  mesh ends, 1.5% of the picture's longer side past its outline, or as far as `rig_preview --margin`
  said. Close to each other, two strands share what is between them.
- `opacity` and `blend` apply to the bent layer as a whole: strands do not show through each other.
- Strands that are drawn over one another, with no gap between them, are one sheet to the mesh. Give
  them nearly the same sway, or put them on layers of their own.

### Shapes

```xml
<clips><clip id="blink" length="0.3" repeat="once" gap="3-6"/></clips>
<layer source="girl" rig="girl-rig">
  <bone id="head"><wander property="rotation" amplitude="2" period="5"/></bone>
  <shape id="eyes-shut">
    <keys property="weight" clip="blink"><key at="0" value="0" ease="out"/><key at="0.12" value="1" ease="in"/><key at="0.3" value="0"/></keys>
  </shape>
  <shape id="smile" weight="$smile"/>
</layer>
```

Besides its bones a rig may have up to 16 shapes: an eyelid shut, a mouth open, a sleeve gathered. A
shape says how far some points of the mesh go from where they rest. `<shape id>` beside the bones
says how much of it the layer shows: `weight` from 0, none of it (the default), to 1, all of it, in
proportion between. Motions inside the shape move `weight` as any other property, after the same
rules (keys on the main timeline or in a clip, additive keys, waves, drives, `$id`), and the weight is
held within 0 to 1 whatever they add. As with bones, the rig decides which shapes there are; one the
rig does not have is an error.

- **The shapes come first, then the bones.** Each point goes by every shape's offsets times its
  weight, and the bones then bend it from there, so shut eyes turn with the head and a lifted hem
  sways as hair does. Two shapes over the same points add up.
- A shape moves the mesh, not the picture: the eyelid that comes down is the picture's own eyelid,
  stretched over the eye. What is under it at rest is not drawn twice.
- `rig_preview` makes shapes from `shape` lines (Checking and previewing).
- A layer with shapes keeps all of its picture when imported, as a shape may stretch any part of it.
- Shapes cost a little time on the processor for each point they move, each frame they change.

### Attaching a layer

```xml
<layer id="girl" source="girl" rig="girl-rig" x="1200" y="1080" anchor="bottom" height="1000">
  <bone id="head"><wander property="rotation" amplitude="2" period="5"/></bone>
</layer>
<layer source="hairpin" x="410" y="96" attach="girl/head"/>
<layer source="eyelid" x="352" y="180" attach="girl"/>
```

`attach` on a `<layer>`, `<fill>`, `<particles>` or `<group>` makes it go with a layer that has a rig, named by
its `id`: `attach="layer/bone"` with one of its bones, `attach="layer"` with its mesh.

- **With a bone**, it goes where the bone takes its pivot and turns as the bone turns. Where the bone is
  stretched, so is the way to the pivot, but what is attached stays as large as it is: a hairpin does
  not swell as the chest breathes.
- **With the mesh**, it lies on the layer's picture and is bent as that is, each point by the bones and shapes
  that move the picture under it. An effect that moves the layer's picture, such as `bend` or `breathe`, does
  not move it: where a patch lies, let bones do the moving. What has to fit the picture exactly, such as an eyelid, a blush or a patch
  over part of a face, goes here: near a joint the picture follows several bones at once, and no one bone
  keeps to it. Past the edge of the mesh, it goes on as the nearest edge does. Particles are not bent: they
  are born in the box where the mesh takes its pivot, turned and scaled as the mesh is there.
- **Its numbers are in the layer's box.** `x`, `y`, `width` and `height` are in the units of that box, from its
  top left, as the box is written and with the bones and shapes at rest, whatever the layer's own place,
  turn and scale are. `anchor`, `pivot`, `scale`, `rotation`, motions and effects work on top as ever, and
  `full="true"` covers the box.
- **The order stays.** It is drawn where it is written, before or after the layer and in any group. It does not
  take the layer's opacity, effects, mask or `when`: a hidden layer carries it still. Its own `space` and
  `depth` do nothing, and it takes no room in the group it is in.
- The layer it names has an `id` and a `rig`, and the rig has the bone. Nothing goes with itself, by way of others or
  of a group; at most four are attached one to another; and in a group that is attached, only to a layer of
  that same group. `attach` takes no `$id`.

## Layer shaders and Lottie

A layer whose source is a `kind="layer"` shader draws its box with it; `<param slot value>` inside
the layer fills `param[slot]`. A Lottie layer is drawn at the size it covers; `<slot id value>`
inside it sets the animation's slots (colours, numbers) by their ids in the file.

## Shaders

Shaders are HLSL for pixel shader model 5.0, compiled in AnimeLogon's sandbox when imported. Write
only `main`; AnimeLogon puts these declarations before it:

```hlsl
cbuffer Scene : register(b0) {
    float time; float2 resolution; float day;
    float battery; float progress; float playing; float wake;
    float4 audio;
    float month; float3 reserved;
    float4 param[16];
};
Texture2D<float4> source : register(t0);
Texture2D<float4> mask : register(t1);
SamplerState linearClamp : register(s0);
```

```hlsl
float4 main(float2 uv : TEXCOORD0) : SV_Target { ... }
```

- `uv` runs from (0, 0) at the box's top left to (1, 1) at its bottom right.
- `time` is seconds since the scene started. `resolution` is the box's size in pixels. `day` is 0 to 1 through the local day,
  `battery` and `progress` are 0 to 1 or -1 when unknown, `playing` is 2 playing, 1 paused, 0 none,
  `wake` 0 to 1, `audio` is level, bass, mid and treble 0 to 1, `month` 1 to 12.
- **A layer shader** reads nothing but those numbers and returns straight (not premultiplied)
  colour; the layer's `opacity`, `blend` and `mask` apply as usual. `blend="add"` makes it light.
- **An effect shader** also reads `source`, the node's picture so far within its box, premultiplied
  by alpha, and `mask`, the effect's mask over the box (white everywhere when the effect has none),
  both at `uv`. It returns premultiplied colour for the box.
- Nothing else may be bound: other textures, buffers or samplers are refused, as is a shader that
  does not compile. `scene_check` compiles shaders against this contract.

## Particles

```xml
<particles id="petals" preset="petals" source="petal" rate="$amount" emit="top" wind="20" seed="7" depth="0.8"/>
```

An emitter gives off particles from its box: just outside an edge (`emit="top"` and so on), at its
centre, along its middle across, or anywhere in it. Left without a size, the box is the one it is
in: the whole stage at the top level. From an edge of a box that reaches across the stage, what the
angle, the wind or gravity carries out at one side comes in at the other, so that slanting rain falls on
all of it. Each particle's place is worked out from the moment, its
number and the seed, so particles are the same every time a moment is drawn, and some are already in
flight at the scene's first moment.

At most `max` particles are alive at once (`rate` x `lifetime` when that is fewer); raise `max` for
dense rain. `preset` fills in what the element leaves out: `rain`, `snow`, `petals`, `fireflies`,
`stars`, `dust` (values in [attributes.md](attributes.md)). Each particle is blended on its own by
the emitter's `blend`, so `add` brightens where they overlap (in the modes that read what is below, see
[Blend modes](#blend-modes), all of them are blended as one picture), and an emitter can carry effects (a
`glow` on fireflies). The user's particle density setting thins every emitter.

**No two alike.** Each particle picks its own size, speed, opacity, starting angle and spin from a
range, two numbers from and to: `size-random="0.5 1.5"` makes some half and some one and a half times
`size`. Unwritten, the ranges are what particles always had: size 0.7 to 1.3 times, speed 0.8 to 1.2
times, the whole opacity, any starting angle and spin 0.5 to 1.5 times.

**Near and far.** `distance="0 1"` spreads the particles from as near as written (0) to four times as
far (1). One farther away is smaller and fainter, and slower by as much as it is smaller: it goes the
same way across the box in more time and stays as much longer, so as many particles are in the air
at once as without a distance, the farther ones born fewer. With the `normal` blend the farther ones
are drawn first. `focus` is the distance in focus, and `defocus` softens a particle by how far it is
from it: with `distance="0 1" focus="1" defocus="0.6"` the near ones are large and blurred and the
far ones small and sharp, as through a lens focused on the distance.

```xml
<particles preset="petals" source="petal" size-random="0.5 1.6" opacity-random="0.6 1" distance="0 0.8" focus="0.5" defocus="0.6"/>
```

AnimeLogon 1.2.1 and earlier do not know these attributes and refuse a scene that writes any of them.

**Over their lives.** An `<over-life>` curve inside the emitter says what a particle's `size`, `opacity`
or `color` is multiplied by as it goes through its life. Each `<key>`'s `at` is how far through its life,
0 at its birth and 1 at its end, and its `value` a multiple: a number for the size (0 to 100) and the
opacity (0 to 1), a colour for the colour, which multiplies each channel of `color` and its alpha.
Before the first key and after the last the value holds; between keys it eases as `<keys>` do
(`ease`, with `handles` or `bezier`, and `auto`). One curve for each of the three at most, each with 1 to 32 keys, and not
beside the older `size-end`, `opacity-end` or `color-end` of the same value: a curve takes their place.

```xml
<particles preset="dust" size="6">
  <over-life property="size"><key at="0" value="0.2" ease="auto"/><key at="0.25" value="1.2" ease="auto"/><key at="1" value="0.5"/></over-life>
  <over-life property="color"><key at="0" value="#FFFFFF" ease="smooth"/><key at="1" value="#FF9050"/></over-life>
</particles>
```

**Born on a mask.** `emit="mask"` with `emit-mask="<mask id>"` gives particles off where the mask is
bright: the mask lies over the emitter's box as a node's `mask` does, as many are born in a place as it
is bright there, none where it is black. The mask only says where they are born; where they go after
is the emitter's as ever, and the node's own `mask` still hides them where it is dark.

```xml
<particles emit="mask" emit-mask="branches" source="petal" speed="30" angle="100" gravity="20"/>
```

**Eddies and whirls.** `turbulence` carries each particle about the way it goes, up to about twice
that many points each way, by eddies `turbulence-scale` points across that change `turbulence-speed`
times a second; neighbours are carried alike, so they drift together like smoke or dust in a draught.
`vortex` turns each one about `vortex-center` (fractions of the box) as it ages, that many degrees a
second clockwise there, half as fast `vortex-radius` points out and slower beyond: a spiral of
particles leaving the centre, a slow swirl round it. Both are worked out from the particle's age, so
any moment can still be drawn directly. A streak (`stretch`) lies along the way it would go without them.

```xml
<particles emit="point" preset="fireflies" turbulence="40" turbulence-scale="150" vortex="25" vortex-radius="400"/>
```

**Several pictures.** `source` can name up to 8 pictures or frame sequences apart by spaces: each
particle wears one of them, as many each, picked by its number and the seed. Each picture is drawn
once for each of its frames, so many frames make many draws; `scene_check` warns past 16.

```xml
<particles source="petal-a petal-b leaf" preset="petals"/>
```

AnimeLogon 1.2.1 and earlier refuse a scene with any of these.

## Data

What a `when`, a `<drive>` and keys or a clip `by` an input can read: the time and clock, the date, the battery and power, what
is playing and how far through it, the sound playing on the PC, and how far the lock screen has
faded after the user woke it. The names are in [attributes.md](attributes.md). A scene shows no
text; put text over it with a component.

## Settings

```xml
<settings>
  <color id="lantern" label="Lantern colour" default="#FFB86B">
    <tr lang="zh-Hans" label="灯笼颜色"/>
  </color>
  <group label="Weather">
    <tr lang="zh-Hans" label="天气"/>
    <toggle id="petals" label="Falling petals" default="on"/>
    <number id="amount" label="Petals a second" min="2" max="40" step="1" default="12" when="$petals"/>
  </group>
  <choice id="style" label="Time of day" default="day">
    <option value="day" label="Day"><tr lang="ja" label="昼"/></option>
    <option value="night" label="Night"/>
  </choice>
</settings>
```

Settings work as in components: `toggle`, `number`, `choice`, `color` and `colors`, each with an
`id`, a `label`, a `default` and an optional `detail`, and any attribute of the scene may be `$id`.
A toggle's value is `true` or `false` unless it gives `on` and `off`. On top of that:

- `<group label>` shows the settings inside it together in the AnimeLogon app. Groups do not nest.
  The app lists the settings in no group first, then each group, all in the order written.
- `when="$id"`, `when="!$id"`, `when="$id=value"` or `when="$id!=value"` on a setting shows it
  only while a toggle or a choice says so, and only while that one is shown itself. It changes
  only what the app shows, never the scene. Settings shown under each other, however far round,
  are refused.
- `<tr lang label [detail]/>` inside a setting, a group or an option gives its name (and
  a setting's detail) in another language: `lang` is `zh-Hans`, `zh-Hant`, `en` or `ja`, once
  each. The app shows the one in its own language, else `label`. A label is at most 40
  characters.
- A choice's option values can be asset ids, so `source="$outfit"` changes a layer's picture.
- `<image id label default>` names an image asset the user can replace with one of the picture
  wallpapers in their library. A node whose `source` is `$id` keeps the box the default picture
  gives it and shows the chosen picture there, its middle cut to cover the box. An exported theme
  carries the default, not the user's picture.

A theme keeps the user's values; the same scene can appear in several themes with different values.

## Greetings

```xml
<assets>
  <sound id="hello" file="voice/hello.mp3" label="Welcome back"/>
  <sound id="cheer" file="voice/cheer.mp3" label="Good luck today"/>
  <sound id="night" file="voice/night.mp3" label="Working late?"/>
</assets>
<greeting sounds="hello cheer" volume="0.8"/>
```

Every theme in AnimeLogon has a greeting: after every sign-in and every unlock, once the desktop is
up, it plays one of its sounds, drawn at random and never the same one twice in a row. Nothing plays
on the logon screen itself. The user turns a theme's greeting on or off, sets its volume and chooses
its sounds on the theme's page, adding the scene's sounds or files of their own.

A `<greeting>` is the scene's suggestion for that: with one, the greeting starts on, at `volume`,
with `sounds`; without one, it starts off with no sounds. At most one, with no children. A greeting
is not a node: a scene still draws at least one node.

| Attribute | Value |
|---|---|
| `sounds` | `<sound>` asset ids, separated by spaces, each once. Required. |
| `volume` | 0 to 1. Default 1. |

A scene's other `<sound>`s are offered on the theme's page for the user to add. `label` names a
sound there; without one, its id does.

How loud a greeting plays is the theme's volume times AnimeLogon's volume and its greetings volume
in the app's Sound settings, then Windows' volume for AnimeLogon and for the device. It plays over
other apps' sound, and not while Windows has the device muted.

## Making scenes fast

Scenes often show on laptops' integrated graphics, at the lock screen, on battery.

- **Pictures** take video memory once compressed: about a byte a pixel (half for a mask, four for
  `exact`), a third more for their smaller copies. Keep the total at 300 MB or less; over 512 MB is
  refused, counted after the importer has cut and shrunk them.
- **The importer shrinks what it can tell the size of.** It works out how large each picture can
  appear from the boxes of the node and groups above it, the highest their `scale` can go (motions
  and settings included) and the camera's zoom by depth. It cannot for a picture particles wear, one
  under a `width` or `height` that moves or follows a setting, or one in a group with a size whose
  children come and go with `when`: those are kept as they are, so size them yourself. Masks and
  pictures marked `exact` are never made smaller; `exact` ones are still cut.
- **What does not move costs little.** A frame where nothing changes is not drawn again, and a node
  whose effects and properties do not change keeps its result. Motions, moving effects, particles,
  video and Lottie make frames.
- **Rigs** cost little to draw. A layer with a rig and effects keeps a picture of its own, as large as it
  is on the screen: 33 MB for one that fills a 4K screen, twice that with a `glow`, `rays` or `blur`.
- **Blend modes** other than `normal`, `add`, `screen` and `multiply` copy what is below the node first: about
  as much again as drawing it, by how much of the screen its box covers. Keep such layers to the size of what they show.
- **Effects** each cost about one more pass over the node's area; `rays` costs the most. Large
  particles that overlap a lot cost more than many small ones.
- The user chooses the quality, frame rates for mains, battery and energy saver, a video memory
  limit and particle density. At the automatic quality, a PC that falls behind lowers the frame
  rate, then the resolution, and finally shows the still picture.

## Checking and previewing

`scene_check <folder|scene.xml|.alscene>` reads the scene as the importer does, naming the line of
each problem, compiles its shaders, and prints what it holds, which pictures the importer makes
smaller and the video memory its pictures take, with warnings for what makes a scene slow or blurry.

`scene_preview <folder|.alscene> <out.png> [--time seconds] [--width N --height N]
[--frames N --fps N] [--day 0-1] [--wake 0-1] [--month 1-12] [--audio sound.wav] [id=value ...]`
imports the scene and draws it with AnimeLogon's own sandboxed renderer: one picture, or a folder of
frames. `--audio` is what the scene hears, from its beginning at 0 seconds.

`rig_preview <picture> <bones.txt> <folder>` makes `layer.rig` in the folder from a picture with
transparency and a text of bones, with pictures of the mesh, the weights and the movement to judge it by.
The text says in what size its coordinates are measured, then one thing a line:

```
size 560 640
bone bough - 10 46 550 40 stiff
chain b1 bough 70 65  72 153  74 242  74 330  70 418  63 507
sway b1-1 strength=9 period=15 swings=4
```

`bone <id> <parent or -> <head> <tail>` is one bone, `stiff` for what does not bend along its length (a
head, an arm); `chain <id> <parent or ->` is bones `<id>-1`, `<id>-2` and on through the points. What is
to stay still needs a bone too, one that nothing moves. `shape <id> <x> <y> <radius> <dx> <dy>` adds to
the shape `<id>`: the points within `radius` of `x y` go by `dx dy` at the middle and less towards the
rim; several lines with one id make one shape. `sway`, `wave`, `pose` and `show <shape> <weight>
[<period>]` lines only move the preview: the scene says it again in its own way.
