// The effect browser, in the Editor's right column in place of the properties: every effect, what falls and the
// camera's motion, in groups, found by any of their names in any language. Each tile shows what it does, moving, on
// the author's own picture: the layer it would go on, or the background (fxthumbs.ts). A click, Enter or Space adds
// it to that layer as one step, and selects what was added; Back or Esc leaves it.
import { useEffect, useMemo, useRef, useState, useSyncExternalStore, type KeyboardEvent } from 'react';
import { ArrowLeft16Regular, Search16Regular } from '@fluentui/react-icons';
import { everyLanguage, t as tr, type Key } from '../i18n';
import { ORIGIN } from '../native';
import { getState, setState, useStore } from '../store';
import type { ProjectScene, SceneLayer } from '../types';
import { cx, IconButton } from '../ui/controls';
import { add, addCamera, addParticles, targetOf } from './AddMenu';
import { GROUPS, groupOf, matches, openPart, stepTo, THUMB, thumbDocument, thumbKey, thumbStage, thumbTiming, type Entry, type Group, type Under } from './effectlist';
import { askThumbs, listenThumbs, thumbOf, thumbsVersion } from './fxthumbs';
import { CAMERA_MOVES, FALLING, MOTIONS, OTHER_PARTICLES, plain, type Ready } from './ready';
import { askCatalog, findLayer, groundOf, scene, theCatalog } from './scene';
import { layerName } from './scenewords';
import { drawPetal } from './wornpictures';

// What a tile adds, beside what it shows.
interface Tile extends Entry {
  label: string;
  run: (inst: string | null) => void;
  whole: boolean;  // it shows on the whole picture, not on the layer it would go on
}

const GROUP_NAMES: Record<Group, Key> = {
  motion: 'fx.group.motion', distortion: 'fx.group.distortion', light: 'fx.group.light', filter: 'fx.group.filter',
  particles: 'fx.group.particles', camera: 'fx.group.camera', other: 'fx.group.other',
};

// Everything there is to add, in the order of their groups, the ready-made ones first.
function tilesOf(): Tile[] {
  const catalog = theCatalog();
  const named = (keys: string[], ...ids: string[]) => [...new Set([...keys.flatMap(everyLanguage), ...ids])];
  const effect = (r: Ready): Tile => {
    const type = 'effect' in r.shows ? r.shows.effect.type : r.icon;
    return { id: r.name, group: groupOf(type), names: named([r.label === 'add.effect' ? 'effect.' + type : r.label, 'effect.' + type], r.name, type),
      shows: r.shows, label: tr(r.label === 'add.effect' ? ('effect.' + type) as Key : r.label), run: inst => add(r, inst), whole: false };
  };
  const ready = new Set(MOTIONS.map(r => r.icon));
  const tiles = [...MOTIONS.map(effect), ...(catalog?.effects ?? []).filter(e => !ready.has(e.type)).map(e => effect(plain(e.type)))];
  for (const r of FALLING) {
    tiles.push({ id: r.name, group: 'particles', names: named([r.label], r.name), shows: r.shows, label: tr(r.label), run: inst => add(r, inst), whole: true });
  }
  const falls = new Set(FALLING.map(r => r.name));
  for (const preset of Object.keys(catalog?.presets ?? {}).filter(p => !falls.has(p))) {
    const key = 'particles.' + preset;
    tiles.push({ id: preset, group: 'particles', names: named([key], preset), shows: { particles: { preset, values: OTHER_PARTICLES[preset] ?? {} } },
      label: everyLanguage(key).length ? tr(key as Key) : preset, run: () => addParticles(preset), whole: true });
  }
  const moves = CAMERA_MOVES({ ...thumbStage() } as ProjectScene).map(e => e.motion as never);
  tiles.push({ id: 'camera', group: 'camera', names: named(['ready.camera'], 'camera'), shows: { camera: moves }, label: tr('ready.camera'), run: () => addCamera(), whole: true });
  const place = (g: Group) => GROUPS.indexOf(g);
  return tiles.map((x, i) => [x, i] as const).sort(([a, i], [b, j]) => place(a.group) - place(b.group) || i - j).map(([x]) => x);
}

