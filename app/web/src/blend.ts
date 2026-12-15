// A component that blends with the wallpaper (mix-blend-mode on its top-level element, a ready-made
// <blend/>), where the page lays its picture over the wallpaper itself: drawn alone over nothing, the
// picture has nothing to blend with. So the native side says what it is blended by, and the page gives the
// element that shows it CSS's mix-blend-mode, over the wallpaper as it plays, the components already there
// and its own glass.
//
// An element is blended with what its stacking context holds under it: nothing between the element and the
// one that holds the wallpaper may have an opacity, a transform, a filter, a mask, a clip-path or a z-index,
// unless it is given the same blend itself. What is inside one that has it needs none, and one there
// changes nothing.
import type { CSSProperties } from 'react';

export type Blend = NonNullable<CSSProperties['mixBlendMode']>;

// What a picture's response says it is blended by (host.cpp X-Part-Blend); none where it is laid over as any.
export const blendOf = (r: Response) => (r.headers.get('X-Part-Blend') as Blend | null) ?? undefined;

// Whether the picture the native side draws of the theme has a component blended with what is under it among
// those over `inst` in `stack`, from the bottom up: taken out of that picture with them, it would no longer be.
// One of `framed`, the panels the page draws from frames ("instance.p1"), is not in that picture.
export function blendedOver(inst: string, stack: { id: string; visible: boolean }[], blends: Record<string, Blend>, framed: string[]) {
  const at = stack.findIndex(i => i.id === inst);
  return at >= 0 && stack.slice(at + 1).some(i => i.visible && !!blends[i.id] && !framed.some(p => p.slice(0, p.lastIndexOf('.')) === i.id));
}
