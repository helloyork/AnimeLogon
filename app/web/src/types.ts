// What the native side (app/src/host.cpp, library.cpp) sends the page, as it writes it.

export interface Monitor {
  key: string;
  name: string;   // the name Windows has for it (its model), else Display n with Windows' number for it
  model: string;
  place: 'main' | 'left' | 'right' | 'above' | 'below';  // where it is beside the main display
  left: number;
  top: number;
  width: number;
  height: number;
  primary: boolean;
}

export interface Environment {
  on: boolean;         // AnimeLogon is turned on (service and Windows' lock screen off)
  installed: boolean;
  // Installed without being switched on: the page is its setup wizard until it is (setup/SetupPage.tsx).
  setupPending: boolean;
  // Other programs that draw the logon screen; switching AnimeLogon on switches them off.
  others: { name: string; on: boolean }[];
  version: string;     // this program's version, as its version resource gives it
  // Whether a newer version is out (app/src/updates.h): `off` when the person turned the check off;
  // with `newer`, `link` says a place sent its setup program just now, `host` which one.
  update: { state: 'off' | 'checking' | 'current' | 'newer' | 'failed'; version: string; host: string; link: boolean };
  // The title bar's notice, while it is to show (updates.h ShowsNotice): its label by language, and how many
  // days closing it keeps it away (0: it cannot be closed).
  notice?: { text: Record<string, string>; closeDays: number; primary: boolean };
  scenes: boolean;     // this build takes scene wallpapers, so their import and the settings only they use are shown
  web: boolean;        // this build takes web wallpapers: from Wallpaper Engine and from a folder
  battery: boolean;    // the machine has a battery
  power: 'mains' | 'battery' | 'saver';  // the frame rate row in force now: energy saver's wins over the battery's
  user: string;        // the name Windows' sign-in screen greets this person by
  accountPicture: boolean;  // they have an account picture, served as `account`
  // Where the themes, wallpapers and components are (common/include/animelogon/library.h); `away` when
  // that is a drive of its own that cannot be used just now, so the lock screen shows the default.
  library: { dir: string; away: boolean };
  wallpaperEngine: boolean; // Wallpaper Engine keeps wallpapers on this computer (app/src/workshop.h)
  steam: boolean;           // the Steam edition, with the Steam Workshop (app/src/host_steam.cpp)
  examples: Example[];      // the examples installed, which the Editor's home page offers; none where there are none
  // The file types each kind of import takes, as extensions without the dot: the ones the file
  // dialog for that kind lists (app/src/importable.h). `component` is the component import's.
  importable: Record<'video' | 'picture' | 'scene' | 'package', string[]> & { component?: string[] };
  lang: string;        // the language the page is shown in: zh-Hans, zh-Hant, en or ja (i18n.ts)
  // The language the list shows as chosen: the person's own, else the one the installer recorded for
  // the machine (the one in use), or empty when it follows Windows.
  langChoice: string;
  monitors: Monitor[];
  fonts: { name: string; stored: string }[];
  devices: { id: string; name: string }[];
  // The graphics cards `render_gpu` may name, and the one automatic gives this person now: its name,
  // and what Windows' graphics settings ask for AnimeLogon (`none` when they leave it to Windows, and
  // the main display's card is taken).
  gpus: { id: string; name: string }[];
  gpuAuto: string;
  gpuWindows: 'none' | 'power_saving' | 'high_performance';
  // The Feed page: locked by an administrator (feed/FeedPage.tsx), and whether this window may open
  // it without asking (an administrator approved it here, it runs elevated, or it is a sandbox's).
  feedLocked: boolean;
  elevated: boolean;
}

// What a file brought in as a new theme can be; the `import` message names one.
export type ImportKind = 'media' | 'scene' | 'package';

export type MonitorMode = 'duplicate' | 'span' | 'per-monitor';

export interface Settings {
  theme: string;
  monitorMode: MonitorMode;
  screens: Record<string, string>;  // monitor key -> theme id, in per-monitor mode
  components: boolean;
  componentDisplays: 'auto' | 'primary' | 'all';
  otherDisplays: 'blur' | 'picture' | 'black';  // what the other displays show from the wake until sign-in
  media: boolean;
  componentInput: boolean;
  componentNetwork: boolean;
  restartSignIn: boolean;
  signInBackgroundForAll: boolean;
  keepDisplayOn: 'off' | 'always' | 'plugged_in';  // the display held on while the lock screen shows
  passwordReturn: number;  // seconds without input on the password screen before the lock screen returns; 0 never
  passwordReturnKey: 'none' | 'esc';  // the key that brings the lock screen back from the password screen
  tray: boolean;       // the icon in the system tray (app/src/tray.h)
  trayRecent: number;  // how many recently used themes its menu offers
  favorites: string[];  // the installed themes marked as favourites, in the order they were marked
  // How scenes are drawn (settings.ini render_*): frame rates as a number, `display` or `still`;
  // video memory in MB, 0 for automatic; particles in percent.
  // Frame rates as settings.ini writes them: the wallpaper's (fps*) and the components' (componentFps*).
  render: {
    quality: 'auto' | 'highest' | 'high' | 'medium' | 'low'; fps: string; fpsBattery: string; fpsSaver: string;
    componentFps: string; componentFpsBattery: string; componentFpsSaver: string; videoMemory: number; particles: number;
    gpu: string;  // `auto`, or a card's id from Environment.gpus (or one this computer does not have just now)
  };
  rotation: Rotation;
  clock: { hours: 'auto' | '12' | '24'; ampm: boolean; date: 'weekday' | 'long' | 'none'; language: string };
  audio: {
    enabled: boolean; device: string; volume: number; video: boolean; videoVolume: number; videoYield: boolean; greeting: boolean; greetingVolume: number;
    components: boolean; componentsVolume: number;
  };
}

// When a list of the rotation moves on: as its period begins, every `minutes`, or after each lock.
export type RotationTrigger = 'start' | 'interval' | 'lock';
export type RotationOrder = 'sequential' | 'shuffle';

// A time period with a list of its own (settings.ini rotation_period.<n>): HH:MM on the local clock,
// an end before the start running into the next day and equal to it a whole day; `days` the days it
// begins on, bit 0 Monday to bit 6 Sunday.
export interface RotationPeriod {
  start: string;
  end: string;
  days: number;
  themes: string[];  // installed themes, in their order
  trigger: RotationTrigger;
  minutes: number;
  order: RotationOrder;
}

