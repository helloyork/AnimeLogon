// A particle emitter's curves over a life (`<over-life>`): for its size, its opacity and its colour, each switched on
// in its own row, what a particle's value is multiplied by from its birth (0) to its end (1). Each is drawn and edited
// in the curve editor (CurveCanvas.tsx), its keys at a part of a life, a colour's channels each a curve of its own;
// any change writes the whole curve again (`lifeSet`), and a drag is one step to undo.
import { Add16Regular } from '@fluentui/react-icons';
import { useRef, useState } from 'react';
import { t as tr } from '../i18n';
import type { SceneLayer, SceneLifeKey } from '../types';
import { Button } from '../ui/controls';
import { applied, shapeText, type Bezier, type CurveOp, type Handles, type Picked } from './curves';
import { CURVE_COLOURS, CurveCanvas, KeyFields, keptPicks, type Curve, type CurveHost, type Reveal } from './CurveCanvas';
import { ToggleField } from './fields';
import { edit, theCatalog, type Edit } from './scene';
import { keyOf, keysAt, shiftRoom, written, type Key } from './sheet';
import type { Ease } from './tracks';

const LIVES = ['size', 'opacity', 'color'] as const;
type Life = (typeof LIVES)[number];
// The most each multiplies by, as the format takes it.
const MOST: Record<Life, number> = { size: 100, opacity: 1, color: 1 };
const ONE_LIFE = [{ start: 0, end: 1, back: false, n: 0 }];

export function Lives({ layer }: { layer: SceneLayer }) {
  return <>{LIVES.map((p, n) => <LifeCurve key={p} layer={layer} p={p} colour={CURVE_COLOURS[n]} />)}</>;
}

const hex2 = (n: number) => Math.round(Math.min(255, Math.max(0, n))).toString(16).padStart(2, '0').toUpperCase();
const channels = (c: string) => [1, 3, 5, 7].map(i => (c.length > i + 1 ? parseInt(c.slice(i, i + 2), 16) : 255));
// What a curve starts as: where the older value at the end of a life would take them, or the same all their life.
function firstKeys(layer: SceneLayer, p: Life): SceneLifeKey[] {
  const at = layer.attributes, end = at[p + '-end'];
  if (p === 'color') {
    const from = channels(at.color?.startsWith('#') ? at.color : '#FFFFFF'), to = end?.startsWith('#') ? channels(end) : from;
    const last = '#' + to.map((v, i) => hex2(from[i] ? (Math.min(v, from[i]) / from[i]) * 255 : 255)).join('');
    return [{ at: '0', value: '#FFFFFF' }, { at: '1', value: last.endsWith('FF') ? last.slice(0, 7) : last }];
  }
  const was = p === 'size' ? +(at.size ?? NaN) : 1, last = end !== undefined && !end.startsWith('$') && was > 0 ? +end / was : 1;
  return [{ at: '0', value: '1' }, { at: '1', value: String(+Math.max(0, Math.min(MOST[p], last)).toFixed(3)) }];
}
// Keys as the curve editor takes them, and back as the format writes them: times within a life, values within what
// the format takes, eases as they are.
const asKeys = (keys: SceneLifeKey[]): Key[] => keys.map(k => keyOf(k));
function asLife(keys: Key[], p: Life): SceneLifeKey[] {
  return keys.map(k => ({
    at: String(+Math.min(1, Math.max(0, k.at)).toFixed(4)),
    value: p === 'color' ? written(k.v, '#FFFFFF') : String(+Math.min(MOST[p], Math.max(0, k.v[0] ?? 0)).toFixed(4)),
    ...(k.ease && k.ease !== 'linear' ? { ease: k.ease } : {}),
    ...(k.ease === 'bezier' ? shapeText(k.handles ? { handles: k.handles as Handles } : { bezier: [0.25, 0.1, 0.25, 1].map((or, n) => k.bezier[n] ?? or) as Bezier }) : {}),
  }));
}

function LifeCurve({ layer, p, colour }: { layer: SceneLayer; p: Life; colour: string }) {
  const keys = layer.life?.[p] ?? [], most = theCatalog()?.most.lifeKeys ?? 32, id = `life-${layer.id}-${p}`;
  const [picked, setPicked] = useState<Picked>(new Map()), reveal = useRef<Reveal>(null);
  const put = (list: SceneLifeKey[]) => edit([{ do: 'lifeSet', id: layer.id, property: p, keys: list }]);
  const curve: Curve = {
    id: p, colour, colours: p === 'color', like: keys[0]?.value ?? '1', keys: asKeys(keys), length: 1,
    passes: () => ONE_LIFE, hold: t => (t < 0.5 ? 0 : 1),
  };
  const host: CurveHost = {
    edits: (_op: CurveOp, _before, a): Edit[] => {
      const after = a.after.get(p);
      // A curve keeps at least one key; switched off, it goes.
      return after?.length ? [{ do: 'lifeSet', id: layer.id, property: p, keys: asLife(after, p) }] : [];
    },
    room: (sel, list) => shiftRoom([...sel].map(([, at]) => ({ at, length: list[0]?.length ?? 1 }))),
    snap: t => Math.round(t * 100) / 100,
    step: 0.01,
    settled: (op, ok) => {
      if (!ok) return;
      if (op.kind === 'move') setPicked(new Map([...op.picked].map(([k, at]) => [k, at.map(a => +Math.min(1, Math.max(0, a + op.by)).toFixed(4))])));
      else if (op.kind === 'add') setPicked(new Map([[p, [op.at]]]));
    },
  };
  // What is picked follows the keys that are there now (a key taken away, a curve written again).
  const shown = keptPicks(picked, [curve], (_, a) => a);
  // Another key where the keys are farthest apart, on the curve as it goes there.
  const add = () => {
    const ats = curve.keys.map(k => k.at), gaps = [ats[0], ...ats.slice(1).map((a, i) => a - ats[i]), 1 - ats[ats.length - 1]];
    const g = gaps.indexOf(Math.max(...gaps));
    const at = +(g === 0 ? ats[0] / 2 : g === ats.length ? (ats[ats.length - 1] + 1) / 2 : (ats[g - 1] + ats[g]) / 2).toFixed(3);
    const like = curve.keys.every(k => k.ease === 'auto') ? 'auto' : curve.keys[Math.max(0, g - 1)].ease;
    const list = applied([curve], { kind: 'add', id: p, at, v: keysAt(curve.keys, at), ease: like as Ease }).after.get(p)!;
    void put(asLife(list, p)).then(a => { if (a.ok) setPicked(new Map([[p, [at]]])); });
  };
  return (
    <div className="life">
      <div className="props scene-props">
        <span /><ToggleField id={id} label={tr(`scene.life.${p}`)} value={keys.length > 0} write={on => { setPicked(new Map()); void put(on ? firstKeys(layer, p) : []); }} />
      </div>
      {keys.length > 0 && (
        <div className="life-curve">
          <CurveCanvas curves={[curve]} reveal={reveal} picked={shown} onPick={setPicked} view={{ from: 0, span: 1 }} pad={10} host={host} wheel="page" label={tr(`scene.life.${p}`)} />
          <KeyFields curves={[curve]} picked={shown} host={host} reveal={reveal} time="part" />
          <div className="life-curve-tools">
            <Button size="sm" icon={<Add16Regular />} disabled={keys.length >= most} onClick={add}>{tr('scene.life.add')}</Button>
          </div>
        </div>
      )}
    </div>
  );
}
