// One value of a layer of the project's picture, or of one of its effects or bones, as a row of the panel's grid:
// its key frame mark, its label, the control the native side's catalogue asks for, and at the end what the value is
// bound to (binding.ts) - key frames, the sound, data, a wave over time, or whoever uses the theme - which opens where
// that is chosen and set. A value with key frames shows what it is at the playhead, and setting it sets the key there
// (keying.ts keyedValue).
import { useEffect, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import { Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
import { Add16Regular, ArrowSync16Regular, Clock16Regular, Diamond16Regular, Dismiss16Regular, Link16Regular, MusicNote216Regular, People16Regular } from '@fluentui/react-icons';
import { t as tr, type Key } from '../i18n';
import { useStore } from '../store';
import type { CatalogAttribute, SceneEffect, SceneLayer, SceneMotion, SceneSetting } from '../types';
import { cx, NumberInput, TextInput } from '../ui/controls';
import { bindingOf, changedFrom, dataInputs, takesWhole, type Binding } from './binding';
import { ChoiceField, ColorField, GradientField, Prop, ToggleField, type Scrub } from './fields';
import { clamp } from './geometry';
import { useLit, type Lit } from './PresetPick';
import { addAdditive, firstKey, keyedValue, playheadIn, toggleKey, usePlayhead, valueNow } from './keying';
import { addedAs, chainsOf, edit, findLayer, liveEdits, motionsOf, scene, stageSound, theCatalog, unwritten, type Edit, type Values } from './scene';
import { valueOf, writtenOf } from './trackvalue';
import { keyNear, trackOf, trackSet, type Track, type TrackRef } from './tracks';
import { AddedTracks } from './AddedTracks';
import { wavesOf } from './bakeable';
import { BakeKeys } from './BakeKeys';
import { boneKey, boneNamed } from './bonetree';
import { followsData } from './keyframes';
import { effectLabel, layerName, scaleOf, valueDetail, valueName, wordChoices, type Scale } from './scenewords';

// Whose value it is: an effect's, a bone's, or the layer's own. `of` names it in scenewords.ts.
export interface Owner {
  layer: SceneLayer;
  effect?: SceneEffect;
  // "<layer>/<bone>"; `before` stands before the names of these values where it and what moves it says them.
  bone?: { id: string; name: string; values: Record<string, string>; motions: SceneMotion[]; before: string };
  of: string;
  label?: string;  // what its rows are called, where not what `of` calls its values
  // The additive track whose weight it is: `bone` then is what holds the track, and `before` the track (trackvalue.ts).
  track?: TrackRef;
}
const written = writtenOf;
const setting = (o: Owner, values: Values): Edit => {
  const b = o.bone;
  if (o.track) return trackSet(o.track, values as { weight?: number | null });
  if (b) return { do: 'boneSet', id: b.id, values: Object.fromEntries(Object.entries(values).map(([k, v]) => [b.before + k, v])) };
  return o.effect ? { do: 'effectSet', effect: o.effect.id, values } : { do: 'set', id: o.layer.id, values };
};
const property = (o: Owner, name: string) => (o.bone ? o.bone.before + name : o.effect ? `${o.effect.id}.${name}` : name);
// What has the motions that move it.
const mover = (o: Owner) => o.bone?.id ?? o.layer.id;
const settingOf = (value: string): SceneSetting | undefined => (value.startsWith('$') ? scene()?.settings?.find(s => s.id === value.slice(1)) : undefined);
const scale = (o: Owner, a: CatalogAttribute) =>
  scaleOf(o.of, a, o.effect ? addedAs(o.effect) : o.layer.attributes.preset, o.layer.attributes.full === 'true' && !findLayer(o.layer.id)?.groups.length,
    !o.effect && !o.bone && o.layer.attributes.space === 'screen');
export { valueOf };

// A number as its row shows it, with its unit.
export function saidValue(o: Owner, a: CatalogAttribute, v: number): string {
  const c = scale(o, a);
  return `${(v * c.factor).toFixed(c.digits)}${c.unit ? ' ' + c.unit : ''}`;
}

/* --- a number --- */
const PLACES = 1000;
// The slider runs over the part of the range one works in, unevenly where that helps (scenewords.ts scaleOf);
// what is typed may be anything the format takes. `change` is told whether it is a step of a drag.
export function SceneNumber({ id, label, detail, value, scale: c, modified = false, onReset, bind, lit, change }: {
  id: string;
  label: string;
  detail?: string;
  value: number;
  scale: Scale;
  modified?: boolean;
  onReset?: () => void;
  bind?: ReactNode;
  lit?: Lit;
  change: (v: number, live?: boolean) => Edit[];
}) {
  const [held, setHeld] = useState<number | null>(null);
  const gesture = useRef<{ live: ReturnType<typeof liveEdits>; last: number } | null>(null), latest = useRef(change);
  latest.current = change;
  useEffect(() => {
    if (!gesture.current) setHeld(null);
  }, [value]);
  const end = () => {
    const g = gesture.current;
    gesture.current = null;
    if (!g) return;
    const last = latest.current(g.last);
    if (last.length) g.live.step(last);
    g.live.end();
  };
  // Gone while it is held (another layer is picked by a key): what it came to stays.
  useEffect(() => end, []);
  const shown = held ?? value, unit = 10 ** -c.digits;
  // As it is shown, and back: to the last digit that is.
  const said = (v: number) => +(v * c.factor).toFixed(c.digits), meant = (d: number) => clamp(+(+d.toFixed(c.digits) / c.factor).toFixed(5), c.min, c.max);
  const place = clamp((shown - c.low) / (c.high - c.low || 1), 0, 1) ** (1 / c.bend);
  // Nothing is made of a change that makes no edit (a value with key frames, where none may be set).
  const move = (v: number) => {
    const next = clamp(v, c.low, c.high), edits = next === shown ? [] : change(next, true);
    if (!edits.length) return;
    gesture.current ??= { live: liveEdits(), last: next };
    gesture.current.last = next;
    setHeld(next);
    gesture.current.live.step(edits);
  };
  // Dragged by its label: a step of its last digit for each pixel the pointer goes, ten with Shift; one at the end.
  const from = useRef(0);
  const scrub: Scrub = {
    start: () => { from.current = said(shown); },
    by: (pixels, faster) => move(meant(from.current + Math.round(pixels) * unit * (faster ? 10 : 1))),
    end,
  };
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} bind={bind} lit={lit} scrub={scrub} summary={`${said(shown).toFixed(c.digits)}${c.unit ? ' ' + c.unit : ''}`}>
      <input type="range" className="slider" id={id} aria-label={label} aria-valuetext={`${said(shown).toFixed(c.digits)} ${c.unit}`} min={0} max={PLACES} step={1} value={Math.round(place * PLACES)} style={{ '--f': String(place) } as CSSProperties}
        onChange={e => move(meant((c.low + (c.high - c.low) * (+e.currentTarget.value / PLACES) ** c.bend) * c.factor))}
        onKeyDown={e => {
          const by = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 10, PageDown: -10 }[e.key];
          if (!by && e.key !== 'Home' && e.key !== 'End') return;
          e.preventDefault();
          move(by ? meant(said(shown) + by * unit) : e.key === 'Home' ? c.low : c.high);
        }}
        onPointerUp={end} onKeyUp={end} onBlur={end} />
      <NumberInput label={label} value={said(shown)} min={said(c.min)} max={said(c.max)} step={unit} digits={c.digits} unit={c.unit}
        onCommit={typed => {
          const edits = change(meant(typed));
          if (!edits.length) return;
          setHeld(meant(typed));
          edit(edits);
        }} />
    </Prop>
  );
}
// One whose range is here rather than in the catalogue.
export const range = (low: number, high: number, factor: number, digits: number, unit: string, more: Partial<Scale> = {}): Scale => ({ low, high, min: low, max: high, factor, digits, unit, bend: 1, ...more });

