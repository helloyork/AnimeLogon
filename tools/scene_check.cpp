// Checks AnimeLogon scenes with the reader AnimeLogon itself uses, says what a scene costs to show,
// and writes the attribute reference generated from the scene reader. Not installed.
//
//   scene_check <path>...
//       Checks each path: a scene package (.alscene) or a folder laid out as one (scene.xml and the
//       files it names). scene.xml is read as the importer reads it, and errors name the line.
//       Every file it names must be there; pictures are measured, shaders compiled to the shader
//       contract. Then it prints what the scene holds, which pictures the importer makes smaller
//       because no screen shows all their detail, and how much video memory its pictures take once
//       compressed, warns about what makes a scene slow or blurry, and refuses what the importer
//       refuses (over 512 MB of textures). Sounds are decoded as the importer decodes them. A Lottie
//       file is only checked when imported.
//   scene_check --pack <folder> <out.alscene>
//       Checks the folder as above and writes it as an .alscene (a zip of stored entries).
//   scene_check --write-reference <file>
//   scene_check --check-reference <file>
//       Writes the attribute reference generated from the scene reader, or checks that <file> is
//       that reference, line endings aside.
//
// Exit codes: 0 all good (warnings allowed), 1 something was refused or differs, 2 usage.
#include <windows.h>
#include <objbase.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
#include "animelogon/xml.h"
#include "contract.h"
#include "transcode.h"

using namespace animelogon;
namespace fs = std::filesystem;
namespace sg = scenegraph;