// The themes the lock screen moves through (common/include/animelogon/rotation.h): the main list,
// which holds whenever no period does, and the periods, the first listed holding where they overlap.
export interface Rotation {
  on: boolean;
  themes: string[];                 // the main list: installed themes, in their order
  upcoming: string[];               // the themes after the one in use within the list in force, as far as known
  trigger: RotationTrigger;         // the main list's
  minutes: number;                  // 5 to 1440
  order: RotationOrder;
  next: number;                     // when the list in force moves on by its interval, in ms since 1970; 0 when it is not counting time
  periods: RotationPeriod[];
  periodsOn: boolean;               // whether the periods are in force; off they are kept and the main list holds all day
  active: number;                  // the list that holds the time now: 0 the main list, n periods[n - 1]
  change: { at: number; list: number; theme: string };  // the next change of list (0 when none), and the theme it brings when known
}

export type WallpaperKind = 'scene' | 'video' | 'image' | 'plugin' | 'web' | 'builtin' | 'none' | 'missing';

export interface ThemeEntry {
  id: string;
  name: string;
  author: string;
  // Where its wallpaper comes from (common theme.h <credit>): what the work is called there and its
  // Steam Workshop item, each empty when the theme does not say it. The person may change them.
  credit: { name: string; workshop: string };
  builtIn: boolean;
  wallpaper: string;        // its name
  wallpaperKind: WallpaperKind;
  wallpaperRef: string;
  // The file of a video wallpaper that the page plays, in the wallpaper's folder (app/src/library.h PageVideo): an
  // HDR video's is the SDR copy this machine made. Empty where the page shows the wallpaper as a picture: one that
  // is no video, and an HDR video without that copy.
  wallpaperVideo: string;
  // Bound to the plugin it was made for (app/src/library.h PluginOf): not copied or exported, its
  // wallpaper not changed, and deleting it uninstalls the plugin.
  plugin: boolean;
  fit: Fit;
  focus: Focus;             // the point of the wallpaper fill keeps in view
  brightness: number;       // how bright the wallpaper is drawn, 0.1 to 1
  blur: number;             // how much it is blurred, a percentage of the display's height, 0 to 5
  crossfade: number;        // seconds a video wallpaper's loop crossfades over, 0 for a cut
  wake: Wake;
  wakeSeconds: number;
  sceneStatic: boolean;
  interactive: boolean;     // a web wallpaper that takes clicks on the logon screen (theme.<id>.wallpaper_interactive)
  // What its lock-screen preview plays: a file id that loops, "draw:<file>,<file>..." for files played one
  // after another, each drawn by the program (musicNext), "video:<wallpaper>", or ''
  music: string;
  musicGain: number;        // how loud, 0..1, under the settings' volumes
  summary: string;          // the visible components, or a word saying there are none
  modifications: number;
  revision: number;
}

export interface WallpaperEntry {
  id: string;
  name: string;
  kind: WallpaperKind;
  meta: string;
}

export interface ComponentEntry {
  id: string;
  name: string;         // in the page's language: its own words for it, else AnimeLogon's, else as written
  // What it is (<meta description>), likewise; '' when its author gave none.
  description: string;
  author: string;
  builtIn: boolean;
  // Its place in the default order: a built-in component's rank (the clock 0), -1 for any other.
  rank: number;
  // One of the component library's kinds (components.h kComponentCategories), or '' for other.
  category: string;
  preview: boolean;     // its author gave a picture of it (<meta preview>)
  installed: number;    // when it was installed, in milliseconds since 1970; 0 for a built-in one
  // Where it came from: with AnimeLogon, installed on its own, or with a theme or a plugin's theme,
  // which `origin` names. A built-in one and one on its own are never deleted with a theme. The component
  // library's page says 'workshop' of one on its own that is a Workshop item's.
  source: 'builtin' | 'standalone' | 'theme' | 'plugin' | 'workshop';
  origin: string;
  users: string[];      // the themes that show it
  // What it can do beyond showing things, as the confirmation before installing lists it.
  capabilities: { id: string; details: string[] }[];
}

// An installed plugin (app/src/library.cpp WriteLibrary). Its name, version and author are what it
// says of itself, which nothing has verified.
export interface PluginEntry {
  id: string;
  name: string;      // in the page's language
  version: string;
  author: string;    // empty when it does not say
  installed: string; // local time, as 2026-11-28T09:30:00
  bytes: number;
  themes: string[];  // the theme bound to it, if there is one (app/src/library.h PluginOf)
  disabled: boolean; // turned off: its program is not started (settings.ini `disabled_plugins`)
  // How its program last ended on the logon screen, when that was this version (plugin.h Run).
  run?: { when: string; how: PluginRunEnd; what: string; failures: number };
}
export type PluginRunEnd = 'ended' | 'exited' | 'failed' | 'stalled' | 'handover' | 'unresponsive' | 'refused';

// What a plugin about to be installed or updated says of itself, for the warning before it is
// (app/src/host.cpp InstallPlugins). `previous` is the version it replaces; empty for a new install.
// What a component coming in can do, as the native side worked it out from it
// (common/src/capabilities.cpp): its lines, each with what it is about where that varies (the keys
// it takes).
export interface ComponentCapabilities {
  name: string;
  description: string;  // <meta description>, in the page's language; '' for none
  items: { id: string; details: string[] }[];
}

export interface PluginArriving {
  id: string;
  name: string;
  version: string;
  author: string;
  previous: string;
  verified: boolean;  // signed by AnimeLogon's maintainer (common/include/animelogon/plugin.h Vouched)
}

export interface Library {
  current: string;
  // The font files the library keeps: a font setting names one by its id (common/include/animelogon/files.h).
  // `name` is the file it was imported as, `bytes` its size, `users` the themes that show it.
  fontFiles: { id: string; family: string; name: string; format: string; bytes: number; users: string[] }[];
  // The installed plugins, each the wallpaper of its own id (common/include/animelogon/plugin.h).
  plugins: PluginEntry[];
  settings: Settings;
  themes: ThemeEntry[];
  wallpapers: WallpaperEntry[];
  components: ComponentEntry[];
  forProjects: string[];  // the themes a project may be made of: the person's own
}