/* --- a range --- */
// What each particle picks its own value from: two thumbs on one slider, and the numbers they stand at. `value` is
// the range as the format writes it, "from to"; `change` is told whether it is a step of a drag.
export function SceneRange({ id, label, detail, value, scale: c, modified = false, onReset, lit, change }: {
  id: string;
  label: string;
  detail?: string;
  value: string;
  scale: Scale;
  modified?: boolean;
  onReset?: () => void;
  lit?: Lit;
  change: (v: string, live?: boolean) => Edit[];
}) {
  const [held, setHeld] = useState<[number, number] | null>(null);
  const gesture = useRef<{ live: ReturnType<typeof liveEdits>; last: string } | null>(null), latest = useRef(change);
  latest.current = change;
  useEffect(() => {
    if (!gesture.current) setHeld(null);
  }, [value]);
  const end = () => {
    const g = gesture.current;
    gesture.current = null;
    if (!g) return;
    g.live.step(latest.current(g.last));
    g.live.end();
  };
  useEffect(() => end, []);
  const [a = 0, b = a] = value.split(/\s+/).filter(Boolean).map(Number), shown: [number, number] = held ?? [Math.min(a, b), Math.max(a, b)], unit = 10 ** -c.digits;
  const said = (v: number) => +(v * c.factor).toFixed(c.digits), meant = (d: number) => clamp(+(+d.toFixed(c.digits) / c.factor).toFixed(5), c.min, c.max);
  const place = (v: number) => clamp((v - c.low) / (c.high - c.low || 1), 0, 1) ** (1 / c.bend);
  const text = ([x, y]: [number, number]) => `${x} ${y}`;
  // One end moved to `v`: the other stays where it is, unless it is passed, when it goes along.
  const moved = (side: 0 | 1, v: number): [number, number] => (side ? [Math.min(shown[0], v), v] : [v, Math.max(shown[1], v)]);
  const move = (side: 0 | 1, v: number) => {
    const next = moved(side, clamp(v, c.low, c.high));
    if (next[0] === shown[0] && next[1] === shown[1]) return;
    gesture.current ??= { live: liveEdits(), last: text(next) };
    gesture.current.last = text(next);
    setHeld(next);
    gesture.current.live.step(change(text(next), true));
  };
  const typed = (side: 0 | 1, d: number) => {
    const next = moved(side, meant(d));
    setHeld(next);
    edit(change(text(next)));
  };
  const words = [tr('scene.range.from'), tr('scene.range.to')];
  // Where the two stand together, the one that can go towards the room is the one grasped.
  const thumb = (side: 0 | 1) => (
    <input type="range" className={cx('slider', side === 0 && shown[0] === shown[1] && place(shown[0]) >= 0.5 && 'over')} id={side ? undefined : id} aria-label={`${label} ${words[side]}`}
      aria-valuetext={`${said(shown[side]).toFixed(c.digits)} ${c.unit}`} min={0} max={PLACES} step={1} value={Math.round(place(shown[side]) * PLACES)}
      onChange={e => move(side, meant((c.low + (c.high - c.low) * (+e.currentTarget.value / PLACES) ** c.bend) * c.factor))}
      onKeyDown={e => {
        const by = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 10, PageDown: -10 }[e.key];
        if (!by) return;
        e.preventDefault();
        move(side, meant(said(shown[side]) + by * unit));
      }}
      onPointerUp={end} onKeyUp={end} onBlur={end} />
  );
  const summary = `${said(shown[0]).toFixed(c.digits)}–${said(shown[1]).toFixed(c.digits)}${c.unit ? ' ' + c.unit : ''}`;
  return (
    // The slider across the whole row, as wide as the one of one value is with its number; the two numbers under it.
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} lit={lit} summary={summary} top>
      <div className="range-of">
        {/* The part between the thumbs is lit, as the slider of one value is lit up to its thumb. */}
        <div className="range2" style={{ '--a': String(place(shown[0])), '--b': String(place(shown[1])) } as CSSProperties}>{thumb(0)}{thumb(1)}</div>
        <div className="range-ends">
          <NumberInput label={`${label} ${words[0]}`} value={said(shown[0])} min={said(c.min)} max={said(c.max)} step={unit} digits={c.digits} unit={c.unit} onCommit={d => typed(0, d)} />
          <span aria-hidden="true">–</span>
          <NumberInput label={`${label} ${words[1]}`} value={said(shown[1])} min={said(c.min)} max={said(c.max)} step={unit} digits={c.digits} unit={c.unit} onCommit={d => typed(1, d)} />
        </div>
      </div>
    </Prop>
  );
}

