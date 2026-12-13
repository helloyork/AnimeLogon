// The presets of an effect, of a chain's sway or physics, of particles or the camera: values that start out together,
// chosen from a list at the top of their card, ours and under them the author's own (ownpresets.ts). Each entry says what
// it sets. Pointed at in the open list (or reached with the arrow keys), it is shown on the stage with the author's own
// picture, and taken back when the list closes without it; chosen, it is set as one step to undo. One of ours sets a few
// values; one of the author's own is all the values there are and what moves them, in place of those it finds. While one is
// shown, and for a moment after one is chosen, the rows of the values it sets light up: a preset is where those values
// start, to be changed from there. The list opens over the row, not under it, so that those rows stay in sight.
import { useEffect, useRef, useState, useSyncExternalStore } from 'react';
import { Dropdown, Option, OptionGroup } from '@fluentui/react-components';
import { ChevronDown12Regular } from '@fluentui/react-icons';
import { t as tr, type Key } from '../i18n';
import type { OwnPreset, PresetBody, ProjectScene, SceneMotion } from '../types';
import { followsInput, isSound } from './binding';
import { Prop } from './fields';
import { choosePreset, HOW, presetChosen, presetEdits, presetsFor, presetStep, usePresets, wornNow, wornOf } from './ownpresets';
import { defaultOf, fitted, saidAs, same, take, unset, type PresetOf } from './presetapply';
import { edit, liveEdits, scene, theCatalog, type Edit, type Values } from './scene';
import { particlesName } from './scenewords';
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
const MOVES: Record<SceneMotion['kind'], Key> = { keys: 'moves.by_keys', wave: 'moves.by_wave', wander: 'moves.by_wander', drive: 'moves.data' };
// What moves what is in a preset of the author's own, in words. Keys along an input follow it, as a drive does.
export const movesIn = (p: PresetBody) => [...new Set(p.motions.map(m => (!followsInput(m) ? MOVES[m.kind] : isSound(m.by) ? 'moves.sound' : 'moves.data')))].map(k => tr(k)).join(' · ');
// Those of the author's own that `of` can be given, and the ids of those whose values it has.
function useOwn(of: PresetOf): { list: OwnPreset[]; at: string[] } {
  const all = usePresets().list, s = scene(), catalog = theCatalog();
  const list = presetsFor(of, all);
  if (!s || !catalog || !list.length) return { list: [], at: [] };
  const is = take(s, of, catalog), plain = defaultOf(is, catalog);
  return { list, at: list.filter(p => same(is, fitted(p, s), plain)).map(p => p.id) };
}