// The project open in the Editor (app/src/projects.h): its theme is the open one, under the project's id,
// and is undone by the project's own steps. `built` is the theme it was last built as, empty for none, and
// `asScene` why its theme has a scene for its wallpaper, empty when it has none.
export interface Project {
  id: string;
  name: string;
  folder: string;
  built: string;
  asScene: '' | 'moves' | 'other';
  canUndo: boolean;
  canRedo: boolean;
  // What the step undo or redo would take back or make again is called (editor/steps.ts); empty when it was not said.
  undoStep: string;
  redoStep: string;
  moment: number;  // which of its moments this is: undo and redo come back to the same number
  scene: ProjectScene | null;  // what its picture has become once it is animated
}

// The project's animated picture (app/src/sceneedit.h Write). Values are as written: an attribute that is not
// there has the catalogue's default, and one that is `$id` a setting's value.
export interface ProjectScene {
  name: string;
  width: number;   // its stage, in points: what places and sizes are measured in
  height: number;
  length: number;  // the main timeline, in seconds: what keys of no clip, input or duration of their own run along
  still: number;   // the moment of it the still picture is taken at
  clips: SceneClip[];
  tracks?: Record<string, { name: string; muted: boolean }>;  // additive tracks that are named or muted, by their ids
  layers: SceneLayer[];  // from the bottom up
  camera: { motions: SceneMotion[] };
  // `area`: the ready-made shape a mask still has, or empty (editor/ready.ts AREAS), and where that begins, in
  // percent across or down the picture.
  assets: { id: string; kind: 'image' | 'mask' | 'rig'; pixels: string; width: number; height: number; area?: string; edge?: number; mesh?: MeshSetup }[];
  settings: SceneSetting[];
  settingGroups?: { label: string; words: Record<string, string> }[];  // every group, empty ones too, in their order
  rigs?: Record<string, BoneChain[]>;  // the bones in each of the assets that is a rig
  shapes?: Record<string, RigShape[]>;  // and the shapes of those that have some
  chosen: { layer: string; pixels: string } | null;  // what is being chosen of a layer's picture, to be cut out
  // The clicks an area was picked with last, 0 to 1 across and down the picture.
  clicks: { on: string; chosen: boolean; at: { x: number; y: number; inside: boolean }[] } | null;
  eyes?: Record<string, SceneEye[]>;  // each layer's eyes, by its id, left to right
  lids?: Record<string, SceneEyeLids>;  // and what closes them, once made
  physics?: Record<string, BonePhysics>;  // the physics of chains, each by "<layer>/<the bone it begins at>"
}
// The physics of a chain of bones (app/src/projectfolder.h BonePhysics). `tracks`: the additive tracks made of it, one a
// bone. `old`: what it was worked out from is another now, and they are not; `changed`: they were changed by hand.
// `loose`: of what carries the chain, what does not come round with the main timeline; `left`: what is not counted.
export interface BonePhysics {
  stiffness: number; air: number; gravity: number; inertia: number; wind: number;
  tracks: string[]; old: boolean; changed: boolean;
  loose: { id: string; property: string }[]; left: { id: string; property: string }[];
}
// An eye framed on a layer's picture (app/src/projectfolder.h Eye): the box it was framed by, left, top, right and
// bottom, and its three lines -- the top edge of the upper lashes, their bottom edge, and the lower lid -- each from
// the left corner through its own points to the right corner. `iris`, once it has been looked for: an ellipse, by its
// middle and the ends of its half axes to the right and down. Places are parts of the picture, [x, y].
export interface SceneEye {
  box: [number, number, number, number];
  corners: [number, number][];
  upper: [number, number][];
  lash: [number, number][];
  lower: [number, number][];
  iris?: [number, number][];
}
// The closing eyes made of a layer (app/src/projectfolder.h EyeParts) and the style they have: a group of layers, or with
// `whole` shapes of the layer's own rig. `old`: the picture or the lines are others now. `repaired`: skin was painted.
// `gaze`: the iris is a layer of its own, which looks about, `reach` of the usual way.
export interface SceneEyeLids { whole: boolean; group: string; old: boolean; closed: number; thickness: number; curve: number; strands: boolean; gaze: boolean; reach: number; repaired: boolean }
// How a rig's mesh is made (app/src/projectfolder.h MeshSetup): how much closer its points are than by themselves, how far
// it reaches past what the picture shows as a part of its longer side (0 for as far as by itself), and the pixels of the
// masks of where its points lie closer still and of what no swaying bone moves, empty for none. `effects`: how far the
// effects of the layer push its picture out before it is bent, as a part of the layer's height.
// `locked`: it is not made anew, and the bones are bound to it again (app/src/rigedit.h From::locked).
export interface MeshSetup { detail: number; margin: number; finer: string; still: string; effects: number; locked?: boolean }
// A shape of a rig (app/src/rigedit.h WriteShapes): where some vertices of its mesh go at its whole weight, an eyelid
// closed. `moves`: how many it moves. What weighs it in a layer is among the layer's bones as "shape:<id>".
export interface RigShape { id: string; name: string; named: boolean; moves: number }
// Bones in a line, as the person drew them (app/src/rigedit.h): a lock of hair, an arm. Places are in the box of
// the layer that has them.
export interface BoneChain {
  id: string;
  name: string;
  named: boolean;
  stiff: boolean;  // bends only at its joints
  on: string;      // the chain it hangs from, or empty, and the bone of it
  bone: number;
  joints: number[][];  // one more than it has bones, the root first
  bones?: string[];    // what the person called each bone, empty for one without a name of its own
}
// What is said of a bone: its own values, those of its sway after "sway.", and what moves them.
export interface SceneBone { id: string; values: Record<string, string>; sways: boolean; motions: SceneMotion[] }
export interface SceneLayer {
  id: string;
  kind: 'layer' | 'fill' | 'particles' | 'group';
  name: string;
  named: boolean;  // by the author, rather than by what it is
  attributes: Record<string, string>;
  mask: string;
  effects: SceneEffect[];  // in the order they are applied
  motions: SceneMotion[];
  layers?: SceneLayer[];   // a group's
  bones?: SceneBone[];     // of one with a rig, those something is said of; and its shapes, as "shape:<id>"
  life?: Record<string, SceneLifeKey[]>;  // particles': their curves over their lives, by what they multiply
}
// A key of a curve over particles' lives: how far through it (0 to 1), the multiple (a colour for the colour), how it eases.
export interface SceneLifeKey { at: string; value: string; ease?: string; bezier?: string; handles?: string }
export interface SceneEffect {
  id: string;    // what it was added as, and a number
  name: string;  // the person's, or empty
  type: string;
  mask: string;
  params: Record<string, string>;
}
// What moves a property: an attribute of the layer it is in, or `<effect>.<parameter>`. `keys` and `drive` set
// it, `wave` and `wander` add to it.
// A run of time that keys of several tracks share (scene-format.md "Clips"): `length` seconds, or along the input
// `by` from 0 to 1; repeated as `repeat` says, after `delay`, with a rest of `gap` ("2-6": 2 to 6 s at random)
// between runs. Named by the author, or not (editor/keyframes.ts clipName).
export interface SceneClip {
  id: string;
  name: string;
  length?: string;
  by?: string;
  repeat?: string;
  delay?: string;
  gap?: string;
  seed?: string;
  smoothing?: string;
}
export interface SceneMotion {
  kind: 'keys' | 'wave' | 'wander' | 'drive';
  property: string;
  // Keys: in the clip of this id; added to what sets the property rather than setting it, as the track `id`
  // whose `weight` (0 to 1) it is added at.
  clip?: string;
  add?: string;
  id?: string;
  weight?: string;
  delay?: string;
  gap?: string;
  seed?: string;
  hidden?: string;
  amplitude?: string;
  period?: string;
  phase?: string;
  by?: string;
  from?: string;
  to?: string;
  range?: string;
  smoothing?: string;
  duration?: string;
  repeat?: string;
  keys?: { at: string; value: string; ease?: string; bezier?: string; handles?: string }[];
}
// A value left to whoever uses the theme: shown among the theme's settings, under this name.
// What whoever uses the theme can set (app/src/sceneedit.h Setting). `words`: its label in other languages, by tag
// (zh-Hans, zh-Hant, en, ja); `group`: the label of the group it is in, empty for none; `when`: shown only while that
// holds ("$id", "!$id", "$id=value"); `used`: the theme built has it, as something takes its value or shows by it.
export interface SceneSetting {
  id: string;
  kind: 'number' | 'color' | 'colors' | 'toggle' | 'choice' | 'image';
  label: string;
  default: string;
  words?: Record<string, string>;
  group?: string;
  when?: string;
  used?: boolean;
  min?: number;
  max?: number;
  step?: number;
  options?: { value: string; label: string; words?: Record<string, string> }[];
  places?: SettingPlace[];
}
// Where a setting is used: `on` (a layer, an effect, "<layer>/<bone>", "" for the camera, a clip) takes its value as
// property `name` ("value"), moves `name` by it ("drive"), or is shown while it is `show` ("show"); a clip follows it.
export interface SettingPlace { on: string; name: string; how: 'value' | 'drive' | 'show' | 'clip'; show: string }
// What layers and effects take (app/src/sceneedit.h WriteCatalog), from the tables the reader checks with.
export interface CatalogAttribute {
  name: string;
  type: 'number' | 'integer' | 'bool' | 'enum' | 'color' | 'colors' | 'pair' | 'range' | 'asset' | 'vector';
  min?: number;
  max?: number;
  step?: number;
  words?: string[];
  default: string;
  moves: boolean;  // a motion can move it
}
export interface SceneCatalog {
  layers: Record<'node' | 'layer' | 'fill' | 'particles' | 'bone' | 'sway' | 'shape', CatalogAttribute[]>;
  effects: { type: string; moves: boolean; params: CatalogAttribute[] }[];
  presets: Record<string, Record<string, string>>;
  data: { name: string; words: string[] }[];
  most: Record<'layers' | 'nesting' | 'layerEffects' | 'effects' | 'particleLayers' | 'pictures' | 'motions' | 'keys' | 'allKeys' | 'clips' | 'worn' | 'lifeKeys', number>;
}
// Answers the project* ops (app/src/host_project.cpp): `why` is a sentence for the person, empty when they
// declined or picked nothing; `made` the ids of what the edits made.
export interface ProjectAnswer { type: 'projectAnswer'; op: string; seq: number; ok: boolean; why: string; made: string[] }

