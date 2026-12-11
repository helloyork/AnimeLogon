// Where an effect dragged by its handle in the right column goes among its layer's (SceneView.tsx EffectStack).
// `middles` are the middles of the cards, top first as the effects are applied; `from` is the card dragged and
// `y` the pointer. The place it goes to once it is taken out, and the card the line is drawn over (as many as
// there are for under the last); null where it stays.
export function dropEffectAt(middles: number[], from: number, y: number): { line: number; at: number } | null {
  if (from < 0 || from >= middles.length) return null;
  const before = middles.filter(m => m < y).length, at = before > from ? before - 1 : before;
  return at === from ? null : { line: before, at };
}
