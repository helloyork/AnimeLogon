// Where a row of the list of a theme's stack goes while it is dragged (stacking.tsx). The list shows the
// stack top first, so a row's place, counted from the bottom, is the other way round. Where an item may go
// comes from the native side (types.ts StackItem); here it only holds the row to it.
import type { StackItem } from '../types';

export const placeOf = (row: number, count: number) => count - 1 - row;

export interface Target {
  row: number;
  stop: string | null;  // the layer that held it back from where the pointer asks for, or null
}

// The row nearest to `want` that the item at `row` may have; `rows` are the items as shown, top first. An
// item held back says which layer does it: the next one that way.
export function target(rows: StackItem[], row: number, want: number): Target {
  const item = rows[row], n = rows.length;
  const first = placeOf(item.highest, n), last = placeOf(item.lowest, n);
  const to = Math.min(last, Math.max(first, want));
  if (to === want || want < 0 || want >= n) return { row: to, stop: null };
  const step = want < to ? -1 : 1;
  for (let i = row + step; i >= 0 && i < n; i += step) if (rows[i].kind === 'layer') return { row: to, stop: rows[i].id };
  return { row: to, stop: null };
}

// How many rows a row whose middle is at `middle` is under, the others where they were when it was taken up.
export function rowAt(boxes: { top: number; height: number }[], row: number, middle: number) {
  let at = 0;
  boxes.forEach((b, i) => { if (i !== row && b.top + b.height / 2 < middle) at++; });
  return at;
}