// What a preset of the author's own holds (app/src/presetstore.h): an effect, a layer of particles, the sway or the physics
// of a chain of bones, or the camera's motions, with what moves them. editor/presetapply.ts makes it of a scene and puts it
// into one. Clips and tracks have ids of the preset's own.
export type PresetKind = 'effect' | 'particles' | 'sway' | 'physics' | 'camera';
export interface PresetBody {
  kind: PresetKind;
  type?: string;                    // an effect's
  as?: string;                      // what an effect was added as (editor/ready.ts), where that is another name
  length?: string;                  // seconds of the main timeline its keys are on
  width?: string;                   // the stage the camera's motions are in points of
  height?: string;
  values: Record<string, string>;
  clips: SceneClip[];
  motions: (SceneMotion & { name?: string })[];  // `property` is a value's name, or "<track>.weight"
  life: { property: string; keys: SceneLifeKey[] }[];
  pictures: { width: number; height: number; pixels: string }[];  // `pixels`: their name, as a scene's assets have it
}
export interface OwnPreset extends PresetBody { id: string; name: string }
// One deleted that can be had back; `as` is an effect's type.
export interface DeletedPreset { id: string; kind: PresetKind; name: string; as: string }
// Pictures as particles are given them: blue, green, red and alpha, in base64.
export interface Worn { width: number; height: number; bytes: string }
// Answers the preset* ops (app/src/host_presets.cpp): the presets kept, and how many of a file there were already.
export interface PresetAnswer { type: 'presetAnswer'; op: string; seq: number; ok: boolean; why: string; ids: string[]; there: number }

// One opened before, as its folder says it is; `picture` is served from ORIGIN, empty when it has none.
export interface RecentProject {
  folder: string;
  name: string;
  built: string;
  picture: string;
}

// An example installed with the program (app/src/examples.h). Its name is the string `example.<id>`, its picture
// example/<id>.jpg of ORIGIN.
export interface Example {
  id: 'lake' | 'aurora' | 'snow';
  photographer: string;
}