namespace {

// What each attribute does, for the reference. A new attribute without a line here fails
// --check-reference, so the reference cannot fall behind the reader.
const std::map<std::wstring, std::wstring> kAbout = {
    {L"node.x", L"Where the node's anchor point goes, across: in stage points, or in its group's units inside a group. With "
                L"`space=\"screen\"`, in percent of the screen's height from the screen's anchor corner."},
    {L"node.y", L"The same, down."},
    {L"node.width", L"The box's width. Unwritten (or 0), a layer takes its source's size, a group the extent of its children "
                    L"and a fill or particle emitter the box it is in; when only one of `width` and `height` is written, the "
                    L"other keeps that natural shape. A group's children scale with its box."},
    {L"node.height", L"The box's height, as for `width`."},
    {L"node.anchor", L"Which point of the box `x` and `y` place. With `space=\"screen\"`, also which corner or edge of the "
                     L"screen they are measured from."},
    {L"node.space", L"`stage`: placed on the stage, which covers each screen and may be cut at its sides. `screen`: placed "
                    L"against the screen itself, so it is never cut; its size still follows the stage's scale."},
    {L"node.full", L"Covers the box it is in (the stage, at the top level) as `fit` says, centred. `x`, `y`, `width`, "
                   L"`height` and `anchor` are then ignored."},
    {L"node.fit", L"How a `full` node covers its box: all of it, cutting the overflow (`cover`); all of the node inside it "
                  L"(`contain`); or stretched to it."},
    {L"node.pivot", L"The point of the box that `rotation` and `scale` turn and grow about, as fractions of its width and "
                    L"height."},
    {L"node.rotation", L"Degrees clockwise about the pivot."},
    {L"node.scale", L"Grows or shrinks the node about its pivot."},
    {L"node.scale-x", L"Grows or shrinks it across only, on top of `scale`."},
    {L"node.scale-y", L"Grows or shrinks it down only, on top of `scale`."},
    {L"node.opacity", L"Opacity of everything the node draws. A group with an opacity below 1 is drawn as one picture and "
                      L"then faded."},
    {L"node.blend", L"How its colours are combined with what is below it, by the formulas image editors use: over it (`normal`); darkening "
                    L"(`darken` `multiply` `color-burn` `linear-burn`); lightening (`lighten` `screen` `color-dodge`, and `add`, which adds "
                    L"light); more contrast (`overlay` `soft-light` `hard-light` `vivid-light` `linear-light`); the difference "
                    L"(`difference` `exclusion`); or one part of the colour (`hue` `saturation` `color` `luminosity`). All but `normal`, "
                    L"`add`, `screen` and `multiply` read what is below: see [Blend modes](scene-format.md#blend-modes)."},
    {L"node.hdr", L"How bright its light is on an HDR display, as a multiple of SDR white: its white shows that many times as "
                  L"bright, its other colours brighter alike. 1 is as on any display. A display that shows less, an SDR one too, "
                  L"brings the scene's brightest within its own, which leaves the rest a little darker near white. In a group the "
                  L"group's multiplies its children's. A scene that uses it is format 4. See [HDR highlights](scene-format.md#hdr-highlights)."},
    {L"node.depth", L"How far the camera's motion moves it: 0 not at all (far away), 1 fully (near). Only nodes at the top "
                    L"level take part; a group's children move with the group. A full-screen overlay should say `0`."},
    {L"node.attach", L"The layer with a rig it goes with: `layer/bone`, with one of its bones, as a thing that is worn; `layer`, with "
                     L"its mesh, bent as the picture under it is. `x`, `y`, `width` and `height` are then in the units of that layer's "
                     L"box. See *Attaching a layer* in scene-format.md."},
    {L"node.mask", L"A mask over the node's box: it shows where the mask is white and is hidden where it is black."},
    {L"layer.source", L"What the layer shows. A frame sequence plays; a video plays stretched to the box; a Lottie animation "
                      L"is drawn at the size it covers; a layer shader draws the box."},
    {L"layer.fps", L"Frames a second of a frame sequence."},
    {L"layer.repeat", L"How a frame sequence plays: once (stopping on its last frame), over and over, or forwards and back."},
    {L"layer.gap", L"A frame sequence rests on its first frame this long between runs, a different time from the range "
                   L"each run. `2.5-6` with `repeat=\"bounce\"` blinks an eye."},
    {L"layer.rig", L"What bends the layer: a mesh over its picture, with bones and perhaps shapes. `<bone>`s inside the layer move "
                   L"the bones, `<shape>`s weigh the shapes. The picture is an `<image>` or `<frames>` of the scene's own, of the shape "
                   L"the rig was made for."},
    {L"bone.rotation", L"Degrees clockwise about the bone's head, from how it is at rest. What hangs from the bone turns with it."},
    {L"bone.x", L"Moved across, in widths of the layer's box, as the bone it hangs from is turned."},
    {L"bone.y", L"Moved down, in heights of the layer's box."},
    {L"bone.scale-x", L"Longer or shorter along the bone, with what hangs from it."},
    {L"bone.scale-y", L"Wider or narrower across the bone, with what hangs from it."},
    {L"sway.strength", L"How far the tip turns to either side at most, in degrees, however many bones there are. The root hardly moves."},
    {L"sway.period", L"Seconds until everything repeats exactly."},
    {L"sway.swings", L"Swings to and fro in one period. With several, each is a little different: `period=\"12\" swings=\"3\"` looks "
                     L"less mechanical than `period=\"4\"`."},
    {L"sway.lag", L"How far the tip is behind the root, in swings: the wave that runs down the strand."},
    {L"sway.irregularity", L"0 swings evenly; 1 hardly repeats within the period."},
    {L"sway.lean", L"How far the tip is turned all the time, in degrees, as by a steady wind."},
    {L"sway.phase", L"A head start, in swings. Strands side by side look best 0.05 to 0.1 apart."},
    {L"sway.seed", L"Picks another irregularity."},
    {L"shape.weight", L"How much of the rig's shape the layer shows: 0 none of it, 1 all of it, between in proportion. The shape moves "
                      L"the points first; the bones then bend them from there."},
    {L"scene.length", L"The main timeline, in seconds: `<keys>` that follow neither a `duration`, a `clip` nor `by` run along "
                      L"it, over and over."},
    {L"clip.length", L"Seconds of one run. Its keys' `at` are from 0 to this. Needed unless the clip follows `by`."},
    {L"clip.repeat", L"`once` holds the last keys after one run; `loop` runs again; `bounce` runs there and back."},
    {L"clip.delay", L"Seconds after the scene starts before the first run."},
    {L"clip.gap", L"Rests at the first keys between runs, for a time picked anew each time from this range: `3-6`. Every "
                  L"`<keys>` in the clip rests and runs at the same moments."},
    {L"clip.seed", L"Picks other rests. Without it a clip's rests come from its id, so clips with the same `gap` still rest at "
                   L"different moments."},
    {L"clip.by", L"Follows this input instead of time: its keys' `at` are values of it, as `clock.day` 0 to 1 or `wake`. "
                 L"Takes none of the time's attributes."},
    {L"clip.smoothing", L"With `by=\"audio.*\"`, how gently it follows the sound, as a `<drive>`'s."},
    {L"keys.duration", L"Seconds of a run of the keys' own, with `repeat`, `delay` and `gap`, as a clip of their own."},
    {L"keys.repeat", L"With `duration`: as a clip's."},
    {L"keys.delay", L"With `duration`: as a clip's."},
    {L"keys.gap", L"With `duration`: as a clip's, its rests the keys' own."},
    {L"keys.clip", L"Follows that clip's time or input, as every `<keys>` in it does."},
    {L"keys.by", L"Follows this input: the keys' `at` are its values, and between them the value follows the curve the "
                 L"keys and their eases make. Below the first and above the last the value holds."},
    {L"keys.smoothing", L"With `by=\"audio.*\"`, how gently it follows the sound, as a `<drive>`'s."},
    {L"keys.add", L"`true` adds the keys' value, times `weight`, to what the property is otherwise, instead of setting "
                  L"it. A property takes any number of additive keys besides one `<keys>` or `<drive>` that sets it. An "
                  L"additive `<keys>` may have an `id`."},
    {L"keys.weight", L"With `add`: how much of the keys' value is added. Moved as `<id>.weight` by a motion beside the "
                     L"keys, which needs the keys' `id`."},
    {L"key.at", L"Seconds into what the keys follow, from 0 to its length; or with an input, a value of it. In order."},
    {L"key.value", L"The property's value at `at`."},
    {L"key.ease", L"How the value goes from this key to the next: `linear`, `smooth`, `in` (slow, then fast), `out` (fast, "
                  L"then slow), `step` (holds, then jumps), `bezier`, or `auto`, a smooth curve through the keys that never "
                  L"goes past any of them and is flat at the first and the last."},
    {L"key.bezier", L"With `ease=\"bezier\"`: the curve's two control points, as CSS's `cubic-bezier`. Their heights are parts "
                    L"of the change to the next key's value, so between two keys of the same value the curve is flat."},
    {L"key.handles", L"With `ease=\"bezier\"`, in place of `bezier`: the curve's two control points with their heights in the "
                     L"property's own value. `x1` and `x2` are parts of the way to the next key, `v1` is added to this key's value "
                     L"and `v2` to the next key's, so the curve can rise and come back between two keys of the same value. For keys "
                     L"of one number each."},
    {L"fill.color", L"The fill's colour."},
    {L"fill.colors", L"A gradient instead of one colour."},
    {L"fill.gradient", L"Which way the gradient runs: top to bottom, or left to right."},
    {L"particles.source", L"What each particle looks like. Unwritten: a soft dot, or a streak when `stretch` is above 0. "
                          L"Several pictures apart by spaces: each particle wears one of them, as many each."},
    {L"particles.preset", L"A set of defaults (see Presets below). Anything written on the element wins."},
    {L"particles.rate", L"Particles born a second, at most `max` alive at once. The user's particle density setting thins "
                        L"them."},
    {L"particles.lifetime", L"Seconds each particle lives, give or take a fifth."},
    {L"particles.emit", L"Where they are born: just outside one edge of the box, at its centre (`point`), along its "
                        L"middle across (`line`), anywhere in it (`area`), or where `emit-mask` is bright (`mask`)."},
    {L"particles.speed", L"Speed at birth, in points a second; each particle's own is `speed-random` times it."},
    {L"particles.angle", L"Direction at birth, in degrees: 0 right, 90 down, 180 left, 270 up."},
    {L"particles.spread", L"Directions at birth spread over this many degrees around `angle`."},
    {L"particles.gravity", L"Downward pull, in points a second each second; negative pulls up."},
    {L"particles.wind", L"The air's drift across, in points a second; particles move with it."},
    {L"particles.drag", L"How fast a particle's own speed fades, a second; with gravity it settles at gravity / drag."},
    {L"particles.spin", L"Degrees a second each particle turns, either way and as many times as fast as `spin-random` "
                        L"picks. Each starts at an angle `rotation-random` picks."},
    {L"particles.size", L"Size in points; each particle's own is `size-random` times it."},
    {L"particles.size-end", L"Size at the end of a particle's life; unwritten, the same as `size`. An `<over-life>` curve "
                            L"for the size takes its place."},
    {L"particles.opacity-end", L"Opacity at the end of a particle's life; unwritten, 1. An `<over-life>` curve for the "
                               L"opacity takes its place."},
    {L"particles.color", L"Colour, which also tints a picture."},
    {L"particles.color-end", L"Colour at the end of a particle's life; unwritten, the same as `color`. An `<over-life>` "
                             L"curve for the colour takes its place."},
    {L"particles.fade", L"Share of a particle's life it fades in over, and out over at the end."},
    {L"particles.seed", L"Picks which pseudo-random particles appear. Two emitters with the same settings and seed look the "
                        L"same."},
    {L"particles.max", L"Most particles alive at once. All emitters together hold at most 20 000."},
    {L"particles.fps", L"Frames a second when `source` is a frame sequence."},
    {L"particles.sway", L"Side-to-side drift, in points, each particle at its own pace (2 to 5 seconds a swing); half as "
                        L"much up and down."},
    {L"particles.twinkle", L"How far each particle's brightness rises and falls, at its own pace."},
    {L"particles.stretch", L"Draws each particle as a streak along its motion, as long as it moves in this many seconds."},
    {L"particles.size-random", L"From and to: each particle's size is `size` times a number picked between them. "
                               L"`0.4 1.6` makes some small and a few large."},
    {L"particles.speed-random", L"From and to: each particle's speed at birth is `speed` times a number picked between them."},
    {L"particles.opacity-random", L"From and to: each particle is as opaque as a number picked between them times what it "
                                  L"would be. `0.5 1` makes some faint."},
    {L"particles.rotation-random", L"From and to, in degrees: the angle each particle starts at, picked between them. "
                                   L"`-15 15` keeps them nearly upright."},
    {L"particles.spin-random", L"From and to: each particle turns `spin` times a number picked between them, either way."},
    {L"particles.distance", L"From and to: how far away each particle is, picked between them, 0 as near as written and 1 "
                            L"four times as far. A farther one is smaller, fainter and slower by as much, and stays as much "
                            L"longer, so as many are in the air at once; with the `normal` blend the farther ones are "
                            L"drawn first. `0 0` puts them all as near as written."},
    {L"particles.focus", L"The distance that is sharp, 0 to 1, as `distance` counts it."},
    {L"particles.defocus", L"How soft particles away from `focus` are: at 1, one a whole distance from it is blurred over "
                           L"its own size. 0 leaves every particle sharp."},
    {L"particles.emit-mask", L"With `emit=\"mask\"`, the mask they are born on, laid over the box: as many are born in a "
                             L"place as it is bright there, none where it is black."},
    {L"particles.turbulence", L"How far eddies carry each particle about the way it goes, in points: up to about twice "
                              L"this each way. 0 leaves them be."},
    {L"particles.turbulence-scale", L"How large an eddy is, in points: neighbours a fraction of this apart are carried "
                                    L"alike."},
    {L"particles.turbulence-speed", L"How fast the eddies change, a second: 0 keeps them where they are, so particles "
                                    L"follow the same paths through them."},
    {L"particles.vortex", L"Degrees a second each particle turns about `vortex-center` as it ages, clockwise; less than 0 "
                          L"the other way. 0 is no whirl."},
    {L"particles.vortex-center", L"The whirl's centre, as fractions of the box across and down; it may lie outside it."},
    {L"particles.vortex-radius", L"How far from the centre, in points, the whirl turns half as fast as at it; farther "
                                 L"out, slower still."},
    {L"over-life.property", L"Which of a particle's values the curve multiplies over its life: its `size`, its `opacity` "
                            L"or its `color`. Each `<key>`'s `at` is how far through its life, 0 at its birth to 1 at its "
                            L"end, and its `value` a multiple (a colour multiplies each channel); `ease` as in `<keys>`."},
    // Effects. Distances are fractions of the node's box height unless said otherwise.
    {L"effect.mix", L"How much of the effect shows over the picture as it was before it: 1 all of it, 0 none, in between a blend of the "
                    L"two pictures, so that what an effect pushes is then seen in both places. To push less, lower the effect's own strength. "
                    L"Where the effect has a mask, only the masked part changes anyway. At 0 it is not worked out."},
    {L"effect bend.strength", L"How far the far end swings: 1 is 12 percent of the box's length from its root."},
    {L"effect bend.period", L"Seconds for one swing there and back."},
    {L"effect bend.root", L"The edge that stays still."},
    {L"effect bend.waves", L"How far the far end lags behind the root, in whole swings: 0 swings it stiffly."},
    {L"effect breathe.amount", L"How much it grows at the top of each breath (half as much across)."},
    {L"effect breathe.period", L"Seconds for one breath."},
    {L"effect breathe.pivot", L"The point it grows from, as fractions of the box."},
    {L"effect wave.amplitude", L"How far it is pushed."},
    {L"effect wave.length", L"Distance from one crest to the next."},
    {L"effect wave.period", L"Seconds for a crest to travel one length."},
    {L"effect wave.direction", L"Which way the waves travel; the picture is pushed across their direction."},
    {L"effect rings.center", L"Where the ripples start, as fractions of the box."},
    {L"effect rings.amplitude", L"How far the ripples push."},
    {L"effect rings.length", L"Distance between ripples."},
    {L"effect rings.speed", L"Ripples passing a point a second."},
    {L"effect flow.direction", L"Direction of the flow in degrees: 0 right, 90 down."},
    {L"effect flow.speed", L"How fast the streaks run, in box heights a second."},
    {L"effect flow.amount", L"How far the streaks disturb the picture."},
    {L"effect water.horizon", L"How far down the box the horizon is at its left side and at its right side, as fractions of its height. "
                              L"Nothing above that line is moved. It may be above the box, for water seen from higher up."},
    {L"effect water.strength", L"How much the surface ripples: 0.1 is calm water or a wet street, 0.9 rough."},
    {L"effect water.size", L"The size of the ripples, 1 being the usual one. They are in perspective: the nearer to the horizon the smaller."},
    {L"effect water.speed", L"How fast they move, 1 being the usual pace. 0 stands still."},
    {L"effect water.direction", L"Where they move to, in degrees: 0 right, 90 towards the viewer."},
    {L"effect water.glints", L"How strongly light glints on the ripples where the picture is bright (0 to 1)."},
    {L"effect pan.speed-x", L"Box heights a second the picture scrolls across; it wraps around within its box."},
    {L"effect pan.speed-y", L"Box heights a second the picture scrolls down."},
    {L"effect jitter.amount", L"How far it jumps."},
    {L"effect jitter.rate", L"Jumps a second."},
    {L"effect glow.strength", L"How bright the glow is."},
    {L"effect glow.radius", L"How far the glow spreads."},
    {L"effect glow.threshold", L"Only parts brighter than this glow (0 to 1)."},
    {L"effect glow.color", L"The glow's colour, multiplied with the colours that glow."},
    {L"effect rays.center", L"Where the light comes from, as fractions of the box."},
    {L"effect rays.strength", L"How bright the rays are."},
    {L"effect rays.length", L"How far the rays reach, as a share of the way to the centre."},
    {L"effect rays.color", L"The rays' colour."},
    {L"effect sheen.angle", L"The direction the band of light crosses, in degrees."},
    {L"effect sheen.width", L"The band's width."},
    {L"effect sheen.period", L"Seconds between sweeps; each sweep takes the first third."},
    {L"effect sheen.strength", L"How bright the band is."},
    {L"effect sheen.color", L"The band's colour."},
    {L"effect flicker.amount", L"How dark it can get (0 to 1)."},
    {L"effect flicker.rate", L"How fast it flickers."},
    {L"effect grade.brightness", L"Added to every colour."},
    {L"effect grade.contrast", L"Spreads colours away from middle grey (above 1) or towards it."},
    {L"effect grade.saturation", L"0 is grey; above 1 is more colourful."},
    {L"effect grade.temperature", L"Warmer (towards orange) above 0, cooler (towards blue) below."},
    {L"effect tint.color", L"The colour whose shades the picture takes."},
    {L"effect tint.amount", L"How fully it is tinted."},
    {L"effect blur.radius", L"How far it is blurred."},
    {L"effect haze.amount", L"How far the shimmer pushes the picture."},
    {L"effect haze.scale", L"The size of the shimmer's ripples."},
    {L"effect haze.speed", L"How fast the shimmer rises, in box heights a second."},
    {L"effect split.amount", L"How far red and blue are pulled apart."},
    {L"effect split.angle", L"The direction they are pulled, in degrees."},
    {L"effect grain.amount", L"How strong the grain is."},
    {L"effect grain.size", L"The size of a grain, in screen pixels."},
};

// What each built-in effect does.
const std::map<std::wstring, std::wstring> kEffects = {
    {L"bend", L"Sways back and forth, more the farther from its root: hair, a hem, grass. Paint the mask over what moves "
              L"and where it moves to."},
    {L"breathe", L"Grows a little about a point and back: breathing. Use a mask over the chest."},
    {L"wave", L"A sine wave travelling across or down it: a flag."},
    {L"rings", L"Ripples spreading in circles from a point."},
    {L"flow", L"Streaks of disturbance running along a direction: a waterfall, drifting cloud."},
    {L"water", L"The surface of water below a horizon: ripples in perspective that break what is mirrored in it into rows, "
               L"with glints where it is bright. Mask out the shore and whoever stands in it."},
    {L"pan", L"Scrolls the picture within its box, wrapping around: a sky that drifts. The picture should tile."},
    {L"jitter", L"Jumps to a nearby place several times a second: a shake."},
    {L"glow", L"The bright parts, blurred and added as light. With a mask, only the masked bright parts glow; the light "
              L"spreads past the mask."},
    {L"rays", L"The bright parts streaked away from a centre and added as light: light shafts."},
    {L"sheen", L"A band of light sweeping across the opaque parts."},
    {L"flicker", L"Dims and recovers unevenly: a candle, a faulty lamp."},
    {L"grade", L"Brightness, contrast, saturation and warmth."},
    {L"tint", L"Turns the picture into shades of one colour."},
    {L"blur", L"Blurs it. With a mask, only the masked part."},
    {L"haze", L"A rising shimmer: heat haze."},
    {L"split", L"Pulls red and blue apart: chromatic aberration."},
    {L"grain", L"Film grain, fresh 24 times a second."},
};

// What each data name is.
const std::map<std::wstring, std::wstring> kData = {
    {L"time", L"Seconds since the scene started."},
    {L"clock.day", L"How far through the local day it is: 0 at midnight, 0.5 at noon."},
    {L"wake", L"0 at rest; rises to 1 while the lock screen fades away after the user wakes it."},
    {L"battery.level", L"The battery's charge, 0 to 1. On a PC without a battery it has no value."},
    {L"media.progress", L"How far through the playing track, 0 to 1."},
    {L"date.month", L"The month, 1 to 12."},
    {L"audio.level", L"How loud what the PC plays is, 0 to 1. A `<drive>` smooths it by its `smoothing`; a `when` and a shader read it as it is heard."},
    {L"audio.bass", L"The same for the low notes."},
    {L"audio.mid", L"The same for the middle."},
    {L"audio.treble", L"The same for the high notes."},
    {L"clock.period", L"The part of the day by the clock: `dawn` 5 to 7, `day` 7 to 17, `dusk` 17 to 19, `night` otherwise."},
    {L"date.season", L"The season by the month, as north of the equator: `spring` March to May, and so on."},
    {L"battery.state", L"What the battery is doing."},
    {L"power.source", L"What the PC runs on."},
    {L"media.state", L"Whether something is playing."},
};

void Print(const std::wstring &s) { std::fwprintf(stdout, L"%s\n", s.c_str()); }

bool ReadFile(const fs::path &path, size_t limit, std::vector<uint8_t> *out) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size > limit) return false;
    std::ifstream in(path, std::ios::binary);
    out->resize((size_t)size);
    return (bool)in.read((char *)out->data(), (std::streamsize)size) || size == 0;
}