// The first picture a layer shows, itself or in it; none for particles.
function pictureIn(l: SceneLayer | undefined): SceneLayer | undefined {
  if (!l || l.kind === 'layer') return l;
  for (const c of l.layers ?? []) {
    const found = pictureIn(c);
    if (found) return found;
  }
  return undefined;
}
// What a tile is shown on: the layer the effect would go on, or for one `whole`, the background.
function underOf(s: ProjectScene | null, inst: string | null, whole: boolean): Under {
  const focus = getState().open?.focus ?? [0.5, 0.5];
  const ground = s && (groundOf(s) ?? pictureIn(s.layers[0]));
  const target = s && !whole ? targetOf(s, inst) : ground;
  if (target?.kind === 'fill') {
    const a = target.attributes;
    return { pixels: '', full: true, focus: [0.5, 0.5], fill: { color: a.color ?? null, colors: a.colors ?? null, gradient: a.gradient ?? null } };
  }
  const shown = pictureIn(target ?? undefined) ?? ground ?? undefined;
  const pixels = s?.assets.find(x => x.id === shown?.attributes.source)?.pixels ?? '';
  const full = !shown || shown.attributes.full === 'true';
  return { pixels, full, focus: !full ? [0.5, 0.5] : s && shown === ground ? openPart(boxesOver(s), 2, focus) : focus };
}
// The boxes of the pictures laid over the background, in fractions of the stage.
function boxesOver(s: ProjectScene) {
  const anchored = (anchor = 'top-left') => [anchor.endsWith('right') ? 1 : anchor.endsWith('left') ? 0 : 0.5, anchor.startsWith('bottom') ? 1 : anchor.startsWith('top') ? 0 : 0.5];
  return s.layers.filter(l => l.kind === 'layer' && l.attributes.full !== 'true' && l.attributes.width && l.attributes.height).map(l => {
    const a = l.attributes, w = +a.width / s.width, h = +a.height / s.height, [ax, ay] = anchored(a.anchor);
    return { x: (+(a.x ?? 0)) / s.width - ax * w, y: (+(a.y ?? 0)) / s.height - ay * h, width: w, height: h };
  });
}

/* --- a tile --- */
function Thumb({ tile, under, keyOf }: { tile: Tile; under: Under; keyOf: string }) {
  useSyncExternalStore(listenThumbs, thumbsVersion);
  const frames = thumbOf(keyOf), [shown, setShown] = useState(false);
  const timing = thumbTiming(tile.shows);
  const still = under.pixels ? `${ORIGIN}pixels/${under.pixels}.png` : '';
  return (
    <span className={cx('fxthumb', shown && 'drawn')} aria-hidden="true" style={under.fill?.color ? { background: String(under.fill.color) } : undefined}>
      {still && <img className="fxstill" src={still} alt="" draggable={false} />}
      {!!frames && (
        <img className="fxstrip" src={`${ORIGIN}fx/${keyOf}.jpg`} alt="" draggable={false} onLoad={() => setShown(true)}
          style={{ height: `${frames * 100}%`, ...(frames > 1 ? { animationDuration: `${timing.play}s`, animationTimingFunction: `steps(${frames})` } : { animation: 'none' }) }} />
      )}
    </span>
  );
}