export type Fit = 'fill' | 'fit' | 'stretch';
// A point of a wallpaper, x and y as fractions of its width and height from its top-left corner:
// what a fill keeps in view (focus.ts). [0.5, 0.5] is the middle.
export type Focus = [number, number];
// How the lock screen gives way to the sign-in screen when woken.
export type Wake = 'fade' | 'zoom' | 'slide' | 'cut';

export interface Option {
  value: string;
  label: string;
}

// A setting of a component (or of a scene wallpaper), changed for the whole of it.
export interface Setting {
  id: string;
  // colors: "#RRGGBB[AA] P%, ..."; image (a scene's): the scene's own picture, its default, or a picture wallpaper's id;
  // sound (a plugin's): a library sound file's id, or empty for the plugin's own; place (a format 2
  // component's): "lat,lon"
  // note (a web wallpaper's): words shown among the settings, `label`, with nothing to set; file (a web
  // wallpaper's): a library file's id for its page, or empty for its own, taking what `accept` says;
  // picture (a format 2 component's): the id of a picture the library keeps for it, or empty for none
  kind: 'toggle' | 'number' | 'color' | 'colors' | 'font' | 'date' | 'choice' | 'image' | 'text' | 'sound' | 'place' | 'note' | 'file' | 'picture';
  accept?: '' | 'image' | 'video';  // a web wallpaper's file setting: a picture, a video or a sound, or any
  label: string;
  detail: string;
  value: string;
  modified: boolean;
  folded?: boolean;   // shown with a part's adjustments rather than with the component's style
  content?: boolean;  // a switch that only shows or hides parts: listed under what the component shows
  // A format 1 switch that turns one value on and off (a backdrop): the slider for that value,
  // shown under the switch while it is in the state `when`. The value is not among the parts.
  strength?: Adjustment & { when: 'on' | 'off' };
  // The one value this setting is all there is to (a spectrum's colours), which is offered here and
  // not among the parts: `value` is the value in effect, and putting the setting back puts back both.
  adjusts?: string;
  min: number;
  max: number;
  step: number;
  options: Option[];
  group?: string;     // a scene setting's group in the settings, as the scene names it
  // What a scene's number is the value of (app/src/library.cpp WriteUse): shown as the Editor shows that.
  uses?: { of: string; name: string; usual: string; width: number; height: number; full: boolean };
  shown?: boolean;    // false: another of the scene's settings hides it for now
  menu?: boolean;     // a plugin's: its group is a page of its own, opened from a row
  sound?: boolean;    // a plugin's: while it is shown, the plugin plays sound (plugin.h IsSound)
  // A format 2 setting's place on the component's page: the group it is in (Instance.groups), the
  // switch it shows under -- while that switch is on, or off with `whileOff` -- or the choice it
  // shows under while the option `whileOption` is chosen, and the setting whose value it takes until
  // set, by key and as that setting is called.
  groupId?: string;
  parent?: string;
  whileOff?: boolean;
  whileOption?: string;
  follows?: string;
  followsLabel?: string;
  // A format 2 number's unit as its component declares it, and whether it says None at 0.
  unit?: 'percent' | 'em' | 'seconds' | 'hz' | 'degrees' | 'times' | 'weight';
  zeroNone?: boolean;
  // A plugin's file setting: only the library's files (a font: its font files, not the installed
  // families); empty is the plugin's own file. A sound's chosen file by name, or missing; a web
  // wallpaper's file setting's likewise, and a picture setting's, with the picture's size in pixels.
  files?: boolean;
  fileName?: string;
  missing?: boolean;
  width?: number;
  height?: number;
  // A plugin's toggle with a picture (plugin.h <toggle image>): where the window serves it, from ORIGIN.
  image?: string;
}

// One value of one part: p1.anchor, p1.l1.t1.size…
export interface Adjustment {
  key: string;
  label: string;
  detail: string;
  control: 'slider' | 'choice' | 'color' | 'colors' | 'font' | 'toggle' | 'plane';  // a toggle's value is "true" or "false"
  min: number;
  max: number;
  step: number;
  value: string;
  modified: boolean;
  own?: string;  // of one set by hand: what it is without that, which setting it to takes the change away
  options: Option[];
}

// A panel (p1), or a text, shadow or backdrop in one (p1.l1.t1). Or an instance of a plugin's part
// (plugin.xml <part>), which its program draws and the person places as a panel: with the page it is
// on, its box's width over its height, `auto` while the program places it itself (its adjustments
// empty), its own settings (ids `<instance>.<setting>`, written as the wallpaper's), and `removable`
// when it is one the person added.
export interface Part {
  key: string;
  label: string;
  modified: boolean;
  adjustments: Adjustment[];
  page?: ThemePage;
  aspect?: number;
  auto?: boolean;
  settings?: Setting[];
  removable?: boolean;
}

// The two pages of a theme: the lock screen, and the sign-in screen after a wake. Only a plugin's
// theme has anything on the sign-in screen: the parts its program draws there.
export type ThemePage = 'lock' | 'sign-in';

// A format 2 component's group of settings: a card of its own, or with `properties` a row of the
// Properties card that opens to a page. A ready-made one (`preset`: animation, shadow, reflection,
// backdrop, glow) has settings AnimeLogon draws with. `toggle` is the key of the switch its row carries.
export interface Group {
  id: string;
  label: string;
  preset: '' | 'animation' | 'shadow' | 'reflection' | 'backdrop' | 'glow' | 'texteffects' | 'textstyle' | 'blend' | 'datetime';
  properties: boolean;
  toggle: string;
  // It is for one option of a choice: on the page while that is the one chosen.
  whileChosen?: { id: string; option: string };
  modified: boolean;
  // A backdrop's: which of the settings that materials share each one uses, by the material's name, the value of
  // the setting `fill` (common/include/animelogon/material.h).
  materials?: Record<string, string[]>;
}

export interface Instance {
  id: string;
  ref: string;
  label: string;
  base: boolean;      // the theme's own, which can only be hidden
  visible: boolean;
  missing: boolean;
  modified: boolean;
  // Keys of the person's values the component does not take (left from a version that had them, or
  // out of its range): they change nothing and do not count as modified; resetting it clears them.
  stale?: string[];
  builtIn: boolean;
  author: string;
  sources: string[];  // what it shows besides the clock: the battery, what is playing, a countdown
  feed?: boolean;     // a format 2 component that keeps data on the Feed page
  // A format 2 component, whose panels may be far larger than the display (editor/keepon.ts).
  format2?: boolean;
  panels?: number;
  settings?: Setting[];
  parts?: Part[];
  groups?: Group[];
}

