// One value of a layer of the project's picture, or of one of its effects, as a row of the panel's grid: the
// control the native side's catalogue asks for, and before it the mark that opens how the value changes
// (Moves): fixed, with the sound, over time, or left to whoever uses the theme.
import { useEffect, useRef, useState, type CSSProperties } from 'react';
import { Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
import { t as tr, type Key } from '../i18n';
import { useStore } from '../store';
import type { CatalogAttribute, SceneEffect, SceneLayer, SceneMotion, SceneSetting } from '../types';
import { cx, NumberInput, Segmented, TextInput } from '../ui/controls';
import { ChoiceField, ColorField, GradientField, Prop, ToggleField, type Scrub } from './fields';
import { clamp } from './geometry';
import { addedAs, edit, findLayer, liveEdits, motionsOf, scene, stageSound, unwritten, type Edit, type Values } from './scene';
import { effectLabel, layerName, scaleOf, valueDetail, valueName, wordName, type Scale } from './scenewords';

// Whose value it is: an effect's, a bone's, or the layer's own. `of` names it in scenewords.ts.
export interface Owner {
  layer: SceneLayer;
  effect?: SceneEffect;
  // "<layer>/<bone>"; `before` stands before the names of these values where it and what moves it says them.
  bone?: { id: string; name: string; values: Record<string, string>; motions: SceneMotion[]; before: string };
  of: string;
}
const written = (o: Owner) => o.bone?.values ?? o.effect?.params ?? o.layer.attributes;
const setting = (o: Owner, values: Values): Edit => {
  const b = o.bone;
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
// What a value is now, a setting's where that is what is written.
export function valueOf(o: Owner, a: CatalogAttribute): string {
  const raw = written(o)[a.name] ?? unwritten(a, o.bone ? {} : o.layer.attributes);
  return settingOf(raw)?.default ?? raw;
}

/* --- a number --- */
const PLACES = 1000;
// The slider runs over the part of the range one works in, unevenly where that helps (scenewords.ts scaleOf);
// what is typed may be anything the format takes. `change` is told whether it is a step of a drag.
export function SceneNumber({ id, label, detail, value, scale: c, modified = false, onReset, change }: {
  id: string;
  label: string;
  detail?: string;
  value: number;
  scale: Scale;
  modified?: boolean;
  onReset?: () => void;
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
    g.live.step(latest.current(g.last));
    g.live.end();
  };
  // Gone while it is held (another layer is picked by a key): what it came to stays.
  useEffect(() => end, []);
  const shown = held ?? value, unit = 10 ** -c.digits;
  // As it is shown, and back: to the last digit that is.
  const said = (v: number) => +(v * c.factor).toFixed(c.digits), meant = (d: number) => clamp(+(+d.toFixed(c.digits) / c.factor).toFixed(5), c.min, c.max);
  const place = clamp((shown - c.low) / (c.high - c.low || 1), 0, 1) ** (1 / c.bend);
  const move = (v: number) => {
    const next = clamp(v, c.low, c.high);
    if (next === shown) return;
    gesture.current ??= { live: liveEdits(), last: next };
    gesture.current.last = next;
    setHeld(next);
    gesture.current.live.step(change(next, true));
  };
  // Dragged by its label: a step of its last digit for each pixel the pointer goes, ten with Shift; one at the end.
  const from = useRef(0);
  const scrub: Scrub = {
    start: () => { from.current = said(shown); },
    by: (pixels, faster) => move(meant(from.current + Math.round(pixels) * unit * (faster ? 10 : 1))),
    end,
  };
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} scrub={scrub} summary={`${said(shown).toFixed(c.digits)}${c.unit ? ' ' + c.unit : ''}`}>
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
          setHeld(meant(typed));
          edit(change(meant(typed)));
        }} />
    </Prop>
  );
}
// One whose range is here rather than in the catalogue.
export const range = (low: number, high: number, factor: number, digits: number, unit: string, more: Partial<Scale> = {}): Scale => ({ low, high, min: low, max: high, factor, digits, unit, bend: 1, ...more });