// A picture's size from its PNG or JPEG header, without decoding it.
bool PictureSize(const std::vector<uint8_t> &b, uint32_t *w, uint32_t *h) {
    if (b.size() >= 24 && !memcmp(b.data(), "\x89PNG\r\n\x1a\n", 8) && !memcmp(b.data() + 12, "IHDR", 4)) {
        *w = (uint32_t)b[16] << 24 | (uint32_t)b[17] << 16 | (uint32_t)b[18] << 8 | b[19];
        *h = (uint32_t)b[20] << 24 | (uint32_t)b[21] << 16 | (uint32_t)b[22] << 8 | b[23];
        return *w && *h;
    }
    if (b.size() < 4 || b[0] != 0xFF || b[1] != 0xD8) return false;
    for (size_t i = 2; i + 9 < b.size();) {
        if (b[i] != 0xFF) { ++i; continue; }
        const uint8_t marker = b[i + 1];
        if (marker == 0xFF) { ++i; continue; }
        if (marker == 0xD8 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) { i += 2; continue; }
        const size_t length = (size_t)b[i + 2] << 8 | b[i + 3];
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            *h = (uint32_t)b[i + 5] << 8 | b[i + 6];
            *w = (uint32_t)b[i + 7] << 8 | b[i + 8];
            return *w && *h;
        }
        i += 2 + length;
    }
    return false;
}