/* --- any value --- */
// A row: the place for its key frame mark, its label, its control, and at the end what it is bound to. Its label
// is marked while it is changed from what it is by default, and lit while a preset that sets it is shown.
export function SceneField({ o, a }: { o: Owner; a: CatalogAttribute }) {
  const raw = written(o)[a.name], label = o.label ?? valueName(o.of, a.name), detail = (placedOn(o, a) && tr(a.name === 'x' ? 'param.node.x.attached' : 'param.node.y.attached')) || valueDetail(o.of, a.name);
  const owner = o.track?.track ?? o.bone?.id ?? o.effect?.id ?? o.layer.id, id = `sc-${owner}-${a.name}`, lit = useLit(owner, a.name);
  // Its key frames, if it has them: then what it is at the playhead, which follows the playhead as it moves.
  const keyable = keyableOf(a), ref = trackRefOf(o, a), s = scene(), track = keyable && s ? trackOf(s, ref) : null;
  const time = usePlayhead(!!track);
  const value = track && s ? valueNow(track, s, time) : valueOf(o, a);
  const set = (v: string | number | boolean | null): Edit[] => {
    const keyed = track && v !== null && typeof v !== 'boolean' ? keyedValue(ref, v) : null;
    return keyed ?? [setting(o, { [a.name]: v })];
  };
  // Where a layer is and how large has no default worth going back to: what puts it back is filling the stage.
  const placed = !o.effect && !o.bone && PLACED.includes(a.name);
  const reset = { modified: !placed && changedFrom(raw, unwritten(a, o.bone ? {} : o.layer.attributes)), onReset: () => void edit(set(null)) };
  const write = (v: string | number | boolean, gesture?: number) => {
    const edits = set(v);
    if (edits.length) void edit(edits, gesture ? { gesture, live: true } : {});
  };
  const bindable = a.type === 'number' || a.type === 'integer' || a.type === 'color';
  // Whether its binding is open is kept here, so that it stays open while the row changes with what it is bound to.
  const [open, setOpen] = useState(false);
  const b = bindable ? bindingNow(o, a) : 'none', bind = bindable ? <Bind o={o} a={a} b={b} open={open} setOpen={setOpen} /> : undefined;
  // What is laid over it has rows of its own under this one.
  const over = bindable && a.type !== 'color' && keyable && !o.track ? <AddedTracks id={ref.id} property={ref.property} written={valueOf(o, a)} scale={scale(o, a)} sways={swaysOver(o, a)} /> : null;
  const mark = <KeyMark o={o} a={a} b={b} track={keyable ? track : undefined} time={time} value={value} />;
  // What sets it by itself leaves nothing to set here: the row says what does, and opens it. Key frames leave what it
  // is at the playhead to set.
  if (takesWhole(b) && b !== 'keys') {
    const says = saidOf(o, a, b);
    return <>{mark}<Prop label={label} detail={detail} summary={says} bind={bind} lit={lit}><button type="button" className="moved-by" onClick={() => setOpen(true)}>{says}</button></Prop>{over}</>;
  }
  if (a.type === 'number' || a.type === 'integer') {
    return <>{mark}<SceneNumber id={id} label={label} detail={detail} value={+value} scale={scale(o, a)} {...reset} bind={bind} lit={lit} change={v => set(v)} />{over}</>;
  }
  if (a.type === 'color') return <>{mark}<ColorField id={id} label={label} detail={detail} value={value || '#FFFFFF'} {...reset} bind={bind} lit={lit} write={write} /></>;
  if (a.type === 'enum') return <>{mark}<ChoiceField id={id} label={label} detail={detail} value={value} {...reset} lit={lit} options={wordChoices(a)} write={v => write(v)} /></>;
  if (a.type === 'bool') return <ToggleField id={id} label={label} detail={detail} value={value === 'true'} {...reset} write={v => write(v)} />;
  // Particles' pairs are what each particle picks its own value from; their whirl's centre is a point.
  if (a.type === 'pair' && o.of === 'particles' && a.name !== 'vortex-center') return <>{mark}<SceneRange id={id} label={label} detail={detail} value={value} scale={{ ...scale(o, a), bend: 1 }} {...reset} lit={lit} change={v => set(v)} /></>;
  if (a.type === 'pair') return <>{mark}<PairField parts={a.name === 'horizon' ? ENDS : POINT} min={(a.min ?? 0) * 100} max={(a.max ?? 1) * 100} id={id} label={label} detail={detail} value={value} {...reset} write={v => write(v)} /></>;
  if (a.type === 'colors') {
    return (
      <>
        <ToggleField id={id + '-on'} label={label} detail={detail} value={!!value} write={on => void edit(set(on ? '#FFFFFF 0%, #000000 100%' : null))} />
        {value && <><span /><GradientField id={id} label="" value={value} modified={false} onReset={() => {}} write={write} /></>}
      </>
    );
  }
  return null;
}

