// The rows of the Editor's list of layers, and where one that is dragged goes (LayerList.tsx). Top first, as
// everything is drawn: the theme's stack, in which the layers of the project's picture lie among the components,
// then the lowest of them, which is not in it, the background last. Under an unfolded layer are its bones, a chain in
// a row, then its effects, in the order they are applied, and under a group also what it holds.
import type { ProjectScene, SceneLayer, StackItem } from '../types';

export interface Row {
  key: string;      // the layer's or component's id, `<layer>/<effect>` or `<layer>/<chain>`
  id: string;
  kind: 'component' | 'cut' | 'layer' | 'bone' | 'effect' | 'ground';
  depth: number;
  effect?: string;
  bone?: string;    // the chain's id
  folds?: boolean;  // has something under it
  open?: boolean;
  group?: boolean;
  parent: string;   // the group a layer is in, or empty
  at: number;       // its place there from the bottom, or an effect's among its layer's
}

export const GROUND = '#ground';

export function layerRows(stack: StackItem[], scene: ProjectScene | null, folded: ReadonlySet<string>): Row[] {
  const rows: Row[] = [], own = new Set(scene?.layers.map(l => l.id)), placed = new Set<string>();
  const ground = scene?.layers[0]?.attributes.full === 'true' ? scene.layers[0] : undefined;
  const add = (l: SceneLayer, parent: string, at: number, depth: number) => {
    const bones = scene?.rigs?.[l.attributes.rig] ?? [], group = l.kind === 'group', folds = bones.length > 0 || l.effects.length > 0 || !!l.layers?.length, open = folds && !folded.has(l.id);
    rows.push({ key: l === ground ? GROUND : l.id, id: l.id, kind: l === ground ? 'ground' : 'layer', depth, folds, open, group, parent, at });
    if (!open) return;
    bones.forEach((c, i) => rows.push({ key: `${l.id}/${c.id}`, id: l.id, kind: 'bone', bone: c.id, depth: depth + 1, parent, at: i }));
    l.effects.forEach((e, i) => rows.push({ key: `${l.id}/${e.id}`, id: l.id, kind: 'effect', effect: e.id, depth: depth + 1, parent, at: i }));
    l.layers?.map((c, i) => [c, i] as const).reverse().forEach(([c, i]) => add(c, l.id, i, depth + 1));
  };
  [...stack].reverse().forEach(item => {
    if (!own.has(item.id)) return void rows.push({ key: item.id, id: item.id, kind: item.kind === 'layer' ? 'cut' : 'component', depth: 0, parent: '', at: 0 });
    const at = scene!.layers.findIndex(l => l.id === item.id);
    placed.add(item.id);
    add(scene!.layers[at], '', at, 0);
  });
  scene?.layers.map((l, i) => [l, i] as const).reverse().forEach(([l, i]) => { if (!placed.has(l.id)) add(l, '', i, 0); });
  if (!ground) rows.push({ key: GROUND, id: '', kind: 'ground', depth: 0, parent: '', at: 0 });
  return rows;
}

// What a drag over the list comes to: where the line is drawn (over the row `line`, or after the last one),
// how far it is set in, or the group it goes into; and the place: in a group or under the lowest layer, counted
// from the bottom with everything still where it is, and elsewhere `over` which component or layer, none for the
// lowest layer.
export interface Drop {
  line: number;
  depth: number;
  into?: string;
  parent: string;
  at: number;
  over?: string;
}
export interface Box { top: number; height: number }

// Where the row after `i` and everything under it is.
export function past(rows: Row[], i: number) {
  let n = i + 1;
  while (n < rows.length && rows[n].depth > rows[i].depth) n++;
  return n;
}

// Layers dropped with the pointer at `y`, `inset` telling how deep it is: over or under the row it is on, by
// its halves, or into a group by its middle. Null where they cannot go, under the background or into themselves,
// and where one stays.
export function dropLayers(rows: Row[], boxes: Box[], ids: string[], y: number, inset: number): Drop | null {
  const layer = (r: Row) => r.kind === 'layer';
  const ground = rows.findIndex(r => r.kind === 'ground');
  let i = boxes.findIndex(b => y < b.top + b.height);
  if (i < 0) i = rows.length - 1;
  const top = (n: number): Drop => ({ line: n, depth: rows[n].depth, parent: rows[n].parent, at: rows[n].at + 1 });
  let drop: Drop | null = null;
  // On the background or below it: the end of the list they have.
  if (ground >= 0 && i >= ground) drop = { line: ground, depth: 0, parent: '', at: rows[ground].id ? 1 : 0 };
  else {
    // An effect and a chain of bones stand for the layer they are of, and are under its middle.
    let under = (y - boxes[i].top) / boxes[i].height;
    while (rows[i].kind === 'effect' || rows[i].kind === 'bone') {
      i--;
      under = 1;
    }
    const r = rows[i];
    if (r.group && under > 0.25 && (under < 0.75 || (r.open && under <= 1))) {
      const held = rows.filter(x => x.parent === r.id && layer(x)).length;
      drop = { line: i + 1, depth: r.depth + 1, into: r.id, parent: r.id, at: r.open ? held : -1 };
    } else if (under < 0.5) drop = top(i);
    else {
      // Under the last layer of a group, the pointer to the left of it comes out of the group.
      let out = i, next = past(rows, i);
      while (rows[out].depth > 0 && inset < rows[out].depth && (next >= rows.length || rows[next].depth < rows[out].depth)) {
        const parent = rows[out].parent;
        out = rows.findIndex(x => x.id === parent && layer(x));
        next = past(rows, out);
      }
      drop = { line: next, depth: rows[out].depth, parent: rows[out].parent, at: rows[out].at };
    }
  }
  // Not into one of those dragged, nor into what one of them holds.
  for (let p = drop.parent; p;) {
    if (ids.includes(p)) return null;
    p = rows.find(x => x.id === p && layer(x))?.parent ?? '';
  }
  if (drop.parent) return drop;
  // Over what comes next below the line; under the lowest layer there is nothing to lie over.
  const tops = rows.map((r, n) => ({ r, n })).filter(x => x.r.depth === 0 && (x.r.kind !== 'ground' || !!x.r.id)), next = tops.findIndex(x => x.n >= drop.line);
  if (next < 0) return drop;
  if (ids.length === 1 && (tops[next].r.id === ids[0] || tops[next - 1]?.r.id === ids[0])) return null;
  return { ...drop, over: tops[next].r.kind === 'ground' ? '' : tops[next].r.id };
}

// The place among its layer's effects for one dragged to `y`, after it is taken out; null where it stays.
export function dropEffect(rows: Row[], boxes: Box[], key: string, y: number): { line: number; at: number } | null {
  const from = rows.findIndex(r => r.key === key), mine = rows.map((r, i) => ({ r, i })).filter(x => x.r.kind === 'effect' && x.r.id === rows[from]?.id);
  if (from < 0) return null;
  const before = mine.filter(x => boxes[x.i].top + boxes[x.i].height / 2 < y).length, was = rows[from].at;
  const at = before > was ? before - 1 : before;
  return at === was ? null : { line: mine[0].i + before, at };
}