// Video memory a w x h picture takes in the library: BC7 (a byte a pixel), BC4 for a mask (half a
// byte), four bytes a pixel kept exact; sides padded to whole 4 x 4 blocks; mipmaps add a third.
uint64_t TextureBytes(uint32_t w, uint32_t h, sg::AssetKind kind, bool exact) {
    // The importer scales pictures down to fit 8192 on their longer side.
    const double fit = std::min(1.0, 8192.0 / std::max(w, h));
    const uint64_t pw = ((uint64_t)std::max(1.0, w * fit) + 3) / 4 * 4, ph = ((uint64_t)std::max(1.0, h * fit) + 3) / 4 * 4;
    const double perPixel = exact ? 4 : kind == sg::AssetKind::Mask ? .5 : 1;
    return (uint64_t)(pw * ph * perPixel * 4 / 3);
}

// A scene's files by their names in the package.
struct Contents {
    std::map<std::wstring, std::vector<uint8_t>> files;
};

bool FromFolder(const fs::path &dir, Contents *c, std::vector<std::wstring> *problems) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        std::wstring name = fs::relative(it->path(), dir, ec).generic_wstring();
        std::vector<uint8_t> bytes;
        if (!ReadFile(it->path(), sg::kMaxTextureBytes, &bytes)) { problems->push_back(name + L": cannot be read, or too large"); continue; }
        c->files[name] = std::move(bytes);
    }
    if (ec) problems->push_back(L"cannot list " + dir.wstring());
    return problems->empty();
}