/* --- a range --- */
// What each particle picks its own value from: two thumbs on one slider, and the numbers they stand at. `value` is
// the range as the format writes it, "from to"; `change` is told whether it is a step of a drag.
export function SceneRange({ id, label, detail, value, scale: c, modified = false, onReset, change }: {
  id: string;
  label: string;
  detail?: string;
  value: string;
  scale: Scale;
  modified?: boolean;
  onReset?: () => void;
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
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} summary={summary} top>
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
export function SceneField({ o, a }: { o: Owner; a: CatalogAttribute }) {
  const raw = written(o)[a.name], value = valueOf(o, a), label = valueName(o.of, a.name), detail = valueDetail(o.of, a.name);
  const id = `sc-${o.bone?.id ?? o.effect?.id ?? o.layer.id}-${a.name}`;
  const set = (v: string | number | boolean | null) => [setting(o, { [a.name]: v })];
  const reset = { modified: raw !== undefined && !raw.startsWith('$'), onReset: () => void edit(set(null)) };
  const write = (v: string | number | boolean, gesture?: number) => void edit(set(v), gesture ? { gesture, live: true } : {});
  const said = movedBy(o, a);
  const mark = a.type === 'number' || a.type === 'integer' || a.type === 'color' ? <Moves o={o} a={a} /> : <span />;
  // What moves it by itself leaves nothing to set here: the row says what does, and opens it.
  if (said?.whole) {
    return <>{mark}<Prop label={label} detail={detail} summary={said.text}><Moves o={o} a={a} says={said.text} /></Prop></>;
  }
  if (a.type === 'number' || a.type === 'integer') {
    return <>{mark}<SceneNumber id={id} label={label} detail={detail} value={+value} scale={scale(o, a)} {...reset} change={v => set(v)} /></>;
  }
  if (a.type === 'color') return <>{mark}<ColorField id={id} label={label} detail={detail} value={value || '#FFFFFF'} {...reset} write={write} /></>;
  if (a.type === 'enum') return <>{mark}<ChoiceField id={id} label={label} detail={detail} value={value} {...reset} options={(a.words ?? []).map(w => ({ value: w, label: wordName(a, w) }))} write={v => write(v)} /></>;
  if (a.type === 'bool') return <ToggleField id={id} label={label} detail={detail} value={value === 'true'} {...reset} write={v => write(v)} />;
  // Particles' pairs are what each particle picks its own value from.
  if (a.type === 'pair' && o.of === 'particles') return <>{mark}<SceneRange id={id} label={label} detail={detail} value={value} scale={{ ...scale(o, a), bend: 1 }} {...reset} change={v => set(v)} /></>;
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

/* --- how a value changes --- */
const SOUNDS: [string, Key][] = [['audio.level', 'moves.sound.level'], ['audio.bass', 'moves.sound.bass'], ['audio.mid', 'moves.sound.mid'], ['audio.treble', 'moves.sound.treble']];
type Mode = 'fixed' | 'sound' | 'time' | 'user' | 'other';

const movers = (o: Owner, a: CatalogAttribute) => motionsOf(o.bone?.motions ?? o.layer.motions, property(o, a.name));
function modeOf(o: Owner, a: CatalogAttribute): Mode {
  if (settingOf(written(o)[a.name] ?? '')) return 'user';
  const all = movers(o, a).map(m => m.motion);
  const sets = all.find(m => m.kind === 'drive' || m.kind === 'keys');
  if (sets) return SOUNDS.some(([by]) => by === sets.by) ? 'sound' : 'other';
  return all.length ? 'time' : 'fixed';
}
// What changes it, in words; `whole` where nothing of the value itself is left to set.
function movedBy(o: Owner, a: CatalogAttribute): { text: string; whole: boolean } | null {
  switch (modeOf(o, a)) {
    case 'user': return { text: tr('moves.by_user'), whole: true };
    case 'time': return { text: tr(movers(o, a)[0].motion.kind === 'wave' ? 'moves.by_wave' : 'moves.by_wander'), whole: false };
    case 'sound': case 'other': {
      const by = movers(o, a).find(m => m.motion.kind === 'drive' || m.motion.kind === 'keys')!.motion;
      const sound = SOUNDS.find(([name]) => name === by.by);
      return { text: sound ? tr('moves.by_sound', { what: tr(sound[1]) }) : by.kind === 'keys' ? tr('moves.by_keys') : tr('moves.by_data', { what: by.by ?? '' }), whole: true };
    }
    default: return null;
  }
}

// Takes away what changes a value now, so that it is fixed again at what it is written as.
function still(o: Owner, a: CatalogAttribute): Edit[] {
  const s = settingOf(written(o)[a.name] ?? '');
  return [...movers(o, a).map(m => m.at).sort((x, y) => y - x).map(at => ({ do: 'motionRemove', id: mover(o), at })), ...(s ? [{ do: 'settingRemove', id: s.id }] : [])];
}

function Moves({ o, a, says }: { o: Owner; a: CatalogAttribute; says?: string }) {
  useStore();
  const mode = modeOf(o, a), name = valueName(o.of, a.name), said = movedBy(o, a);
  return (
    <Popover positioning={{ position: 'before', align: 'top', offset: 12 }} trapFocus>
      <PopoverTrigger disableButtonEnhancement>
        {says ? <button type="button" className="moved-by">{says}</button> : (
          <button type="button" className={cx('moves', mode !== 'fixed' && 'on')} aria-label={tr('moves.open', { name })} title={said?.text ?? tr('moves.open', { name })}>
            <i aria-hidden="true" />
          </button>
        )}
      </PopoverTrigger>
      <PopoverSurface className="pop moves-pop" aria-label={tr('moves.open', { name })}><MovesPanel o={o} a={a} /></PopoverSurface>
    </Popover>
  );
}

function MovesPanel({ o: was, a }: { o: Owner; a: CatalogAttribute }) {
  useStore();
  // The layer and the effect as they are now: the popover stays while they change.
  const o = was, mode = modeOf(o, a), number = a.type !== 'color', value = valueOf(o, a), name = valueName(o.of, a.name);
  const c = scale(o, a), { low, high } = c, span = high - low, fine = (v: number) => +(+(v * c.factor).toFixed(c.digits) / c.factor).toFixed(5);
  const go = (to: string) => {
    if (to === mode) return;
    const base = +value, edits = still(o, a), property_ = property(o, a.name);
    if (to === 'sound') {
      // From what it is now to a fifth of its slider farther, or down where there is no room.
      const at = clamp((base - low) / span, 0, 1) ** (1 / c.bend), far = fine(low + span * (at <= 0.75 ? Math.min(1, at + 0.2) : at - 0.3) ** c.bend);
      edits.push({ do: 'motionAdd', id: mover(o), motion: { kind: 'drive', property: property_, by: 'audio.bass', from: base, to: far } });
    } else if (to === 'time') {
      // As much either way as there is room for, within reason.
      const room = Math.min(base - low, high - base) / 2;
      edits.push({ do: 'motionAdd', id: mover(o), motion: { kind: 'wave', property: property_, amplitude: Math.max(1 / c.factor / 10 ** c.digits, fine(Math.min(room > 0 ? room : span / 8, span / 4))), period: 6 } });
    } else if (to === 'user') {
      edits.push({ do: 'setting', kind: number ? 'number' : 'color', label: `${o.bone?.name ?? (o.effect ? effectLabel(o.layer, o.effect) : layerName(o.layer))} · ${name}`, default: value, on: o.bone?.id ?? o.effect?.id ?? o.layer.id, name: (o.bone?.before ?? '') + a.name,
        // The whole of its slider, or where that runs unevenly, as theirs does not, what leaves it near the middle.
        ...(number ? { min: Math.min(low, base), max: Math.max(c.bend > 1 ? fine(low + (base - low) * 2.5) : high, base), step: +(1 / c.factor / 10 ** c.digits).toFixed(6) } : {}) });
    }
    if (edits.length) edit(edits);
  };
  const options = [
    { value: 'fixed', label: tr('moves.fixed') },
    ...(number && a.moves ? [{ value: 'sound', label: tr('moves.sound') }, { value: 'time', label: tr('moves.time') }] : []),
    { value: 'user', label: tr('moves.user') },
  ];
  return (
    <>
      <h3>{name}</h3>
      <Segmented label={tr('moves.open', { name })} options={options} value={mode} onChange={go} />
      {mode === 'sound' && <BySound o={o} a={a} />}
      {mode === 'time' && <ByTime o={o} a={a} />}
      {mode === 'user' && <ByUser o={o} a={a} />}
      {mode === 'other' && <p className="inote">{movedBy(o, a)?.text}</p>}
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

function ByTime({ o, a }: { o: Owner; a: CatalogAttribute }) {
  const m = movers(o, a)[0];
  if (!m) return null;
  const c = scale(o, a), span = c.high - c.low;
  return (
    <div className="props">
      <ChoiceField id="by-how" label={tr('moves.how')} value={m.motion.kind} modified={false} onReset={() => {}} options={[{ value: 'wave', label: tr('moves.wave') }, { value: 'wander', label: tr('moves.wander') }]}
        write={kind => void edit([{ do: 'motionSet', id: mover(o), at: m.at, motion: { kind, property: m.motion.property, amplitude: m.motion.amplitude, period: m.motion.period } }])} />
      <SceneNumber id="by-amplitude" label={tr('moves.amplitude')} value={+(m.motion.amplitude ?? 0)} scale={{ ...c, low: 0, high: span / 2, min: 0, max: span }} change={amplitude => [changed(o, m.at, m.motion, { amplitude })]} />
      <SceneNumber id="by-period" label={tr('moves.period')} value={+(m.motion.period ?? 1)} scale={range(0.5, 30, 1, 1, tr('unit.seconds'), { min: 0.1, max: 600, bend: 2 })} change={period => [changed(o, m.at, m.motion, { period })]} />
    </div>
  );
}

// A setting of the theme: its name, and for a number how far it goes.
function ByUser({ o, a }: { o: Owner; a: CatalogAttribute }) {
  const s = settingOf(written(o)[a.name] ?? '');
  if (!s) return null;
  const put = (values: Partial<SceneSetting>): Edit[] => [{ do: 'setting', ...s, ...values }];
  if (s.kind === 'color') {
    return (
      <div className="props">
        <Prop label={tr('moves.user.name')}><TextInput size="sm" label={tr('moves.user.name')} value={s.label} maxLength={64} onCommit={label => void edit(put({ label }))} /></Prop>
        <ColorField id="by-default" label={tr('moves.user.default')} value={s.default} modified={false} onReset={() => {}} write={(v, gesture) => void edit(put({ default: v }), gesture ? { gesture, live: true } : {})} />
      </div>
    );
  }
  const c = scale(o, a), value = +s.default, common = { scale: c }, low = s.min ?? c.low, high = s.max ?? c.high;
  return (
    <div className="props">
      <Prop label={tr('moves.user.name')}><TextInput size="sm" label={tr('moves.user.name')} value={s.label} maxLength={64} onCommit={label => void edit(put({ label }))} /></Prop>
      <SceneNumber id="by-min" label={tr('moves.user.min')} value={s.min ?? 0} {...common} change={min => put({ min, default: String(Math.max(min, value)) })} />
      <SceneNumber id="by-max" label={tr('moves.user.max')} value={s.max ?? 1} {...common} change={max => put({ max, default: String(Math.min(max, value)) })} />
      <SceneNumber id="by-default" label={tr('moves.user.default')} value={value} scale={{ ...c, low, high, min: low, max: high }} change={v => put({ default: String(v) })} />
    </div>
  );
}
