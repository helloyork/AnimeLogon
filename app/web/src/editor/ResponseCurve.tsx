// What a value that follows an input (the sound, data, a setting of the theme) comes to along it, as a curve: in the
// popover of what the value is bound to (scenefields.tsx BindPanel), and in the one the timeline opens on its bar
// (TrackBinding.tsx). response.ts is its model and CurveCanvas.tsx what draws it, as it draws the curves over time.
//
// Across is the input in what it is counted in, its points marked along the bottom; up is the value as the panel shows it.
// A line over the curve says where the input is in the stage's newest frame and what the value is there. Dragged by its
// head or along the bottom, or with the row under the curve, it puts the input somewhere for the stage to be drawn as if it
// were there (heldinput.ts): until it is let go of there, or the curve is closed. It is no part of the project.
import { Add16Regular, ArrowCounterclockwise16Regular } from '@fluentui/react-icons';
import { useEffect, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import { t as tr } from '../i18n';
import type { ProjectScene, SceneMotion } from '../types';
import { IconButton, Select } from '../ui/controls';
import { dataInputs, isSound, SOUND_INPUTS } from './binding';
import { inputText, readInput } from './clipview';
import type { CurveOp, Picked } from './curves';
import { CURVE_COLOURS, CurveCanvas, EASES, KeyFields, keptPicks, movedPicks, TextValue, type Curve, type CurveHost, type InputNow, type Reveal } from './CurveCanvas';
import { ChoiceField, Prop } from './fields';
import { decimals } from './geometry';
import { holdInput, inputWatched, onInput, unwatchInput, useInputWatched, watchInput } from './heldinput';
import { inputName } from './keyframes';
import { emptiest, followedBy, inputAt, landing, marksOf, placeOf, responseOf, responseWritten, settledKeys, type Response, type ResponseKey } from './response';
import { edit, scene, stageSound, theCatalog, type Edit } from './scene';
import { range, SceneNumber } from './scenefields';
import { keysAt, shiftRoom } from './sheet';
import { effectBy } from './steps';
import { shownOf } from './trackvalue';
import type { Ease } from './tracks';

// The motion that follows the input: the `at`-th of the holder `id`, as the native side names that.
export interface Follower { id: string; at: number; motion: SceneMotion }
// How its value is shown, and what it may be as it is written.
export interface ShownAs { factor: number; digits: number; unit: string; min: number; max: number }
interface Drawn extends Curve { response: Response }

const ONE = [{ start: 0, end: 1, back: false, n: 0 }], CURVE = 'response';
// How smoothly the sound is followed where that is not written.
const SMOOTHING = 0.5;
// The room at either side, which the numbers of the values take at the left.
const PAD = 26;
// As near to where a key was as this, in pixels, it stays there while it is dragged up or down.
const HOLDS = 4;

const put = ({ id, at }: Follower, motion: SceneMotion): Edit => ({ do: 'motionSet', id, at, motion });

// `pick` is the row that chooses the input, where that is not one of its kind alone.
export function ResponseCurve({ of, shown, pick }: { of: Follower; shown: ShownAs; pick?: ReactNode }) {
  const { motion } = of, by = motion.by ?? '', sound = isSound(by), smoothing = sound ? +(motion.smoothing ?? SMOOTHING) : 0;
  const [picked, setPicked] = useState<Picked>(new Map()), reveal = useRef<Reveal>(null);
  useEffect(() => { watchInput(by, smoothing); }, [by, smoothing]);
  useEffect(() => unwatchInput, []);
  // While this is open and nothing plays, the stage moves as if something did.
  useEffect(() => {
    stageSound.sample = sound;
    return () => { stageSound.sample = false; };
  }, [sound]);
  const s = scene();
  if (!s) return null;
  const r = responseOf(motion, s, shown.factor), view = viewOfInput(by, s), { step, snap } = landing(r, s);
  const curve: Drawn = {
    id: CURVE, colour: CURVE_COLOURS[0], like: '0', keys: r.keys, length: 1, passes: () => ONE, hold: t => (t < 0.5 ? 0 : 1),
    unit: shown.unit, digits: shown.digits, factor: shown.factor, response: r,
  };
  const value = (v: number) => `${v.toFixed(shown.digits)}${shown.unit ? (shown.unit.length === 1 ? shown.unit : ' ' + shown.unit) : ''}`;
  // Where the input is, as a place across this curve.
  const now: InputNow = {
    at: () => {
      const w = inputWatched(), is = w?.by === by ? w.held ?? w.now : null;
      return is === null ? null : Math.min(1, Math.max(0, placeOf(r, is)));
    },
    said: (at, v) => `${view.text(inputAt(r, at))} → ${value(v)}`,
    take: at => holdInput(near(inputAt(r, snap(at)))),
    on: onInput,
  };
  const host: CurveHost = {
    edits: (op: CurveOp, before, a): Edit[] => {
      // Reckoned from the curve as it was when the change began.
      const from = (before[0] as Drawn).response, after = a.after.get(CURVE) as ResponseKey[] | undefined;
      return after?.length ? [put(of, responseWritten(from, settledKeys(from, op, after, shown.digits), s, { low: shown.min, high: shown.max }))] : [];
    },
    room: sel => shiftRoom([...sel].map(([, at]) => ({ at, length: 1 }))),
    snap,
    land: (t, { pixels, free, picked }) => {
      const own = free ? undefined : [...picked.values()].flat().find(at => Math.abs(at - t) * pixels <= HOLDS);
      return { t: own ?? (free ? t : snap(t)), on: null };
    },
    step,
    marks: pixels => marksOf(r, pixels).map(at => ({ at: placeOf(r, at), text: view.text(at) })),
    now,
    settled: (op, ok) => { if (ok && op.kind === 'move') setPicked(movedPicks(op, [curve])); },
  };
  const chosen = keptPicks(picked, [curve]), make = (op: CurveOp, keys: ResponseKey[]) => edit(host.edits(op, [curve], { after: new Map([[CURVE, keys]]), shapes: [] }));
  // Another key where they are farthest apart, on the curve as it goes there.
  const add = () => {
    const at = snap(emptiest(r.keys)), ease: Ease = 'auto', key: ResponseKey = { at, v: keysAt(r.keys, at), ease, bezier: [] };
    if (r.keys.some(k => Math.abs(k.at - at) < step / 2)) return;
    void make({ kind: 'add', id: CURVE, at, v: key.v, ease }, [...r.keys, key].sort((x, y) => x.at - y.at)).then(a => { if (a.ok) setPicked(new Map([[CURVE, [at]]])); });
  };
  return (
    <div className="props response">
      {pick ?? <InputChoice of={of} s={s} />}
      <div className="life-curve">
        <CurveCanvas curves={[curve]} reveal={reveal} picked={chosen} onPick={setPicked} view={{ from: 0, span: 1 }} pad={PAD} host={host} wheel="page" label={tr('moves.curve')} />
        <KeyFields curves={[curve]} picked={chosen} host={host} reveal={reveal} sides={false} time={{ label: tr('moves.input'), text: at => view.text(inputAt(r, at)), read: text => { const v = view.read(text); return v === null ? null : placeOf(r, v); } }}>
          <KeyEase keys={r.keys} picked={chosen.get(CURVE) ?? []} write={(ease, at) => void make({ kind: 'ease', changes: at.map(a => ({ id: CURVE, at: a, ease })) },
            r.keys.map(k => { const { handles: _, ...rest } = k; return at.includes(k.at) ? { ...rest, ease, bezier: [] } : k; }))} />
          <IconButton size="sm" className="key-add" label={tr('scene.life.add')} icon={<Add16Regular />} disabled={r.keys.length >= (theCatalog()?.most.keys ?? 128)} onClick={add} />
        </KeyFields>
      </div>
      {sound && (
        <SceneNumber id="by-smoothing" label={tr('moves.smoothing')} value={smoothing} scale={range(0, 1, 100, 0, '%')} change={v => [put(of, { ...motion, smoothing: String(v) })]} />
      )}
      <HeldInput by={by} r={r} view={view} step={step} />
    </div>
  );
}
const near = (v: number) => +v.toFixed(6);

// How the curve goes on from the keys picked, as the curve's own menu has it too; after the last key it goes nowhere.
function KeyEase({ keys, picked, write }: { keys: ResponseKey[]; picked: number[]; write: (ease: Ease, at: number[]) => void }) {
  const at = keys.slice(0, -1).filter(k => picked.some(a => Math.abs(a - k.at) < 1e-9)), eases = new Set(at.map(k => k.ease)), one = eases.size === 1 ? [...eases][0] : '';
  return (
    <span className="curve-field key-ease" title={tr('curves.ease')}>
      <Select size="sm" label={tr('curves.ease')} disabled={!at.length} value={one} onChange={v => { if (v !== 'bezier') write(v as Ease, at.map(k => k.at)); }}
        options={[...EASES.map(([value, words]) => ({ value: value as string, label: tr(words) })), ...(one === 'bezier' ? [{ value: 'bezier', label: tr('keys.ease.bezier') }] : []), ...(one ? [] : [{ value: '', label: '' }])]} />
    </span>
  );
}

/* --- the input --- */
// How a setting's number is said: as it is where the setting is a value itself, else as its steps are.
interface InputView { text: (v: number) => string; read: (text: string) => number | null }
function viewOfInput(by: string, s: ProjectScene): InputView {
  const set = by.startsWith('$') ? s.settings?.find(x => x.id === by.slice(1)) : undefined;
  if (!set) return { text: v => inputText(by, v), read: t => readInput(by, t) };
  const place = set.places?.find(p => p.how === 'value'), effect = place && effectBy(place.on);
  // A step as long as the whole of it is the format's, where none is written.
  const step = set.step && set.step < ((set.max ?? 1) - (set.min ?? 0)) / 2 ? set.step : 0.01;
  const { factor, digits, unit } = place ? shownOf(effect ? { id: effect.layer.id, property: `${place.on}.${place.name}` } : { id: place.on, property: place.name }, s) : { factor: 1, digits: decimals(step), unit: '' };
  return {
    text: v => `${+(v * factor).toFixed(digits)}${unit ? (unit.length === 1 ? unit : ' ' + unit) : ''}`,
    read: t => {
      const n = parseFloat(t.trim().replace(/[，,]/g, '.'));
      return Number.isFinite(n) ? n / factor : null;
    },
  };
}

// Another input of the same kind: the curve stays as it is, along that.
function InputChoice({ of, s }: { of: Follower; s: ProjectScene }) {
  const by = of.motion.by ?? '', sound = isSound(by), set = by.startsWith('$');
  const inputs = sound ? SOUND_INPUTS : set ? (s.settings ?? []).filter(x => x.kind === 'number').map(x => '$' + x.id) : dataInputs(theCatalog()?.data ?? []);
  return (
    <ChoiceField id="by-input" label={tr(sound ? 'moves.sound.what' : set ? 'moves.user.which' : 'moves.data.what')} value={by} modified={false} onReset={() => {}}
      options={[...(inputs.includes(by) ? [] : [by]), ...inputs].map(value => ({ value, label: inputName(value, s) }))} write={to => void edit([put(of, followedBy(of.motion, to, s))])} />
  );
}

// Where the input is, and the same put by hand; the button lets go of it.
function HeldInput({ by, r, view, step }: { by: string; r: Response; view: InputView; step: number }) {
  const w = useInputWatched(), mine = w?.by === by ? w : null, is = mine ? mine.held ?? mine.now : null, held = mine?.held != null;
  const at = is === null ? 0 : Math.min(1, Math.max(0, placeOf(r, is))), name = tr('exposed.try.value'), steps = Math.round(1 / step);
  return (
    <Prop id="by-held" label={name} modified={held}>
      <input type="range" className="slider" id="by-held" aria-label={name} aria-valuetext={is === null ? '' : view.text(is)} min={0} max={steps} step={1} value={Math.round(at * steps)} style={{ '--f': String(at) } as CSSProperties}
        onChange={e => holdInput(near(inputAt(r, +e.currentTarget.value / steps)))} />
      <TextValue value={is === null ? '' : view.text(is)} label={name} onCommit={text => { const v = view.read(text); if (v !== null) holdInput(Math.min(r.high, Math.max(r.low, v))); }} />
      <IconButton size="sm" label={tr('moves.input.release')} icon={<ArrowCounterclockwise16Regular />} disabled={!held} onClick={() => holdInput(null)} />
    </Prop>
  );
}