// A chain that sways turns its bones on top of everything their rotation has.
function swaysOver(o: Owner, a: CatalogAttribute): string {
  if (o.of !== 'bone' || a.name !== 'rotation') return '';
  const at = boneNamed(chainsOf(o.layer), o.bone!.id.slice(o.layer.id.length + 1));
  return at && o.layer.bones?.find(b => b.id === boneKey(at.chain, 0))?.sways ? tr('bones.sway') : '';
}
const PLACED = ['x', 'y', 'width', 'height'];
// Whether it is where a layer attached to another is, which is counted from that one (attaching.ts).
const placedOn = (o: Owner, a: CatalogAttribute) => o.of === 'node' && (a.name === 'x' || a.name === 'y') && !!o.layer.attributes.attach;

// What can have key frames: a number or a colour that the format lets motions move.
export const keyableOf = (a: CatalogAttribute) => !!a.moves && (a.type === 'number' || a.type === 'integer' || a.type === 'color');
// The track of key frames that sets a value.
const trackRefOf = (o: Owner, a: CatalogAttribute): TrackRef => ({ id: mover(o), property: property(o, a.name) });

// Before a value's label, its key frame mark: hollow where it has no key frames, half filled where it has them but none
// at the playhead, filled where one is there. Pressed, it adds a key frame at the playhead, as the value is there, or
// takes away the one there. A value set by the sound, data or the theme's user has none to add; nor has one whose keys
// follow an input rather than time. K adds one to the value whose control has the focus (keys.ts).
function KeyMark({ o, a, b, track, time, value }: { o: Owner; a: CatalogAttribute; b: Binding; track: Track | null | undefined; time: number; value: string }) {
  return track === undefined ? <span className="key-mark" /> : <Mark track={track} of={trackRefOf(o, a)} name={valueName(o.of, a.name)} time={time} value={value} off={b === 'sound' || b === 'data' || b === 'user'} />;
}
// The mark of one track, or of a value that has none yet.
export function Mark({ track, of, name, time, value, off = false }: { track: Track | null; of: TrackRef; name: string; time: number; value: string; off?: boolean }) {
  const s = scene();
  if (!s) return <span className="key-mark" />;
  const at = playheadIn(track, s, time), here = track && at !== null && keyNear(track.motion, at) >= 0;
  const state = !track ? 'none' : here ? 'on' : 'half', none = off || at === null;
  return (
    <button type="button" className={cx('key-mark', state)} aria-pressed={!!here} disabled={none} data-key-id={of.id} data-key-property={of.property} data-key-track={of.track}
      aria-label={tr(here ? 'keys.mark.remove' : 'keys.mark.add', { name })} title={none ? undefined : tr(here ? 'keys.mark.remove' : 'keys.mark.add', { name })}
      onClick={() => toggleKey(of, value)}>
      <i aria-hidden="true" />
    </button>
  );
}

