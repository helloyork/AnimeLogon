// Where a theme of the library goes while the themes are arranged (arranging.tsx). The library lists its
// themes in groups, the favourites before the others; a theme is moved within its own.

export interface Box { left: number; top: number; width: number; height: number }

// The place a card held with its middle at the point goes to: in the row it is nearest to, the place it is nearest
// to, so that beside the last of a row cut short it is the last; or, outside the group from `first` to `last`,
// the end of the group on that side.
export function placeAt(boxes: Box[], first: number, last: number, x: number, y: number) {
  const down = boxes.map(b => Math.abs(b.top + b.height / 2 - y)), row = Math.min(...down);
  let place = first, least = Infinity;
  boxes.forEach((b, i) => {
    const across = Math.abs(b.left + b.width / 2 - x);
    if (down[i] - row < 1 && across < least) [place, least] = [i, across];
  });
  return Math.min(last, Math.max(first, place));
}

// The place an arrow key takes the one at `at` to: beside it, or over or under it in the next row; `at` itself
// where there is none.
export function placeBy(key: string, boxes: Box[], first: number, last: number, at: number) {
  const columns = boxes.filter(b => Math.abs(b.top - boxes[0].top) < 1).length;
  const step = ({ ArrowLeft: -1, ArrowRight: 1, ArrowUp: -columns, ArrowDown: columns } as Record<string, number>)[key] ?? 0;
  const to = at + step;
  return to < first || to > last ? at : to;
}

// The place the one at `at` has once the one at `from` has gone to `to`.
export function placeAfter(at: number, from: number, to: number) {
  if (at === from) return to;
  if (from < at && at <= to) return at - 1;
  return to <= at && at < from ? at + 1 : at;
}

export function moved<T>(list: T[], from: number, to: number): T[] {
  const out = list.filter((_, i) => i !== from);
  out.splice(to, 0, list[from]);
  return out;
}

// All the themes once those of `group` are in that order: they share out the places they had, and every other
// theme keeps its own.
export function arranged(all: string[], group: string[]): string[] {
  const held = new Set(group), next = group.filter(id => all.includes(id))[Symbol.iterator]();
  return all.map(id => (held.has(id) ? next.next().value! : id));
}