bool FromArchive(const fs::path &file, Contents *c, std::vector<std::wstring> *problems) {
    package::Reader reader;
    std::wstring why;
    if (!reader.Open(file.wstring(), &why)) {
        problems->push_back(why);
        if (reader.Compressed()) problems->push_back(L"an .alscene must be a zip of stored (uncompressed) entries");
        return false;
    }
    for (const package::Entry &e : reader.Entries()) {
        std::vector<uint8_t> bytes;
        if (!reader.Read(e, sg::kMaxTextureBytes, &bytes, &why)) { problems->push_back(FromUtf8(e.name) + L": " + why); continue; }
        c->files[FromUtf8(e.name)] = std::move(bytes);
    }
    return problems->empty();
}

struct Tally {
    int layers = 0, fills = 0, emitters = 0, groups = 0, effects = 0, shaderEffects = 0, motions = 0, bones = 0, shapes = 0, keys = 0;
    double particles = 0;
    void Keys(const std::vector<sg::Motion> &list) {
        for (const auto &m : list) keys += (int)m.keys.size();
    }
};
void Count(const sg::Node &n, Tally *t) {
    switch (n.kind) {
    case sg::NodeKind::Layer: ++t->layers; break;
    case sg::NodeKind::Fill: ++t->fills; break;
    case sg::NodeKind::Group: ++t->groups; break;
    case sg::NodeKind::Particles: {
        ++t->emitters;
        double most = 2000;
        if (const auto *m = n.Find(L"max")) most = _wtof(m->c_str());
        else if (const auto *preset = n.Find(L"preset"))
            for (const auto &[p, name, value] : sg::PresetValues())
                if (p == *preset && name == L"max") most = _wtof(value.c_str());
        t->particles += most;
        break;
    }
    }
    for (const auto &e : n.effects) (e.source.empty() ? t->effects : t->shaderEffects) += 1;
    t->motions += (int)n.motions.size();
    t->Keys(n.motions);
    t->Keys(n.lives);
    t->bones += (int)n.bones.size();
    for (const auto &b : n.bones) {
        t->motions += (int)b.motions.size() + b.sways;
        t->Keys(b.motions);
    }
    t->shapes += (int)n.shapes.size();
    for (const auto &sh : n.shapes) {
        t->motions += (int)sh.motions.size();
        t->Keys(sh.motions);
    }
    for (const auto &c : n.children) Count(c, t);
}

std::wstring Megabytes(uint64_t bytes) { return Format(L"%.1f MB", bytes / 1048576.0); }

// Decodes a sound as the importer does, from a copy in the temporary folder: its length in seconds,
// or a problem.
bool SoundLength(const std::wstring &name, const std::vector<uint8_t> &bytes, double *seconds, std::wstring *problem) {
    wchar_t dir[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, dir);
    const std::wstring ext = name.substr(name.find_last_of(L'.'));
    const fs::path copy = fs::path(std::wstring(dir, n)) / (L"scene_check-" + std::to_wstring(GetCurrentProcessId()) + ext);
    {
        std::ofstream out(copy, std::ios::binary | std::ios::trunc);
        out.write((const char *)bytes.data(), (std::streamsize)bytes.size());
        if (!out) { *problem = name + L" could not be copied to be decoded"; return false; }
    }
    std::vector<uint8_t> pcm;
    const transcode::SoundResult r = transcode::DecodeSound(copy.wstring(), sg::kMaxSoundSeconds, &pcm);
    std::error_code ec;
    fs::remove(copy, ec);
    if (r == transcode::SoundResult::TooLong) *problem = name + Format(L" is longer than %g seconds", sg::kMaxSoundSeconds);
    else if (r != transcode::SoundResult::Ok) *problem = name + L" holds no sound Windows can decode";
    *seconds = pcm.size() / (48000.0 * 4);
    return r == transcode::SoundResult::Ok;
}