// A point of the layer, in percent across and down it; or how far down a line across it is at either side. The stage
// has marks to drag it by.
const POINT: [Key, Key] = ['scene.across', 'scene.down'], ENDS: [Key, Key] = ['word.left', 'word.right'];
function PairField({ id, label, detail, value, modified, onReset, write, parts, min, max }: { parts: [Key, Key]; min: number; max: number; id: string; label: string; detail?: string; value: string; modified: boolean; onReset: () => void; write: (v: string) => void }) {
  const [x, y] = value.split(' ').map(Number);
  const part = (n: number, name: Key, of: (v: number) => string) => (
    <NumberInput label={`${label} ${tr(name)}`} value={+(n * 100).toFixed(1)} min={min} max={max} step={0.5} digits={1} unit="%" onCommit={v => write(of(+(v / 100).toFixed(4)))} />
  );
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset}>
      <div className="pair">{part(x, parts[0], v => `${v} ${y}`)}{part(y, parts[1], v => `${x} ${v}`)}</div>
    </Prop>
  );
}

/* --- what a value is bound to --- */
const SOUNDS: [string, Key][] = [['audio.level', 'moves.sound.level'], ['audio.bass', 'moves.sound.bass'], ['audio.mid', 'moves.sound.mid'], ['audio.treble', 'moves.sound.treble']];
// The data a value can follow by name; one the catalogue has that is not here is called by its format name.
const DATA_NAMES: Record<string, Key> = {
  'clock.day': 'moves.data.clock_day', wake: 'moves.data.wake', 'battery.level': 'moves.data.battery_level', 'media.progress': 'moves.data.media_progress', 'date.month': 'moves.data.date_month',
};
const dataName = (name: string) => (DATA_NAMES[name] ? tr(DATA_NAMES[name]) : name);

// What moves the value itself; its additive tracks are apart (AddedTracks.tsx).
const movers = (o: Owner, a: CatalogAttribute) => motionsOf(o.bone?.motions ?? o.layer.motions, property(o, a.name)).filter(m => m.motion.add !== 'true');
const bindingNow = (o: Owner, a: CatalogAttribute): Binding => bindingOf(movers(o, a).map(m => m.motion), !!settingOf(written(o)[a.name] ?? ''));
// What it is bound to, in words, for the row and its button.
function saidOf(o: Owner, a: CatalogAttribute, b: Binding): string {
  const by = movers(o, a).find(m => m.motion.kind === 'drive' || m.motion.kind === 'keys')?.motion;
  switch (b) {
    case 'user': return tr('moves.by_user');
    case 'keys': return tr('moves.by_keys');
    case 'sound': return tr('moves.by_sound', { what: tr(SOUNDS.find(([name]) => name === by?.by)?.[1] ?? 'moves.sound.level') });
    case 'data': return followsData(dataName(by?.by ?? ''));
    case 'wave': return tr(movers(o, a)[0].motion.kind === 'wave' ? 'moves.by_wave' : 'moves.by_wander');
    default: return '';
  }
}

// A value by what it belongs to and its own name, "Glow · Range": the label it is shown to the theme's user by once it is
// exposed, and what undo calls any change of how it is bound.
const valueLabel = (o: Owner, name: string) => `${o.bone?.name ?? (o.effect ? effectLabel(o.layer, o.effect) : layerName(o.layer))} · ${name}`;
const bindStep = (o: Owner, a: CatalogAttribute) => tr('step.bind', { name: valueLabel(o, valueName(o.of, a.name)) });

// Where a setting's value is put for this value (app/src/sceneedit.h PlaceSetting): what has it, and its name there.
const placeOf = (o: Owner, a: CatalogAttribute) => ({ on: o.bone?.id ?? o.effect?.id ?? o.layer.id, name: (o.bone?.before ?? '') + a.name });
// The setting the value is bound to: written as it, or followed by a drive.
const boundSetting = (o: Owner, a: CatalogAttribute): SceneSetting | undefined =>
  settingOf(written(o)[a.name] ?? '') ?? settingOf(movers(o, a).find(m => m.motion.kind === 'drive')?.motion.by ?? '');