// A scene wallpaper's controls, shaped like an instance so the same panels can show them.
export interface SceneControls {
  id: 'wallpaper';
  label: string;
  static: boolean;
  panels: number;
  settings: Setting[];
  parts: Part[];
  plugin?: boolean;  // the settings of a plugin wallpaper, which are shown as a scene's
  // A web wallpaper's (its page's properties), and whether the theme lets it take clicks on the logon
  // screen (theme.<id>.wallpaper_interactive).
  web?: boolean;
  interactive?: boolean;
  chosenStill?: boolean;  // its still is a frame chosen from the preview (theme.<id>.still), not its first
  // The plugin's parts there is room to add another instance of, by page (Inspector.tsx SignInList).
  addable?: { part: string; label: string; page: ThemePage }[];
}

// A scene or web wallpaper the logon screen stopped after it failed there (scene-health.ini), or a plugin
// it no longer starts (plugin-runs.ini): how many locks in a row, and the last one's time
// (2026-12-03T09:30:00, or empty) and reason, in English. `stopped` at three: it shows only its still
// picture until it is tried again.
export interface WallpaperHealth {
  failures: number;
  stopped: boolean;
  when: string;
  why: string;
}

// A layer cut out of a theme's wallpaper, which stands in front of the components under it.
export interface ThemeLayer {
  id: string;
  name: string;     // as its author wrote it
  picture?: string; // its shape: ORIGIN + picture + '?h=<pixels>', white with the shape as alpha, in the wallpaper's proportions; none of a scene's, which moves
}

// One item of a theme's stack, and where it may go (MovedMessage): the places in `stack` from `lowest` to
// `highest`, its own among them, and where one step takes it, past any hidden components on the way.
export interface StackItem {
  id: string;
  kind: 'component' | 'layer';
  lowest: number;
  highest: number;
  backward: number | null;  // null: it is at that end already
  forward: number | null;
}

// Moving an item: send('move', { item, to, seq }), `to` its place in `stack` afterwards, held by the
// native side to where it may go. One move is one step to undo. This answers it, before the state and the
// preview: the item's place now (-1: there is no such item) and the stack's ids from the bottom up.
// A component is added on top, or with send('add', { component, to, seq }) at place `to` of the stack it
// is then in, in the same step.
export interface MovedMessage {
  type: 'moved';
  item: string;
  to: number;
  seq: number;
  stack: string[];
}

export interface OpenTheme {
  id: string;
  name: string;
  author: string;
  builtIn: boolean;
  modifications: number;
  canUndo: boolean;
  canRedo: boolean;
  revision: number;
  // `video`: the file of it the page plays, as a theme's wallpaperVideo.
  wallpaper: { ref: string; name: string; kind: WallpaperKind; video: string; meta: string; modified: boolean; audio: boolean; width: number; height: number; scene?: SceneControls; health?: WallpaperHealth };
  fit: Fit;
  fitModified: boolean;
  focus: Focus;
  focusModified: boolean;
  ownFocus: Focus;
  ownWallpaper: string;
  ownFit: Fit;
  plugin: boolean;  // a plugin's own theme (ThemeEntry.plugin)
  brightness: number;
  brightnessModified: boolean;
  ownBrightness: number;
  blur: number;
  blurModified: boolean;
  ownBlur: number;
  crossfade: number;  // seconds a video wallpaper's loop crossfades over, 0 for a cut
  crossfadeModified: boolean;
  ownCrossfade: number;
  // What the components' plates are made of where a component's own is not set, '' for each component's own; and
  // the materials there are for it.
  material: string;
  materialModified: boolean;
  ownMaterial: string;
  materials: { options: Option[] };
  wake: Wake;
  wakeModified: boolean;
  wakeSeconds: number;
  wakeSecondsModified: boolean;
  ownWake: Wake;
  ownWakeSeconds: number;
  room: number;       // how many more components fit
  instances: Instance[];
  // The layers cut out of its wallpaper, and the whole stack of components and layers, both from the
  // bottom up. Without layers, or with another wallpaper in place of the theme's own, `layers` is empty and
  // `stack` has the components alone.
  layers: ThemeLayer[];
  stack: StackItem[];
  greeting: Greeting;
  music: Music;
}

// One of the audio files a theme's music plays.
export interface MusicTrack {
  file: string;     // its library id
  label: string;    // its name
  seconds: number;
}

// What the lock screen plays while it shows the theme: the user's choice, else the theme's own, else
// its wallpaper's audio. `chosen` and `own` are 'video', 'none' or library file ids, comma-separated.
export interface Music {
  source: 'file' | 'video' | 'none';  // what plays
  chosen: string;
  modified: boolean;
  tracks: MusicTrack[];     // source 'file': what plays, in order; one loops, two or more are drawn from at random
  own: string;
  ownTracks: MusicTrack[];  // the theme's own files that are there
  volume: number;       // 0..1
  ownVolume: number;
  volumeModified: boolean;
  crossfade: number;    // source 'file': seconds a file crossfades over into its start again or the next, 0 for a cut
  ownCrossfade: number;
  crossfadeModified: boolean;
  videoHasSound: boolean;
  video: string;        // the wallpaper whose audio it is, when it has some
}

// A sound a theme's greeting plays: one of its scene's own, or a file of the library.
export interface GreetingSound {
  ref: string;
  label: string;
  seconds: number;
  scene: boolean;
}

// The sound played once the person reaches the desktop, after every sign-in and unlock: one of
// `sounds` at random, never the same twice in a row. Each part follows the scene's suggestion until
// changed.
export interface Greeting {
  on: boolean;
  onModified: boolean;
  volume: number;          // 0..1
  ownVolume: number;
  volumeModified: boolean;
  sounds: GreetingSound[];
  soundsModified: boolean;
  suggested: boolean;      // the scene suggests sounds of its own
  offered: GreetingSound[]; // the scene's sounds the greeting does not play
}