// Checks one scene; `problems` refuse it, `warnings` do not.
void CheckScene(const Contents &c, std::vector<std::wstring> *problems, std::vector<std::wstring> *warnings, std::vector<std::wstring> *summary) {
    const auto xmlFile = c.files.find(L"scene.xml");
    if (xmlFile == c.files.end()) { problems->push_back(L"scene.xml is missing"); return; }
    if (xmlFile->second.size() > sg::kMaxTextBytes) { problems->push_back(Format(L"scene.xml is larger than %zu KB", sg::kMaxTextBytes >> 10)); return; }
    sg::Document d;
    std::wstring why;
    if (!sg::Parse(std::string_view((const char *)xmlFile->second.data(), xmlFile->second.size()), sg::Mode::Package, &d, &why)) {
        problems->push_back(L"scene.xml: " + why);
        return;
    }
    std::set<std::wstring> named{L"scene.xml"};
    uint64_t textures = 0;
    std::vector<std::pair<uint64_t, std::wstring>> largest;
    std::vector<std::wstring> smaller;
    int shaders = 0, lotties = 0;
    std::vector<std::wstring> sounds;
    // How large each picture can appear on a 4K screen, as the importer reckons it to keep no more
    // detail than that. Transparent margins it also cuts away are not counted here.
    std::map<std::wstring, sg::Size> sizes;
    for (const auto &[name, bytes] : c.files) {
        uint32_t w = 0, h = 0;
        texture::Info info;
        if (name.size() > 4 && name.substr(name.size() - 4) == L".tex" && texture::Read(bytes.data(), bytes.size(), &info, nullptr, nullptr))
            sizes[name] = {(double)info.PictureWidth(), (double)info.PictureHeight()};
        else if (PictureSize(bytes, &w, &h)) sizes[name] = {(double)w, (double)h};
    }
    const auto most = sg::MostScreenPixels(d, [&](const std::wstring &f) {
        const auto it = sizes.find(f);
        return it == sizes.end() ? sg::Size{} : it->second;
    }, {{3840, 2160}});
    for (const sg::Asset &a : d.assets) {
        const std::wstring line = Format(L"line %d: ", a.line);
        for (const std::wstring &f : a.files) {
            named.insert(f);
            const auto it = c.files.find(f);
            if (it == c.files.end()) { problems->push_back(line + f + L" is missing"); continue; }
            const auto &bytes = it->second;
            switch (a.kind) {
            case sg::AssetKind::Image: case sg::AssetKind::Mask: case sg::AssetKind::Frames: {
                uint64_t size = 0;
                uint32_t w = 0, h = 0;
                texture::Info info;
                if (f.size() > 4 && f.substr(f.size() - 4) == L".tex") {
                    if (!texture::Read(bytes.data(), bytes.size(), &info, nullptr, &why)) { problems->push_back(line + f + L": " + why); continue; }
                    size = bytes.size() - texture::HeaderBytes(info);
                    w = info.PictureWidth(); h = info.PictureHeight();
                } else if (!PictureSize(bytes, &w, &h)) {
                    problems->push_back(line + f + L" is not a PNG or JPEG picture");
                    continue;
                } else {
                    // A picture marked exact keeps every pixel; a mask lies over its whole box.
                    const auto reach = most.find(f);
                    const double share = a.exact || a.kind == sg::AssetKind::Mask || reach == most.end() ? 1 : sg::KeptShare(reach->second);
                    const uint32_t kw = std::max(1u, (uint32_t)std::ceil(w * share)), kh = std::max(1u, (uint32_t)std::ceil(h * share));
                    if (share < 1 && kw < std::min(w, 8192u)) {
                        smaller.push_back(f + Format(L" %u x %u to %u x %u", w, h, kw, kh));
                        w = kw; h = kh;
                    } else if (w > 2u * d.width && h > 2u * d.height)
                        warnings->push_back(line + f + Format(L" is %u x %u, more than twice the stage both ways%s: unless it is scaled "
                                                              L"up, a smaller picture looks the same and takes less memory", w, h,
                                                              a.exact ? L", and marked exact it keeps every pixel" :
                                                              a.kind == sg::AssetKind::Mask ? L", and a mask is kept whole" :
                                                              L", and the importer cannot tell how large it appears"));
                    size = TextureBytes(w, h, a.kind, a.exact);
                }
                textures += size;
                largest.push_back({size, f + Format(L" (%u x %u)", w, h)});
                break;
            }
            case sg::AssetKind::LayerShader: case sg::AssetKind::EffectShader: {
                ++shaders;
                std::vector<uint8_t> bytecode;
                if (bytes.size() > sg::kMaxShaderBytes) problems->push_back(line + f + L" is larger than 64 KB");
                else if (!scene::CompileShader(std::string_view((const char *)bytes.data(), bytes.size()), &bytecode, &why))
                    problems->push_back(line + f + L": " + why);
                break;
            }
            case sg::AssetKind::Lottie:
                ++lotties;
                if (bytes.size() > sg::kMaxLottieBytes) problems->push_back(line + f + L" is larger than 16 MB");
                break;
            case sg::AssetKind::Video: case sg::AssetKind::Rig: break;
            case sg::AssetKind::Sound: {
                double seconds = 0;
                if (bytes.size() > sg::kMaxSoundBytes) problems->push_back(line + f + L" is larger than 32 MB");
                else if (!SoundLength(f, bytes, &seconds, &why)) problems->push_back(line + why);
                else sounds.push_back(Format(L"%s (%.1f s)", a.id.c_str(), seconds));
                break;
            }
            }
        }
    }
    // The rigs, and whether they have the bones the layers name. One that is missing is said already.
    sg::Rigs rigs;
    const bool allThere = std::all_of(d.assets.begin(), d.assets.end(), [&](const sg::Asset &a) { return a.kind != sg::AssetKind::Rig || c.files.count(a.files.front()); });
    if (allThere && !sg::ReadRigs(d, [&](const std::wstring &file, std::vector<uint8_t> *bytes) { *bytes = c.files.at(file); return true; }, &rigs, &why))
        problems->push_back(why);
    for (const auto &[name, bytes] : c.files)
        if (!named.count(name) && name != L"still.bmp" && name != L"poster.bmp") warnings->push_back(name + L" is not used by scene.xml and is left out when imported");
    if (textures > sg::kMaxTextureBytes)
        problems->push_back(L"the pictures take " + Megabytes(textures) + L" of video memory once compressed; a scene may take at most 512 MB");
    else if (textures > 300ull * 1024 * 1024)
        warnings->push_back(L"the pictures take " + Megabytes(textures) + L" of video memory once compressed: over 300 MB, a PC with "
                            L"little video memory shows them less sharp");
    // Nodes that fill the stage at the top level move with a camera unless they say depth="0".
    if (!d.camera.empty())
        for (const sg::Node &n : d.nodes)
            if (n.kind == sg::NodeKind::Fill && !n.Find(L"depth") && !n.Find(L"width") && !n.Find(L"height") && !n.Find(L"space"))
                warnings->push_back(Format(L"line %d: this fill covers the stage and moves with the camera, so an edge of the screen shows "
                                           L"past it; an overlay should say depth=\"0\"", n.line));
    // Particles are drawn once for each frame of each picture they wear, over all the candidates each time.
    const std::function<void(const sg::Node &)> draws = [&](const sg::Node &n) {
        for (const sg::Node &c : n.children) draws(c);
        const auto *source = n.Find(L"source");
        if (n.kind != sg::NodeKind::Particles || !source || (*source)[0] == L'$') return;
        size_t frames = 0;
        std::wstring word;
        for (const wchar_t ch : *source + L" ") {
            if (ch != L' ') { word += ch; continue; }
            if (const sg::Asset *a = word.empty() ? nullptr : d.FindAsset(word)) frames += a->files.size();
            word.clear();
        }
        if (frames > 16)
            warnings->push_back(Format(L"line %d: these particles are drawn %zu times a frame, once for each frame of each picture they "
                                       L"wear; fewer frames draw faster", n.line, frames));
    };
    for (const sg::Node &n : d.nodes) draws(n);
    Tally t;
    for (const sg::Node &n : d.nodes) Count(n, &t);
    t.Keys(d.camera);
    summary->push_back(Format(L"\"%s\": stage %d x %d, still picture at %g s, main timeline %g s", d.name.c_str(), d.width, d.height, d.still,
                              d.length));
    std::wstring holds;
    const auto count = [&](int n, const wchar_t *one, const wchar_t *many) {
        if (n) holds += (holds.empty() ? L"" : L", ") + Format(L"%d %s", n, n == 1 ? one : many);
    };
    count(t.layers, L"layer", L"layers");
    count(t.fills, L"fill", L"fills");
    count(t.groups, L"group", L"groups");
    count(t.emitters, L"particle emitter", L"particle emitters");
    if (t.emitters) holds += Format(L" (up to %.0f particles)", t.particles);
    count(t.effects, L"effect", L"effects");
    count(t.shaderEffects, L"effect shader", L"effect shaders");
    count(t.bones, L"moving bone", L"moving bones");
    count(t.shapes, L"shape", L"shapes");
    count(t.motions, L"motion", L"motions");
    count(t.keys, L"key", L"keys");
    count((int)d.clips.size(), L"clip", L"clips");
    count((int)d.settings.size(), L"setting", L"settings");
    if (!d.camera.empty()) holds += L", a moving camera";
    summary->push_back(holds);
    std::sort(largest.rbegin(), largest.rend());
    std::wstring big;
    for (size_t i = 0; i < largest.size() && i < 3; ++i) big += (i ? L", " : L"; largest: ") + largest[i].second + L" " + Megabytes(largest[i].first);
    if (!smaller.empty()) {
        std::wstring list;
        for (const auto &s : smaller) list += (list.empty() ? L": " : L", ") + s;
        summary->push_back(Format(smaller.size() == 1 ? L"%zu picture has more detail than a 4K screen shows of it and is made smaller when imported"
                                                      : L"%zu pictures have more detail than a 4K screen shows of them and are made smaller when imported",
                                  smaller.size()) + list);
    }
    if (!largest.empty())
        summary->push_back(Format(largest.size() == 1 ? L"%zu picture file takes %s of video memory once compressed"
                                                      : L"%zu picture files take %s of video memory once compressed",
                                  largest.size(), Megabytes(textures).c_str()) + big);
    for (const auto &[id, r] : rigs)
        summary->push_back(Format(L"rig %s: %zu bones, %zu vertices", id.c_str(), r->bones.size(), r->mesh.vertices.size()) +
                           (r->shapes.empty() ? L"" : Format(L", %zu shape%s", r->shapes.size(), r->shapes.size() == 1 ? L"" : L"s")));
    if (shaders) summary->push_back(Format(shaders == 1 ? L"%d shader compiled to the contract" : L"%d shaders compiled to the contract", shaders));
    if (lotties) summary->push_back(Format(lotties == 1 ? L"%d Lottie animation, checked when imported" : L"%d Lottie animations, checked when imported", lotties));
    if (!sounds.empty()) {
        std::wstring list;
        for (const auto &s : sounds) list += (list.empty() ? L"" : L", ") + s;
        summary->push_back(Format(sounds.size() == 1 ? L"%zu sound: %s" : L"%zu sounds: %s", sounds.size(), list.c_str()));
    }
    if (d.greeting.declared)
        summary->push_back(Format(L"a greeting of %zu sound(s) at volume %g suggested for the theme; the user can change it",
                                  d.greeting.sounds.size(), d.greeting.volume));
    // Sounds the greeting leaves out stay offered: the user can still add them to it on the theme page.
    for (const sg::Asset &a : d.assets)
        if (a.kind == sg::AssetKind::Sound &&
            std::find(d.greeting.sounds.begin(), d.greeting.sounds.end(), a.id) == d.greeting.sounds.end())
            warnings->push_back(Format(L"line %d: the greeting does not play the sound %s by default; the user can add it",
                                       a.line, a.id.c_str()));
}