// Takes away what binds a value now, so that it is fixed again at what it is written as. A setting that has no other
// place goes with it; one that has stays, for those.
function unbound(o: Owner, a: CatalogAttribute): Edit[] {
  const s = settingOf(written(o)[a.name] ?? ''), place = placeOf(o, a), drive = movers(o, a).find(m => m.motion.kind === 'drive' && m.motion.by?.startsWith('$'));
  const by = drive && settingOf(drive.motion.by!);
  const edits: Edit[] = movers(o, a).map(m => m.at).sort((x, y) => y - x).map(at => ({ do: 'motionRemove', id: mover(o), at }));
  if (s) edits.push({ do: 'settingUnplace', id: s.id, ...place, drop: true });
  // A drive by it is gone with the motions: the setting goes too unless something else has it.
  if (by && !(by.places ?? []).some(p => !(p.how === 'drive' && p.on === mover(o) && p.name === property(o, a.name)))) edits.push({ do: 'settingRemove', id: by.id });
  return edits;
}

const BIND_ICONS: Record<Binding, ReactNode> = {
  none: <Link16Regular />, keys: <Diamond16Regular />, sound: <MusicNote216Regular />, data: <Clock16Regular />, wave: <ArrowSync16Regular />, user: <People16Regular />,
};

// At the end of a value's row: what it is bound to, which opens where that is chosen and set.
function Bind({ o, a, b, open, setOpen }: { o: Owner; a: CatalogAttribute; b: Binding; open: boolean; setOpen: (open: boolean) => void }) {
  const name = valueName(o.of, a.name);
  return (
    <Popover open={open} onOpenChange={(_, d) => setOpen(d.open)} positioning={{ position: 'before', align: 'top', offset: 8 }} trapFocus>
      <PopoverTrigger disableButtonEnhancement>
        <button type="button" className={cx('bind', b !== 'none' && 'on')} aria-label={tr('moves.open', { name })} title={b === 'none' ? tr('moves.open', { name }) : saidOf(o, a, b)}>
          {BIND_ICONS[b]}
        </button>
      </PopoverTrigger>
      <PopoverSurface className="pop bind-pop" aria-label={tr('moves.open', { name })}><BindPanel o={o} a={a} /></PopoverSurface>
    </Popover>
  );
}

export function BindPanel({ o, a }: { o: Owner; a: CatalogAttribute }) {
  useStore();
  const b = bindingNow(o, a), number = a.type !== 'color', value = valueOf(o, a), name = valueName(o.of, a.name);
  const c = scale(o, a), { low, high } = c, span = high - low, fine = (v: number) => +(+(v * c.factor).toFixed(c.digits) / c.factor).toFixed(5);
  const inputs = dataInputs(theCatalog()?.data ?? []);
  // From what it is now to a fifth of its slider farther, or down where there is no room.
  const farther = (base: number) => {
    const at = clamp((base - low) / span, 0, 1) ** (1 / c.bend);
    return fine(low + span * (at <= 0.75 ? Math.min(1, at + 0.2) : at - 0.3) ** c.bend);
  };
  const go = (to: Binding) => {
    if (to === b) return;
    const base = +value, edits = unbound(o, a), property_ = property(o, a.name);
    // Key frames: the first, at the playhead, as it is now.
    if (to === 'keys') {
      const s = scene();
      if (s) edits.push(...firstKey(trackRefOf(o, a), s, value));
    } else if (to === 'sound') edits.push({ do: 'motionAdd', id: mover(o), motion: { kind: 'drive', property: property_, by: 'audio.bass', from: base, to: farther(base) } });
    else if (to === 'data') edits.push({ do: 'motionAdd', id: mover(o), motion: { kind: 'drive', property: property_, by: inputs[0] ?? 'clock.day', from: base, to: farther(base) } });
    else if (to === 'wave') {
      // As much either way as there is room for, within reason.
      const room = Math.min(base - low, high - base) / 2;
      edits.push({ do: 'motionAdd', id: mover(o), motion: { kind: 'wave', property: property_, amplitude: Math.max(1 / c.factor / 10 ** c.digits, fine(Math.min(room > 0 ? room : span / 8, span / 4))), period: 6 } });
    } else if (to === 'user') {
      edits.push({ do: 'setting', kind: number ? 'number' : 'color', label: valueLabel(o, name).slice(0, 40), default: value, on: o.bone?.id ?? o.effect?.id ?? o.layer.id, name: (o.bone?.before ?? '') + a.name,
        // The whole of its slider, or where that runs unevenly, as theirs does not, what leaves it near the middle.
        ...(number ? { min: Math.min(low, base), max: Math.max(c.bend > 1 ? fine(low + (base - low) * 2.5) : high, base), step: +(1 / c.factor / 10 ** c.digits).toFixed(6) } : {}) });
    }
    if (edits.length) edit(edits, { step: bindStep(o, a) });
  };
  const moves = number && a.moves;
  const ways: [Binding, Key, boolean][] = [
    ['keys', 'moves.keys', moves],
    ...(moves ? [['sound', 'moves.sound', true], ['data', 'moves.data', inputs.length > 0], ['wave', 'moves.time', true]] as [Binding, Key, boolean][] : []),
    ['user', 'moves.user', true],
  ];
  return (
    <>
      <h3>{name}</h3>
      <div className="bind-ways" role="radiogroup" aria-label={tr('moves.open', { name })}>
        {ways.map(([way, key, can]) => (
          <button key={way} type="button" role="radio" aria-checked={b === way} disabled={!can && b !== way} className={cx('bind-way', b === way && 'on')} onClick={() => go(way)}>
            <span className="ic">{BIND_ICONS[way]}</span>
            <span className="tx">{tr(key)}</span>
          </button>
        ))}
        <span className="bind-line" aria-hidden="true" />
        <button type="button" className="bind-way" disabled={b === 'none'} onClick={() => { const e = unbound(o, a); if (e.length) edit(e, { step: bindStep(o, a) }); }}>
          <span className="ic"><Dismiss16Regular /></span>
          <span className="tx">{tr('moves.fixed')}</span>
        </button>
        {number && a.moves && !o.track && (
          <>
            <span className="bind-line" aria-hidden="true" />
            <button type="button" className="bind-way" onClick={() => void addAdditive(mover(o), property(o, a.name))}>
              <span className="ic"><Add16Regular /></span>
              <span className="tx">{tr('track.add')}</span>
            </button>
          </>
        )}
      </div>
      {b === 'sound' && <BySound o={o} a={a} />}
      {b === 'data' && <ByData o={o} a={a} inputs={inputs} />}
      {b === 'wave' && <ByTime o={o} a={a} />}
      {b === 'user' && <ByUser o={o} a={a} />}
    </>
  );
}