// Where a panel or text landed in the preview, in its pixels.
export interface Bound {
  instance: string;
  key: string;
  screen: number;
  left: number;
  top: number;
  right: number;
  bottom: number;
  // A panel's points held at a left, centre and right anchor, then at a top, middle and bottom
  // one: where the logon screen puts the anchor's point, which hanging texts and the last
  // line's baseline keep from being the box's edge or middle. Of a turned panel, the points of its
  // frame, which turn with it (geometry.ts holdAt).
  hold?: number[];
  // A turned panel (p1.rotate): its box as if it were not turned, [left, top, right, bottom], and
  // the degrees it is turned clockwise about the middle of that box, which is the panel as drawn (it
  // turns about the point its anchor holds; the box is said moved to where its middle goes). Left,
  // top, right and bottom are then all it covers.
  // A tilted one (p1.rotate-x, p1.rotate-y, p1.plane) has its frame too, and its points, as if it were drawn flat, and
  // `tilt` says how that is seen (Glass).
  frame?: number[];
  rotate?: number;
  tilt?: number[];
  // A panel's box with the plate behind it taken in, where its frame is (its own box when it is not turned): left,
  // top, right, bottom.
  around?: number[];
  // A panel's em, and where its reflection is, drawn flat (tilt.ts Mirror): from (x, y), along (x, y), outward
  // (x, y), length, across, and how it lies (s, b, c).
  em?: number;
  mirror?: number[];
}

// Where a layer of the open project's scene is in the frame shown (media.tsx SceneFrames onLayers): x and y
// of its own top left, top right, bottom right and bottom left corner, in fractions of the frame. `now`, as
// it is drawn in that frame; `rest`, without motions, which is what dragging it changes, and `pivot`, the
// point it turns about then, both where what it is attached to has them in that frame. Null for one without a size, such as a group that holds nothing. `hidden`: it
// is not drawn, for its own opacity or that of a group it is in. `joints`, of the layer whose bones are worked on
// (bonepointer.ts): where each chain's are in that frame, x and y in turn, in the layer's box. `frames`, of the same
// layer: how each bone lies there, six numbers a bone (app/src/rigedit.h FramesOf).
export interface LayerPlace {
  now: number[] | null;
  rest: number[] | null;
  pivot: number[] | null;
  hidden?: boolean;
  joints?: Record<string, number[]>;
  frames?: Record<string, number[]>;
}
export type LayerPlaces = Record<string, LayerPlace>;  // by the layer's id, groups too

export interface ScreenRect {
  left: number;
  top: number;
  right: number;
  bottom: number;
  components: boolean;
}

// A component's glass -- a box with a backdrop-filter, a ready-made backdrop's blurred plate -- in the
// picture's pixels (app/src/pictures.h Glass): drawn by the page under a picture of the components
// alone, over the wallpaper it plays, where the picture's own glass sees nothing (glass.tsx).
export interface Glass {
  instance: string;
  screen: number;
  left: number;
  top: number;
  right: number;
  bottom: number;
  rx: number;
  ry: number;
  opacity: number;
  filter: string;  // CSS, its lengths in the picture's pixels
  // Of glass with a bevel that bends what is under it: how wide the bevel is and how far in what its very edge
  // shows lies, in the picture's pixels, and how much further that is for red and less far for blue, as a share.
  lens?: [number, number, number];
  rotate?: number;  // degrees clockwise about its middle
  // Of a tilted panel: all of it is as the panel is drawn flat, and this is how that is seen (tilt.ts): the
  // plane (a, b, d, e, g, h), the middle it is told about (x, y), how far it is moved then (x, y).
  tilt?: number[];
}

export type FromNative =
  | ({ type: 'environment' } & Environment)
  // `shown`: the last of the page's changes shown before they were told (store.ts) that this has.
  | { type: 'state'; shown: number; clock: string; library: Library; open: OpenTheme | null }
  | { type: 'preview'; rev: number; seq: number; width: number; height: number; reduced?: boolean; layer: boolean; animated?: boolean; bounds: Bound[]; screens: ScreenRect[]; glass?: Glass[]; covers?: Record<string, string> }
  // Answers projectHit: the layers of the project's scene that can be seen at a point of the frame shown,
  // in fractions of it, the topmost first.
  | { type: 'projectHit'; seq: number; x: number; y: number; layers: string[] }
  // Answers projectWeights: how much of each vertex of a layer's mesh a chain of its bones has, two hexadecimal digits
  // each, and when it was asked for the mesh: the layer's box, x and y of the vertices in it in the same units, and
  // three vertices a triangle.
  // With the mesh come its shapes: what each moves, the vertex, then how far across and down in those units.
  | { type: 'projectWeights'; seq: number; weights: string; mesh?: { width: number; height: number; points: number[]; triangles: number[]; shapes?: Record<string, number[]> } }
  // Answers projectSculpt: what the shape the edits are of would move after them, as a shape of the mesh does above; why
  // they cannot be made, or ''.
  | { type: 'projectOffsets'; seq: number; why: string; shape?: string; moves?: number[] }
  // Answers projectEyes: the eyes found in the box over a layer's picture; why there are none to be looked for, or ''.
  | { type: 'projectEyes'; seq: number; why: string; eyes?: SceneEye[] }
  // Answers projectEyesReach: the part of a layer's picture round its eyes, in parts of it, and a picture over that which
  // is dark where the brush that repairs the skin changes nothing, as a data URL.
  | { type: 'projectEyesReach'; seq: number; part: [number, number, number, number]; image: string }
  // The area of the project's picture that is worked on (app/src/host_area.cpp) is another within `part`: left, top,
  // right and bottom in its pixels, whose bytes are at area.bin. There is none without a width.
  | { type: 'projectArea'; on: string; chosen: boolean; mesh: string; width: number; height: number; part: [number, number, number, number]; empty: boolean }
  // Why the project's scene is not drawn as it is now, in a sentence; '' once it is.
  | { type: 'projectStage'; why: string }
  // Answers projectTry: the settings of the theme the project builds, as its page in the library shows them.
  | { type: 'projectTry'; settings: Setting[] }
  | { type: 'toast'; text: string; action?: { label: string; op: string } }  // with a button that sends `op`
  | { type: 'diagnostics'; busy: boolean }  // the diagnostics being written, or done
  | { type: 'problem'; text: string; title: string }  // `title` '' for something that went wrong
  | { type: 'busy'; label: string | null; percent?: number; cancellable?: boolean }  // percent < 0: under way, how far not known
  | { type: 'added'; instance: string }
  | MovedMessage
  | { type: 'project'; project: Project | null }
  | ProjectAnswer
  | ({ type: 'projectCatalog' } & SceneCatalog)
  // A moving thumbnail of the effect browser drawn, to be fetched as fx/<key>.jpg; or not (editor/fxthumbs.ts)
  | { type: 'effectThumb'; key: string; ok: boolean; frames: number }
  | { type: 'projectRecent'; projects: RecentProject[] }
  // The author's own presets: those there are, those deleted that can be had back, and files that cannot be read, each
  // with why (editor/ownpresets.ts)
  | { type: 'presets'; list: OwnPreset[]; deleted: DeletedPreset[]; unread: { id: string; why: string }[] }
  | PresetAnswer
  | { type: 'presetPictures'; id: string; seq: number; pictures: Worn[] }
  | { type: 'partAdded'; instance: string }  // a plugin's part instance, added on the open theme's page
  | { type: 'navigate'; theme: string }
  | { type: 'edit'; theme: string }  // the Editor: a new project of this theme
  | { type: 'show'; what: string }
  | { type: 'pluginWarning'; plugins: PluginArriving[] }  // answered with the op pluginWarning
  // Before a component, or themes that bring components, come in (`count` of them): answered with the op capabilities
  | { type: 'capabilities'; what: 'component' | 'theme'; count: number; components: ComponentCapabilities[] }
  // Before a project is built over the theme `name`, built from a project of its id in another folder: answered with the op
  // replaceTheme; either way the project is built
  | { type: 'replaceTheme'; name: string }
  // Before a theme is exported whose components show `pictures` pictures the person chose, or use font
  // files (`fonts`): answered with the op export, the theme, whether its pictures go with it (`pictures`)
  // and whether the font files are copied beside it (`fonts`)
  | { type: 'export'; theme: string; pictures: number; fonts: boolean }
  | ({ type: 'workshop' } & Workshop)
  | ({ type: 'frame' } & WindowFrame)
  | { type: 'snapshot'; seq: number; ok: boolean }  // the window captured for the eyedropper (editor/eyedropper.ts)
  | ({ type: 'feed' } & Feed)
  | { type: 'feedGate'; opened: boolean }  // answers feedOpen: the page may be shown, or it stays where it was
  // The window is closing: what fields hold that is not written yet is written, and the page answers canClose.
  | { type: 'closing' }
  | ({ type: 'componentLog' } & ComponentLog)  // answers componentLog
  // Answers lockInput (lock/LockPreview.tsx): the screen wakes, a component took it.
  | { type: 'lockInput'; seq: number; wake: boolean; took: boolean }
  // The previews' sound gives way to another program's (`on`), or comes back (app/src/previewyield.h).
  | { type: 'yield'; on: boolean }
  // Answers musicNext: the next of the theme's music files for its lock-screen preview to play.
  | { type: 'musicNext'; theme: string; file: string };