int Check(const std::vector<fs::path> &paths);

int Pack(const fs::path &dir, const fs::path &out) {
    if (Check({dir})) return 1;
    std::vector<package::Item> items;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file()) items.push_back({ToUtf8(fs::relative(it->path(), dir, ec).generic_wstring()), it->path().wstring(), {}});
    std::wstring why;
    if (ec || !package::Write(items, fs::absolute(out).wstring(), &why)) {
        Print(L"cannot write " + out.wstring() + L": " + why);
        return 1;
    }
    Print(L"wrote " + out.wstring());
    return 0;
}

int Check(const std::vector<fs::path> &paths) {
    int failed = 0;
    for (const fs::path &p : paths) {
        Contents c;
        std::vector<std::wstring> problems, warnings, summary;
        std::error_code ec;
        if (fs::is_directory(p, ec)) FromFolder(p, &c, &problems);
        else if (p.extension() == L".alscene") FromArchive(p, &c, &problems);
        else if (p.filename() == L"scene.xml") FromFolder(p.parent_path(), &c, &problems);
        else problems.push_back(L"expected a scene folder, its scene.xml, or an .alscene");
        if (problems.empty()) CheckScene(c, &problems, &warnings, &summary);
        Print(p.wstring() + (problems.empty() ? L": accepted" : L": refused"));
        for (const auto &s : summary) Print(L"  " + s);
        for (const auto &w : warnings) Print(L"  warning: " + w);
        for (const auto &e : problems) Print(L"  error: " + e);
        failed += !problems.empty();
    }
    return failed ? 1 : 0;
}

std::wstring Codes(const std::vector<std::wstring> &words) {
    std::wstring s;
    for (const auto &w : words) s += (s.empty() ? L"`" : L" `") + w + L"`";
    return s;
}