const without = ({ kind, ...rest }: SceneMotion) => ({ kind, ...rest });
// The edit that changes some of a motion.
const changed = (o: Owner, at: number, motion: SceneMotion, values: Partial<Record<keyof SceneMotion, unknown>>): Edit => ({ do: 'motionSet', id: mover(o), at, motion: { ...without(motion), ...values } });

// A drive's `smoothing` where it is not written.
const SMOOTHING = 0.5;
function BySound({ o, a }: { o: Owner; a: CatalogAttribute }) {
  // While this is open and nothing plays, the stage moves as if something did.
  useEffect(() => {
    stageSound.sample = true;
    return () => { stageSound.sample = false; };
  }, []);
  const m = movers(o, a).find(x => x.motion.kind === 'drive');
  if (!m) return null;
  const common = { scale: scale(o, a) };
  return (
    <div className="props">
      <ChoiceField id="by-sound" label={tr('moves.sound.what')} value={m.motion.by ?? ''} modified={false} onReset={() => {}} options={SOUNDS.map(([value, key]) => ({ value, label: tr(key) }))} write={by => void edit([changed(o, m.at, m.motion, { by })])} />
      <SceneNumber id="by-from" label={tr('moves.from')} value={+(m.motion.from ?? 0)} {...common} change={from => [changed(o, m.at, m.motion, { from })]} />
      <SceneNumber id="by-to" label={tr('moves.to')} value={+(m.motion.to ?? 0)} {...common} change={to => [changed(o, m.at, m.motion, { to })]} />
      <SceneNumber id="by-smoothing" label={tr('moves.smoothing')} value={+(m.motion.smoothing ?? SMOOTHING)} scale={range(0, 1, 100, 0, '%')} modified={m.motion.smoothing !== undefined} onReset={() => void edit([changed(o, m.at, m.motion, { smoothing: undefined })])} change={smoothing => [changed(o, m.at, m.motion, { smoothing })]} />
    </div>
  );
}

// Data: which, and what the value is at the lowest and the highest of it.
function ByData({ o, a, inputs }: { o: Owner; a: CatalogAttribute; inputs: string[] }) {
  const m = movers(o, a).find(x => x.motion.kind === 'drive');
  if (!m) return null;
  const common = { scale: scale(o, a) }, by = m.motion.by ?? '';
  const options = [...(inputs.includes(by) ? [] : [by]), ...inputs].map(value => ({ value, label: dataName(value) }));
  return (
    <div className="props">
      <ChoiceField id="by-data" label={tr('moves.data.what')} value={by} modified={false} onReset={() => {}} options={options} write={to => void edit([changed(o, m.at, m.motion, { by: to })])} />
      <SceneNumber id="by-low" label={tr('moves.data.from')} value={+(m.motion.from ?? 0)} {...common} change={from => [changed(o, m.at, m.motion, { from })]} />
      <SceneNumber id="by-high" label={tr('moves.data.to')} value={+(m.motion.to ?? 0)} {...common} change={to => [changed(o, m.at, m.motion, { to })]} />
    </div>
  );
}