// Where a component's log lines come from: its background script on a lock screen (this person's
// own log), on the sign-in screen at startup, or its interface script (app/src/componentlogs.h).
export type LogSide = 'locked' | 'startup' | 'frontend';
export interface ComponentLog {
  component: string;
  logs: { side: LogSide; path: string; lines: string[]; trimmed: boolean; unreadable: boolean }[];
  // The newest crash or timeout its logs record: when (local time, to the minute), which script, and
  // why, in the log's own (English) words.
  crash: { side: LogSide; when: string; why: string } | null;
  // How many in a row the health files count, and whether that keeps the script from starting until
  // the component changes.
  backend: { strikes: number; disabled: boolean };
  frontend: { strikes: number; disabled: boolean };
}

// A component's Feed module (common/include/animelogon/alc.h FeedModule): what the person fills in
// for it, and the rules the value keeps to, which the service checks again.
export type FeedKind = 'list' | 'text' | 'number' | 'toggle' | 'choice' | 'date' | 'time' | 'place' | 'status' | 'note' | 'secret' | 'host';
export interface FeedModule {
  kind: FeedKind;
  id: string;          // empty for a note
  label: string;
  detail: string;
  text?: string;       // a note's words
  readonly: boolean;   // the component fills it in; the page only shows it
  required: boolean;
  multiline?: boolean; // text
  length?: number;     // text: the most characters
  pattern?: string;    // text: what it must match, as JavaScript would read it wrapped in ^(?:...)$
  items?: number;      // list: the most items
  fields?: FeedModule[];  // list: each item's fields
  min?: number; max?: number; step?: number; hasMin?: boolean;  // number
  from?: string; to?: string;  // date and time: the earliest and latest, or empty
  options?: Option[];  // choice
  schemes?: string[];  // host: the schemes it takes, http and/or https
}
// What a store holds: a number, words, true or false, a list, a table by key.
export type FeedValue = string | number | boolean | FeedValue[] | { [key: string]: FeedValue };
export interface FeedCard {
  component: string;
  name: string;
  author: string;
  modules: FeedModule[];
  values: Record<string, FeedValue> | null;  // null: could not be read
  secrets: string[];  // the ids of its secrets that are filled in; their values never come here
}
export interface Feed {
  locked: boolean;
  elevated: boolean;
  available: boolean;  // the service could be asked
  // Each theme's cards, by its id, in the order of its components; a theme that holds none is not
  // there. The cards no theme holds are those of other components that have data.
  themes: Record<string, string[]>;
  cards: FeedCard[];
}

// A video wallpaper in Wallpaper Engine. Its files are under `base`, a host name the native side
// maps to the folder it is in, in the directory `dir`.
export interface WorkshopItem {
  id: string;
  title: string;
  base: string;
  dir: string;
  video: string;
  preview: string;  // a picture, or empty
  bytes: number;
  source: 'workshop' | 'mine';  // downloaded from the Steam Workshop, or made in Wallpaper Engine
  // A web wallpaper: its whole folder, with no `video` and no size counted, opening `page`.
  kind: 'video' | 'web';
  page?: string;
}

// What a look for Wallpaper Engine's wallpapers found.
export interface Workshop {
  folders: number;  // folders of wallpapers found; 0: no Wallpaper Engine
  others: number;   // wallpapers of other types, which cannot be imported
  items: WorkshopItem[];
}

// The window the page is the title bar of (app/src/frame.cpp): its title, whether it is maximised
// and active, and how its maximise button is, which the native side takes the pointer over.
export interface WindowFrame {
  title: string;
  maximised: boolean;
  active: boolean;
  max: '' | 'hover' | 'press';
}