// The reference, or false with `missing` naming what has no description.
bool Reference(std::wstring *out, std::vector<std::wstring> *missing) {
    std::wstring s;
    s += L"<!-- Generated by tools/scene_check from the scene reader. Do not edit: after changing\n"
         L"     common/src/scenegraph.cpp, build and run\n"
         L"     scene_check --write-reference skills/animelogon-scenes/reference/attributes.md -->\n\n";
    s += L"# Scene attributes\n\n";
    s += L"Every attribute of the nodes, particles and built-in effects of a scene, with the values AnimeLogon accepts. "
         L"The scene file's other elements are in [scene-format.md](scene-format.md). Any value may instead be `$id`, the "
         L"value of one of the scene's settings.\n\n";
    s += L"- **Default**: the value when the attribute is not written.\n";
    s += L"- **Moves**: whether a motion (`<keys>`, `<wave>`, `<wander>`, `<drive>`) can move it. An effect's attribute is "
         L"moved as `<effect id>.<attribute>`, so the effect needs an `id`; a sway's, by a motion in its bone, as "
         L"`sway.<attribute>`.\n";
    s += L"- Distances in effects are fractions of the node's box height unless said otherwise.\n";
    std::wstring element;
    for (const sg::AttributeInfo &a : sg::AttributeTable()) {
        if (a.element != element) {
            element = a.element;
            if (element == L"effect") {
                s += L"\n## Effects\n\nEvery effect takes these, an author's shader (`source`) too.\n\n";
            } else if (element.rfind(L"effect ", 0) == 0) {
                const std::wstring type = element.substr(7);
                if (type == sg::EffectTypes().front()) s += L"\n## Built-in effects\n\nWritten as `<effect type=\"...\">` inside a node.\n";
                s += L"\n### `" + type + L"`\n\n";
                const auto about = kEffects.find(type);
                if (about == kEffects.end()) missing->push_back(L"effect " + type);
                else s += about->second + L"\n\n";
            } else if (element == L"scene" || element == L"clip" || element == L"keys" || element == L"key") {
                if (element == L"scene")
                    s += L"\n## The timeline\n\nThe main timeline's length, clips and keys; how they fit together is in "
                         L"[scene-format.md](scene-format.md).\n";
                s += L"\n### `<" + element + L">`\n\n";
            } else {
                s += element == L"node" ? L"\n## Every node\n\n`<layer>`, `<fill>`, `<particles>` and `<group>` all take these.\n\n"
                                        : L"\n## `<" + element + L">`\n\n";
            }
            s += L"| Attribute | Value | Default | Moves | Description |\n";
            s += L"|---|---|---|---|---|\n";
        }
        const auto about = kAbout.find(a.element + L"." + a.name);
        if (about == kAbout.end()) missing->push_back(L"attribute " + a.element + L"." + a.name);
        s += L"| `" + a.name + L"` | " + a.values + L" | " + (a.fallback.empty() ? L"—" : L"`" + a.fallback + L"`") + L" | " +
             (a.animated ? L"yes" : L"no") + L" | " + (about == kAbout.end() ? L"" : about->second) + L" |\n";
    }

    s += L"\n## Particle presets\n\nWhat each `preset` writes for the attributes the element leaves out.\n\n";
    s += L"| Preset | Values |\n|---|---|\n";
    std::map<std::wstring, std::wstring> presets;
    std::vector<std::wstring> order;
    for (const auto &[preset, name, value] : sg::PresetValues()) {
        if (!presets.count(preset)) order.push_back(preset);
        presets[preset] += (presets[preset].empty() ? L"" : L" ") + name + L"=\"" + value + L"\"";
    }
    for (const auto &p : order) s += L"| `" + p + L"` | `" + presets[p] + L"` |\n";

    s += L"\n## Data\n\nNames a `when` condition and a `<drive by>` can read. Numbers drive a property; states are compared "
         L"with `=` or `!=`.\n\n";
    s += L"| Name | Values | Description |\n|---|---|---|\n";
    for (const sg::DataInfo &v : sg::DataNames()) {
        const auto about = kData.find(v.name);
        if (about == kData.end()) missing->push_back(L"data " + v.name);
        s += L"| `" + v.name + L"` | " + (v.words.empty() ? std::wstring(L"number") : Codes(v.words)) + L" | " +
             (about == kData.end() ? L"" : about->second) + L" |\n";
    }

    s += L"\n## Limits\n\n| What | At most |\n|---|---|\n";
    s += Format(L"| `scene.xml` | %zu KB, UTF-8 |\n", sg::kMaxTextBytes >> 10);
    s += Format(L"| Nodes, groups included | %zu |\n", sg::kMaxNodes);
    s += Format(L"| Group nesting | %zu levels |\n", sg::kMaxNesting);
    s += Format(L"| Effects on one node | %zu |\n", sg::kMaxEffectsPerNode);
    s += Format(L"| Effects in the scene | %zu |\n", sg::kMaxEffects);
    s += Format(L"| Particle emitters | %zu |\n", sg::kMaxEmitters);
    s += Format(L"| Particles, all emitters' `max` together | %zu |\n", sg::kMaxParticles);
    s += Format(L"| Pictures one emitter wears | %zu |\n", sg::kMaxParticleSources);
    s += Format(L"| Keys in one `<over-life>` | %zu |\n", sg::kMaxLifeKeys);
    s += Format(L"| Pictures and masks (a frame sequence counts once) | %zu |\n", sg::kMaxImages);
    s += Format(L"| Frames in one sequence | %zu |\n", sg::kMaxFrames);
    s += Format(L"| Videos | %zu |\n", sg::kMaxVideos);
    s += Format(L"| Lottie animations | %zu, %zu MB each |\n", sg::kMaxLotties, sg::kMaxLottieBytes >> 20);
    s += Format(L"| Shaders | %zu, %zu KB of source each |\n", sg::kMaxShaders, sg::kMaxShaderBytes >> 10);
    s += Format(L"| Sounds | %zu, %g seconds and %zu MB each |\n", sg::kMaxSounds, sg::kMaxSoundSeconds, sg::kMaxSoundBytes >> 20);
    s += Format(L"| Rigs | %zu, %zu bones, %zu vertices and %zu shapes each, %zu vertices together |\n", sg::kMaxRigs, rig::kMaxBones,
                rig::kMaxVertices, rig::kMaxShapes, sg::kMaxRigVertices);
    s += Format(L"| Settings | %zu |\n", sg::kMaxSettings);
    s += Format(L"| Motions on one node, on one bone, on one shape, or on the camera | %zu |\n", sg::kMaxMotionsPerNode);
    s += Format(L"| Keys in one `<keys>` | %zu |\n", sg::kMaxKeys);
    s += Format(L"| Keys in the scene, `<over-life>` keys among them | %zu |\n", sg::kMaxAllKeys);
    s += Format(L"| Clips | %zu |\n", sg::kMaxClips);
    s += Format(L"| Video memory of all pictures once compressed | %zu MB (300 MB or less is best) |\n", sg::kMaxTextureBytes >> 20);
    s += L"| A picture's longer side | 8192 pixels; larger ones are scaled down when imported |\n";
    *out = std::move(s);
    return missing->empty();
}

int WriteReference(const fs::path &file) {
    std::wstring text;
    std::vector<std::wstring> missing;
    if (!Reference(&text, &missing)) {
        for (const auto &m : missing) Print(L"no description for " + m + L" in tools/scene_check.cpp");
        return 1;
    }
    std::wstring crlf;
    for (wchar_t c : text) crlf += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
    const std::string bytes = ToUtf8(crlf);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), (std::streamsize)bytes.size());
    if (!out) { Print(L"cannot write " + file.wstring()); return 1; }
    Print(L"wrote " + file.wstring());
    return 0;
}

int CheckReference(const fs::path &file) {
    std::wstring text;
    std::vector<std::wstring> missing;
    const bool described = Reference(&text, &missing);
    for (const auto &m : missing) Print(L"no description for " + m + L" in tools/scene_check.cpp");
    std::vector<uint8_t> bytes;
    if (!ReadFile(file, 1 << 20, &bytes)) { Print(L"cannot read " + file.wstring()); return 1; }
    std::wstring found;
    for (wchar_t c : FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())))
        if (c != L'\r') found += c;
    if (!described) return 1;
    if (found != text) {
        Print(file.wstring() + L" is out of date: run scene_check --write-reference " + file.wstring());
        return 1;
    }
    Print(file.wstring() + L" is up to date");
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    // Media Foundation, which decodes sounds, wants COM.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (argc == 3 && std::wstring(argv[1]) == L"--write-reference") return WriteReference(argv[2]);
    if (argc == 3 && std::wstring(argv[1]) == L"--check-reference") return CheckReference(argv[2]);
    if (argc == 4 && std::wstring(argv[1]) == L"--pack") return Pack(argv[2], argv[3]);
    if (argc < 2 || argv[1][0] == L'-') {
        std::fwprintf(stderr, L"usage: scene_check <scene folder|scene.xml|.alscene>...\n"
                              L"       scene_check --pack <folder> <out.alscene>\n"
                              L"       scene_check --write-reference <file> | --check-reference <file>\n");
        return 2;
    }
    std::vector<fs::path> paths(argv + 1, argv + argc);
    return Check(paths);
}