function ByTime({ o, a }: { o: Owner; a: CatalogAttribute }) {
  const m = movers(o, a)[0], s = scene();
  if (!m) return null;
  const c = scale(o, a), span = c.high - c.low;
  return (
    <div className="props">
      <ChoiceField id="by-how" label={tr('moves.how')} value={m.motion.kind} modified={false} onReset={() => {}} options={[{ value: 'wave', label: tr('moves.wave') }, { value: 'wander', label: tr('moves.wander') }]}
        write={kind => void edit([{ do: 'motionSet', id: mover(o), at: m.at, motion: { kind, property: m.motion.property, amplitude: m.motion.amplitude, period: m.motion.period } }])} />
      <SceneNumber id="by-amplitude" label={tr('moves.amplitude')} value={+(m.motion.amplitude ?? 0)} scale={{ ...c, low: 0, high: span / 2, min: 0, max: span }} change={amplitude => [changed(o, m.at, m.motion, { amplitude })]} />
      <SceneNumber id="by-period" label={tr('moves.period')} value={+(m.motion.period ?? 1)} scale={range(0.5, 30, 1, 1, tr('unit.seconds'), { min: 0.1, max: 600, bend: 2 })} change={period => [changed(o, m.at, m.motion, { period })]} />
      <BakeKeys what={s && wavesOf(s, trackRefOf(o, a))} name={tr(m.motion.kind === 'wave' ? 'moves.by_wave' : 'moves.by_wander')} />
    </div>
  );
}

// A setting of the theme: which (another of the same kind takes this value too), its name, and for a number how far
// it goes; followed by a drive, the values it comes to at the lowest and the highest of the setting.
// `alone`: the setting is not one of several the value may take.
export function ByUser({ o, a, alone = false }: { o: Owner; a: CatalogAttribute; alone?: boolean }) {
  const s = boundSetting(o, a);
  if (!s) return null;
  const put = (values: Partial<SceneSetting>): Edit[] => [{ do: 'setting', id: s.id, ...values }];
  const pick = !alone && <SettingPick o={o} a={a} s={s} />;
  const drive = movers(o, a).find(m => m.motion.kind === 'drive' && m.motion.by === '$' + s.id);
  if (drive) {
    const common = { scale: scale(o, a) };
    return (
      <div className="props">
        {pick}
        <SceneNumber id="by-low" label={tr('moves.user.at_min')} value={+(drive.motion.from ?? 0)} {...common} change={from => [changed(o, drive.at, drive.motion, { from })]} />
        <SceneNumber id="by-high" label={tr('moves.user.at_max')} value={+(drive.motion.to ?? 0)} {...common} change={to => [changed(o, drive.at, drive.motion, { to })]} />
      </div>
    );
  }
  const name = <Prop label={tr('moves.user.name')}><TextInput size="sm" label={tr('moves.user.name')} value={s.label} maxLength={40} onCommit={label => void edit(put({ label }))} /></Prop>;
  if (s.kind === 'color') {
    return (
      <div className="props">
        {pick}
        {name}
        <ColorField id="by-default" label={tr('moves.user.default')} value={s.default} modified={false} onReset={() => {}} write={(v, gesture) => void edit(put({ default: v }), gesture ? { gesture, live: true } : {})} />
      </div>
    );
  }
  const c = scale(o, a), value = +s.default, common = { scale: c }, low = s.min ?? c.low, high = s.max ?? c.high;
  return (
    <div className="props">
      {pick}
      {name}
      <SceneNumber id="by-min" label={tr('moves.user.min')} value={s.min ?? 0} {...common} change={min => put({ min, default: String(Math.max(min, value)) })} />
      <SceneNumber id="by-max" label={tr('moves.user.max')} value={s.max ?? 1} {...common} change={max => put({ max, default: String(Math.min(max, value)) })} />
      <SceneNumber id="by-default" label={tr('moves.user.default')} value={value} scale={{ ...c, low, high, min: low, max: high }} change={v => put({ default: String(v) })} />
    </div>
  );
}

// Which of the theme's settings of this kind the value takes. Another is put in its place here: as it is where its range
// suits the value, else, for a value that can be moved, by a drive from what the value is now to the far end of it.
function SettingPick({ o, a, s }: { o: Owner; a: CatalogAttribute; s: SceneSetting }) {
  const kind = a.type === 'color' ? 'color' : 'number';
  const others = (scene()?.settings ?? []).filter(x => x.kind === kind);
  if (others.length < 2) return null;
  const go = async (id: string) => {
    if (id === s.id) return;
    const place = placeOf(o, a), base = valueOf(o, a), away = unbound(o, a);
    const direct = await edit([...away, { do: 'settingPlace', id, ...place }], { quiet: a.moves && kind === 'number', step: bindStep(o, a) });
    if (direct.ok || !a.moves || kind !== 'number') return;
    const c = scale(o, a), to = +base <= (c.low + c.high) / 2 ? c.high : c.low;
    await edit([...away, { do: 'motionAdd', id: mover(o), motion: { kind: 'drive', property: property(o, a.name), by: '$' + id, from: +base, to } }], { step: bindStep(o, a) });
  };
  return <ChoiceField id="by-setting" label={tr('moves.user.which')} value={s.id} modified={false} onReset={() => {}} options={others.map(x => ({ value: x.id, label: x.label }))} write={id => void go(id)} />;
}