// A row of the values' grid: the place before its label (where a value's key frame mark is), then the list. Nothing where
// there is no preset to choose: ours are offered while the values they set are not left to whoever uses the theme, and
// while something else sets those, only beside the author's own.
export function PresetPick({ id, of, owner, label = tr('scene.preset'), detail, presets = [], free = true, has = () => '', edits = () => [], said = () => '' }: {
  id: string;
  of: PresetOf;                     // what they are put on
  owner: string;
  label?: string;
  detail?: string;
  presets?: Strengths;              // ours
  free?: boolean;                   // whether nothing sets the values of ours: no key frames, sound or data
  has?: (name: string) => string;   // what a value is now, as a preset writes it
  edits?: (v: Values) => Edit[];    // what sets the values of one of ours
  said?: (v: Values) => string;     // what a preset sets, in words
}) {
  const own = useOwn(of), names = Object.keys(presets[0]?.[1] ?? {}), ours = free || own.list.length ? presets : [];
  const at = saidAs(own.at, free ? strengthAt(ours, has) : -1, presetChosen(of));
  // While one is shown, the list still marks the one the values were at before. Each is made of the scene as it was when
  // the first was shown.
  const live = useRef<{ on: ReturnType<typeof liveEdits>; s: ProjectScene; of: PresetOf; edits: typeof edits } | null>(null);
  const [before, setBefore] = useState<string | null>(null), shown = useRef('');
  const called = (key: string) => own.list.find(p => p.id === key)?.name ?? (key && ours[+key] ? tr(ours[+key][0]) : tr('scene.preset.own'));
  const lights = (key: string) => {
    const p = own.list.find(x => x.id === key);
    return p ? [...new Set([...Object.keys(p.values), ...p.motions.map(m => m.property)])] : names;
  };
  // What a preset does to what there was, once its pictures are there.
  const made = (key: string, base: { s: ProjectScene; of: PresetOf; edits: typeof edits }, then: (e: Edit[], step: string) => void) => {
    const p = own.list.find(x => x.id === key);
    if (!p) return then([...unset(base.s, base.of, theCatalog()!, names), ...base.edits(ours[+key][1])], '');
    const pictures = wornNow(p), go = (worn: Parameters<typeof presetEdits>[2]) => then(presetEdits(base.of, p, worn, base.s), presetStep(p));
    if (pictures) go(pictures);
    else void wornOf(p).then(go);
  };
  const show = (key: string) => {
    // The one the values are at already shows itself, until another has been shown.
    if (!key || key === shown.current || (!live.current && key === at)) return;
    if (!live.current) {
      live.current = { on: liveEdits(undefined, '', { ...HOW, fresh: true }), s: scene()!, of, edits };
      setBefore(at);
    }
    shown.current = key;
    const showing = live.current;
    made(key, showing, (e, step) => { if (live.current === showing && shown.current === key) showing.on.step(e, step); });
    light({ owner, names: lights(key), how: 'hover' });
  };
  const takeBack = () => {
    live.current?.on.cancel();
    live.current = null;
    shown.current = '';
    setBefore(null);
    if (lit?.how === 'hover') light(null);
  };
  const choose = (key: string) => {
    const showing = live.current, light = lights(key);
    choosePreset(of, own.list.some(p => p.id === key) ? key : '');
    live.current = null;
    shown.current = '';
    setBefore(null);
    if (showing) {
      made(key, showing, (e, step) => {
        showing.on.step(e, step);
        void showing.on.end();
      });
    } else made(key, { s: scene()!, of, edits }, (e, step) => void edit(e, { ...HOW, step }));
    lightChosen(owner, light);
  };
  // Gone while one is shown (another layer picked by a key): what was there is put back.
  useEffect(() => () => {
    live.current?.on.cancel();
    if (lit?.how === 'hover') light(null);
  }, []);
  if (!ours.length && !own.list.length) return null;
  const marked = before ?? at, name = called(marked);
  const option = (key: string, text: string, small: string) => (
    <Option key={key} value={key} text={text} onPointerEnter={() => show(key)}>
      <span className="preset-of">
        <span>{text}</span>
        {small && <small className="num">{small}</small>}
      </span>
    </Option>
  );
  const list = ours.map(([key, v], i) => option(String(i), tr(key), said(v)));
  // What one of the author's own sets of what ours do, and what moves it.
  const sets = (p: OwnPreset) => [names.length && names.every(n => n in p.values) ? said(Object.fromEntries(names.map(n => [n, p.values[n]]))) : p.kind === 'particles' && p.values.preset ? particlesName(p.values.preset) : '', movesIn(p)].filter(Boolean).join(' · ');
  return (
    <>
      <span />
      <Prop id={id} label={label} detail={detail} summary={name}>
        <Dropdown id={id} aria-label={label} className="select sm preset-pick" size="small" expandIcon={<ChevronDown12Regular />} clearButton={null}
          listbox={{ className: 'listbox preset-list', onPointerLeave: () => { if (live.current) takeBack(); } }} positioning={{ position: 'above', align: 'end', offset: 4 }}
          button={{ children: <span className="value">{name}</span>, title: name }} value={name} selectedOptions={marked ? [marked] : []}
          onActiveOptionChange={(_, d) => { if (d.nextOption) show(d.nextOption.value); }}
          onOptionSelect={(_, d) => { if (d.optionValue != null) choose(d.optionValue); }}
          onOpenChange={(_, d) => { if (!d.open && live.current) takeBack(); }}>
          {!own.list.length ? list : (
            <>
              {list.length > 0 && <OptionGroup label={tr('preset.ours')}>{list}</OptionGroup>}
              <OptionGroup label={tr('preset.mine')}>{own.list.map(p => option(p.id, p.name, sets(p)))}</OptionGroup>
            </>
          )}
        </Dropdown>
      </Prop>
    </>
  );
}
