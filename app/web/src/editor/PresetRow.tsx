// A row of presets over the values they set (presets.ts). Each is a thumbnail of what it does; pointed at, it is
// shown on the stage, with the author's own picture, and put back when the pointer leaves the row; clicked, it is
// set, as one step to undo. The rows of the values it sets light up while it is pointed at, and once more when it is
// chosen: a preset is where those values start, to be changed from there.
import { useEffect, useRef, useState, useSyncExternalStore, type KeyboardEvent } from 'react';
import { t as tr } from '../i18n';
import { cx } from '../ui/controls';
import { keepDrawing } from './presetlook';
import { presetAt, type Look } from './presets';
import { edit, liveEdits, type Edit, type Values } from './scene';

/* --- the values lit up --- */
export type Lit = 'hover' | 'chosen';
let lit: { owner: string; names: string[]; how: Lit } | null = null;
const told = new Set<() => void>();
function light(next: typeof lit) {
  lit = next;
  told.forEach(f => f());
}
const listen = (f: () => void) => {
  told.add(f);
  return () => { told.delete(f); };
};
// Whether a value of `owner` (an effect's, a bone's or a layer's id) is lit, and why.
export function useLit(owner: string, name: string): Lit | undefined {
  const now = useSyncExternalStore(listen, () => lit);
  return now && now.owner === owner && now.names.includes(name) ? now.how : undefined;
}
// As long as it takes the light to go (scene.css .lit-chosen).
const CHOSEN_MS = 1600;
function lightChosen(owner: string, names: string[]) {
  light(null);
  // A frame without it, so that it lights up again when the same are chosen again.
  requestAnimationFrame(() => {
    const now = { owner, names, how: 'chosen' as const };
    light(now);
    setTimeout(() => { if (lit === now) light(null); }, CHOSEN_MS);
  });
}

/* --- the row --- */
function Tile({ look, on, label, tab, choose, point, keys }: { look: Look; on: boolean; label: string; tab: boolean; choose: () => void; point: () => void; keys: (e: KeyboardEvent) => void }) {
  const canvas = useRef<HTMLCanvasElement>(null), drawn = JSON.stringify(look);
  useEffect(() => (canvas.current ? keepDrawing(canvas.current, look) : undefined), [drawn]);
  return (
    <button type="button" role="radio" className={cx('ptile', on && 'on')} aria-checked={on} aria-label={label} tabIndex={tab ? 0 : -1}
      onPointerEnter={point} onClick={choose} onKeyDown={keys}>
      <canvas ref={canvas} aria-hidden="true" />
    </button>
  );
}

export function PresetRow({ owner, presets, look, has, edits, said }: {
  owner: string;
  presets: Values[];
  look: (v: Values) => Look;
  has: (name: string) => string;   // what a value is now, as a preset writes it
  edits: (v: Values) => Edit[];    // what sets a preset's values
  said: (v: Values) => string;     // its values in words, for whoever cannot see the thumbnail
}) {
  const at = presetAt(presets, has), names = Object.keys(presets[0] ?? {});
  // While one is pointed at, what was chosen before it stays marked.
  const live = useRef<ReturnType<typeof liveEdits> | null>(null), [before, setBefore] = useState<number | null>(null);
  const point = (i: number) => {
    if (!live.current) {
      live.current = liveEdits();
      setBefore(at);
    }
    live.current.step(edits(presets[i]));
    light({ owner, names, how: 'hover' });
  };
  const leave = () => {
    live.current?.cancel();
    live.current = null;
    setBefore(null);
    if (lit?.how === 'hover') light(null);
  };
  const choose = (i: number) => {
    const shown = live.current;
    live.current = null;
    setBefore(null);
    if (shown) {
      shown.step(edits(presets[i]));
      void shown.end();
    } else void edit(edits(presets[i]));
    lightChosen(owner, names);
  };
  // Gone while one is pointed at (another layer is picked by a key): what was there is put back.
  useEffect(() => () => {
    live.current?.cancel();
    if (lit?.how === 'hover') light(null);
  }, []);
  const marked = before ?? at;
  const keys = (e: KeyboardEvent) => {
    const by = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 }[e.key];
    if (!by) return;
    e.preventDefault();
    const next = (Math.max(0, marked) + by + presets.length) % presets.length;
    choose(next);
    ((e.currentTarget.parentElement?.children[next]) as HTMLElement | undefined)?.focus();
  };
  return (
    <div className="presets" role="radiogroup" aria-label={tr('scene.preset')} onPointerLeave={leave}>
      {presets.map((v, i) => <Tile key={i} look={look(v)} on={i === marked} label={said(v)} tab={i === Math.max(0, marked)} choose={() => choose(i)} point={() => point(i)} keys={keys} />)}
    </div>
  );
}
