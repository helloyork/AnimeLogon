// The presets of an effect, or of a chain's sway: values that start out together, chosen from a list at the top of
// their card. Each entry says what it sets. Pointed at in the open list (or reached with the arrow keys), it is
// shown on the stage with the author's own picture, and taken back when the list closes without it; chosen, it is
// set as one step to undo. While one is shown, and for a moment after one is chosen, the rows of the values it sets
// light up: a preset is where those values start, to be changed from there. The list opens over the row, not under
// it, so that those rows stay in sight.
import { useEffect, useRef, useState, useSyncExternalStore } from 'react';
import { Dropdown, Option } from '@fluentui/react-components';
import { ChevronDown12Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { Prop } from './fields';
import { edit, liveEdits, type Edit, type Values } from './scene';
import { strengthAt, type Strengths } from './strengths';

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
// As long as the light takes to go (scene.css .lit-chosen).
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

/* --- the list --- */
// A row of the values' grid: the place before its label (where a value's key frame mark is), then the list.
export function PresetPick({ id, owner, label = tr('scene.preset'), presets, has, edits, said }: {
  id: string;
  owner: string;
  label?: string;
  presets: Strengths;
  has: (name: string) => string;   // what a value is now, as a preset writes it
  edits: (v: Values) => Edit[];    // what sets a preset's values
  said: (v: Values) => string;     // what a preset sets, in words
}) {
  const at = strengthAt(presets, has), names = Object.keys(presets[0]?.[1] ?? {});
  // While one is shown, the list still marks the one the values were at before.
  const live = useRef<ReturnType<typeof liveEdits> | null>(null), [before, setBefore] = useState<number | null>(null), shown = useRef(-1);
  const show = (i: number) => {
    // The one the values are at already shows itself, until another has been shown.
    if (i < 0 || i === shown.current || (!live.current && i === at)) return;
    if (!live.current) {
      live.current = liveEdits();
      setBefore(at);
    }
    shown.current = i;
    live.current.step(edits(presets[i][1]));
    light({ owner, names, how: 'hover' });
  };
  const takeBack = () => {
    live.current?.cancel();
    live.current = null;
    shown.current = -1;
    setBefore(null);
    if (lit?.how === 'hover') light(null);
  };
  const choose = (i: number) => {
    const showing = live.current;
    live.current = null;
    shown.current = -1;
    setBefore(null);
    if (showing) {
      showing.step(edits(presets[i][1]));
      void showing.end();
    } else void edit(edits(presets[i][1]));
    lightChosen(owner, names);
  };
  // Gone while one is shown (another layer picked by a key): what was there is put back.
  useEffect(() => () => {
    live.current?.cancel();
    if (lit?.how === 'hover') light(null);
  }, []);
  const marked = before ?? at, name = marked >= 0 ? tr(presets[marked][0]) : tr('scene.preset.own');
  return (
    <>
      <span />
      <Prop id={id} label={label} summary={name}>
        <Dropdown id={id} aria-label={label} className="select sm preset-pick" size="small" expandIcon={<ChevronDown12Regular />} clearButton={null}
          listbox={{ className: 'listbox preset-list', onPointerLeave: () => { if (live.current) takeBack(); } }} positioning={{ position: 'above', align: 'end', offset: 4 }}
          button={{ children: <span className="value">{name}</span>, title: name }} value={name} selectedOptions={marked >= 0 ? [String(marked)] : []}
          onActiveOptionChange={(_, d) => { if (d.nextOption) show(+d.nextOption.value); }}
          onOptionSelect={(_, d) => { if (d.optionValue != null) choose(+d.optionValue); }}
          onOpenChange={(_, d) => { if (!d.open && live.current) takeBack(); }}>
          {presets.map(([key, v], i) => (
            <Option key={i} value={String(i)} text={tr(key)} onPointerEnter={() => show(i)}>
              <span className="preset-of">
                <span>{tr(key)}</span>
                <small className="num">{said(v)}</small>
              </span>
            </Option>
          ))}
        </Dropdown>
      </Prop>
    </>
  );
}
