// The horizon of the water effect that is selected, on the stage: a line to drag up and down, and two handles that
// tilt it. It moves with every frame, straight in the page, as the other marks do (SceneMarks.tsx). The arrow keys
// move a handle that has the focus.
import { useEffect, useLayoutEffect, useRef, type KeyboardEvent, type PointerEvent } from 'react';
import { t as tr, type Key } from '../i18n';
import type { SceneEffect, SceneLayer } from '../types';
import { gripsOf, heightAt, onStage, readHorizon, shifted, tilted, writeHorizon } from './horizon';
import { liveEdits } from './scene';
import { boxOf, dragValue, endNudge, onPlaces, type Size } from './scenepointer';
import { pointAt, within } from './scenesnap';
import { valueName } from './scenewords';

const SIDES: [0 | 1, Key][] = [[0, 'word.left'], [1, 'word.right']];
// How near the other's height a handle is drawn to it, in pixels.
const LEVEL = 5;

export function HorizonMarks({ layer, effect, name, value, width, height }: { layer: SceneLayer; effect: SceneEffect; name: string; value: string } & Size) {
  const root = useRef<HTMLDivElement>(null), horizon = readHorizon(value), label = valueName(effect.type, name);
  // Where the handles are along the line stays as it is while one is dragged or moved by keys.
  const held = useRef<[number, number] | null>(null), keys = useRef<{ live: ReturnType<typeof liveEdits>; now: string; timer: number } | null>(null);

  const draw = () => {
    const el = root.current, q = boxOf(layer.id, { width, height }, true);
    if (!el) return;
    el.style.display = q ? '' : 'none';
    if (!q) return;
    const grips = held.current ?? gripsOf(q, horizon, width, height), a = pointAt(q, 0, horizon[0]), b = pointAt(q, 1, horizon[1]);
    el.querySelectorAll('line').forEach(l => {
      for (const [k, n] of Object.entries({ x1: a.x, y1: a.y, x2: b.x, y2: b.y })) l.setAttribute(k, n.toFixed(1));
    });
    el.querySelectorAll<HTMLElement>('.handle').forEach((h, i) => {
      const p = onStage(pointAt(q, grips[i], heightAt(horizon, grips[i])), width, height);
      h.style.transform = `translate(${p.x.toFixed(1)}px, ${p.y.toFixed(1)}px)`;
    });
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);

  const endKeys = () => {
    const k = keys.current;
    keys.current = null;
    if (!k) return;
    clearTimeout(k.timer);
    held.current = null;
    k.live.end();
  };
  useEffect(() => endKeys, [effect.id]);

  const edits = (v: string | null) => [{ do: 'effectSet' as const, effect: effect.id, values: { [name]: v } }];
  // `which` is a handle, or null for the line itself.
  const press = (which: 0 | 1 | null) => (e: PointerEvent) => {
    const size = { width, height }, q = boxOf(layer.id, size, true), at = root.current?.getBoundingClientRect();
    if (e.button !== 0 || !q || !at) return;
    // The stage would pick what is under it.
    e.stopPropagation();
    endNudge();
    endKeys();
    const p = { x: e.clientX - at.left, y: e.clientY - at.top }, from = within(q, p), was = horizon, grips = gripsOf(q, was, width, height);
    const tall = Math.hypot(q[3].x - q[0].x, q[3].y - q[0].y) || 1;
    if (!from) return;
    held.current = grips;
    dragValue(p, e.nativeEvent, edits, effect.params[name] ?? null, (to, now) => {
      const by = within(q, to)!.y - from.y;
      return writeHorizon(which === null ? shifted(was, by) : tilted(was, grips, which, by, now.shiftKey ? Infinity : now.ctrlKey ? 0 : LEVEL / tall));
    }, () => {
      held.current = null;
      latest.current();
    });
  };
  // Steps in quick succession are one step to undo.
  const onKey = (e: KeyboardEvent, which: 0 | 1) => {
    const by = { ArrowUp: -1, ArrowDown: 1 }[e.key], q = boxOf(layer.id, { width, height }, true);
    if (!by || !q || e.ctrlKey || e.altKey || e.metaKey) return;
    e.preventDefault();
    e.stopPropagation();
    endNudge();
    held.current ??= gripsOf(q, horizon, width, height);
    const k = keys.current ??= { live: liveEdits(), now: value, timer: 0 };
    k.now = writeHorizon(tilted(readHorizon(k.now), held.current, which, by * (e.shiftKey ? 0.02 : 0.002)));
    k.live.step(edits(k.now));
    clearTimeout(k.timer);
    k.timer = window.setTimeout(endKeys, 600);
  };

  return (
    <div ref={root} className="horizon-marks">
      <svg aria-hidden="true">
        <line className="dark" /><line className="light" /><line className="grip" onPointerDown={press(null)} />
      </svg>
      {SIDES.map(([which, side]) => (
        <button key={which} type="button" className="handle point" aria-label={`${label} ${tr(side)}`} title={label} onPointerDown={press(which)} onKeyDown={e => onKey(e, which)} onBlur={endKeys} />
      ))}
    </div>
  );
}