export function EffectBrowser() {
  const s = useStore();
  askCatalog();
  const now = scene(), inst = s.sel.inst, project = s.project?.id ?? '';
  const catalog = theCatalog();
  const tiles = useMemo(tilesOf, [catalog, s.env.lang]);
  const [query, setQuery] = useState('');
  const [focused, setFocused] = useState(0);
  const list = useRef<HTMLDivElement>(null), search = useRef<HTMLInputElement>(null);
  const target = now && findLayer(inst, now) ? targetOf(now, inst) : now ? groundOf(now) ?? now.layers[0] : undefined;
  const onLayer = underOf(now, inst, false), whole = underOf(now, inst, true);
  const moving = !!now?.camera.motions.length;
  const shown = tiles.filter(x => matches(x, query));
  // Each tile's thumbnail: its scene, its moments and its name.
  const made = useMemo(() => tiles.map(x => {
    const under = x.whole ? whole : onLayer, document = thumbDocument(x, under), timing = thumbTiming(x.shows);
    return { tile: x, under, document, timing, key: thumbKey(x, under, document, timing) };
  }), [tiles, JSON.stringify(onLayer), JSON.stringify(whole)]);
  const byId = new Map(made.map(m => [m.tile.id, m]));
  // Asked for once the browser opens, and again whenever the picture they are on changes: in the order shown.
  useEffect(() => {
    const ids = new Set(shown.map(x => x.id)), order = [...made.filter(m => ids.has(m.tile.id)), ...made.filter(m => !ids.has(m.tile.id))];
    const sprite = made.some(m => 'particles' in m.tile.shows && m.tile.shows.particles.sprite) ? drawPetal() : undefined;
    askThumbs({
      project, width: THUMB.width, height: THUMB.height, side: 1024, sprite,
      list: order.map(m => ({ key: m.key, picture: m.under.pixels, document: m.document, from: m.timing.from, step: m.timing.step, frames: m.timing.frames })),
    });
  }, [made.map(m => m.key).join()]);

  const back = () => setState({ browsing: false });
  useEffect(() => {
    const key = (e: globalThis.KeyboardEvent) => {
      if (e.key !== 'Escape' || getState().dialogs.length || document.querySelector('[role="menu"], [role="listbox"]')) return;
      e.preventDefault();
      back();
    };
    document.addEventListener('keydown', key);
    return () => document.removeEventListener('keydown', key);
  }, []);
  const choose = (x: Tile) => {
    if (x.group === 'camera' && moving) return;
    back();
    x.run(inst);
  };
  const tileKeys = (e: KeyboardEvent<HTMLButtonElement>, at: number, x: Tile) => {
    if (e.key === 'Enter' || e.key === ' ') {
      e.preventDefault();
      return choose(x);
    }
    const buttons = [...(list.current?.querySelectorAll<HTMLButtonElement>('.fxtile') ?? [])];
    if (['ArrowRight', 'ArrowLeft', 'ArrowDown', 'ArrowUp', 'Home', 'End'].includes(e.key)) {
      e.preventDefault();
      // Up from the first row, back to the search.
      const to = stepTo(buttons.map(b => { const r = b.getBoundingClientRect(); return { left: r.left, top: r.top, width: r.width, height: r.height }; }), at, e.key);
      if (to === at && e.key === 'ArrowUp') return search.current?.focus();
      setFocused(to);
      buttons[to]?.focus();
      buttons[to]?.scrollIntoView({ block: 'nearest' });
    } else if (e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey && e.key !== ' ') {
      // Typing goes on in the search.
      search.current?.focus();
    }
  };
  const groups = GROUPS.map(g => [g, shown.filter(x => x.group === g)] as const).filter(([, l]) => l.length);
  let n = 0;
  return (
    <aside className="inspector addpanel fxbrowser" aria-label={tr('add.effect')}>
      <div className="addpanel-head">
        <IconButton size="sm" label={tr('nav.back')} icon={<ArrowLeft16Regular />} onClick={back} />
        <h2 className="ttl">{tr('add.effect')}</h2>
        {target && <span className="t-cap ellipsis fxon">{layerName(target)}</span>}
      </div>
      <div className="addpanel-find">
        <label className="field sm">
          <Search16Regular />
          <input ref={search} type="search" autoFocus aria-label={tr('fx.search')} placeholder={tr('fx.search')} value={query} spellCheck={false}
            onChange={e => { setQuery(e.currentTarget.value); setFocused(0); }}
            onKeyDown={e => {
              if (e.key === 'ArrowDown' || (e.key === 'Enter' && shown.length)) {
                e.preventDefault();
                if (e.key === 'Enter' && shown.length === 1) return choose(shown[0]);
                list.current?.querySelector<HTMLButtonElement>('.fxtile')?.focus();
              }
            }} />
        </label>
      </div>
      <div className="addpanel-list fxlist" ref={list}>
        {groups.length ? groups.map(([g, l]) => (
          <section key={g} aria-label={tr(GROUP_NAMES[g])}>
            <h3 className="addpanel-kind">{tr(GROUP_NAMES[g])}</h3>
            <div className="fxgrid">
              {l.map(x => {
                const at = n++, m = byId.get(x.id)!, off = x.group === 'camera' && moving;
                return (
                  <button key={x.id} type="button" className={cx('fxtile', off && 'off')} aria-disabled={off || undefined} tabIndex={at === Math.min(focused, shown.length - 1) ? 0 : -1} data-fx={x.id}
                    aria-label={x.label} onClick={() => choose(x)} onKeyDown={e => tileKeys(e, at, x)} onFocus={() => setFocused(at)}>
                    <Thumb tile={x} under={m.under} keyOf={m.key} />
                    <span className="fxname ellipsis">{x.label}</span>
                  </button>
                );
              })}
            </div>
          </section>
        )) : <p className="addpanel-empty">{tr('fx.none_found', { q: query.trim() })}</p>}
      </div>
    </aside>
  );
}
