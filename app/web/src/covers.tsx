// The layers cut out of a theme's wallpaper, over the components the page draws itself: a panel that
// moves, a component dragged on the stage, one coming in or pressed in the lock-screen preview, and any
// component's glass. A layer is the wallpaper again, so what is under one is simply not seen: the page
// masks it with what the layers over it leave to be seen (host.cpp cover/), and the wallpaper already there,
// still or playing, shows through. Which components have one, and where it is, the native side says
// (`covers`); in the pictures it draws whole it covers them itself.
//
// The mask stays where the wallpaper is while the component under it moves. So it is put on an element as
// large as the picture that holds the moving one (Covered). Glass cannot be in such an element, whose mask
// would leave it nothing to see (glass.tsx): each piece has a mask of its own, moved back by as much as the
// piece is moved.
//
// Masks refer to pictures kept in the page (an <svg> that shows nothing), loaded and decoded: an element
// given one is covered in its very first frame.
import { useEffect, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import type { Blend } from './blend';
import { fetchPicture, ORIGIN } from './native';

// What covers each component that has a layer over it, by instance: where the native side serves it.
export type Covers = Record<string, string>;

export interface Cover {
  image: string;  // the id of its <image>, one unit wide and high
  mask: string;   // the id of the <mask> for an element as large as the picture
}

interface Kept {
  uses: number;
  cover: Cover | null;  // null until it is ready, or when it could not be had
  ready: Promise<Cover | null>;
  drop(): void;
}
const kept = new Map<string, Kept>();
const SVG = 'http://www.w3.org/2000/svg';
let holder: SVGSVGElement | null = null;
let made = 0;

async function make(address: string, entry: Kept): Promise<Cover | null> {
  const url = await fetchPicture(ORIGIN + address);
  if (!url) return null;
  if (!holder) {
    holder = document.createElementNS(SVG, 'svg');
    holder.setAttribute('aria-hidden', 'true');
    holder.style.cssText = 'position:absolute;width:0;height:0;pointer-events:none';
    document.body.append(holder);
  }
  const cover = { image: `cover-${++made}`, mask: `cover-${made}-mask` };
  const image = document.createElementNS(SVG, 'image');
  for (const [name, value] of Object.entries({ id: cover.image, width: '1', height: '1', preserveAspectRatio: 'none', href: url })) image.setAttribute(name, value);
  const mask = document.createElementNS(SVG, 'mask');
  for (const [name, value] of Object.entries({ id: cover.mask, x: '0', y: '0', width: '1', height: '1', maskContentUnits: 'objectBoundingBox' })) mask.setAttribute(name, value);
  mask.style.setProperty('mask-type', 'alpha');
  const use = document.createElementNS(SVG, 'use');
  use.setAttribute('href', '#' + cover.image);
  mask.append(use);
  const defs = document.createElementNS(SVG, 'defs');
  defs.append(image, mask);
  entry.drop = () => {
    defs.remove();
    URL.revokeObjectURL(url);
  };
  holder.append(defs);
  await (image as SVGImageElement & { decode(): Promise<void> }).decode().catch(() => {});
  return cover;
}

// The cover at `address`, kept until let go of as often as it was asked for.
export function holdCover(address: string): { ready: Promise<Cover | null>; now: () => Cover | null; letGo: () => void } {
  let entry = kept.get(address);
  if (!entry) {
    const fresh: Kept = { uses: 0, cover: null, ready: Promise.resolve(null), drop: () => {} };
    fresh.ready = make(address, fresh).then(cover => {
      if (fresh.uses) return (fresh.cover = cover);
      fresh.drop();
      return null;
    });
    kept.set(address, (entry = fresh));
  }
  const held = entry;
  ++held.uses;
  let holding = true;
  return {
    ready: held.ready,
    now: () => held.cover,
    letGo() {
      if (!holding) return;
      holding = false;
      if (--held.uses) return;
      if (kept.get(address) === held) kept.delete(address);
      if (held.cover) held.drop();
    },
  };
}

// The cover at `address` once it is ready: undefined where nothing covers the component (no address), null
// while the first one is on its way, when the component is not to be seen yet. Another one takes the place
// of the last as it comes, so that nothing blinks while the wallpaper is placed anew or the picture's size
// changes.
export function useCover(address: string | undefined): Cover | null | undefined {
  const [shown, setShown] = useState<{ cover: Cover | null | undefined; letGo: () => void }>(() => ({ cover: address ? kept.get(address)?.cover ?? null : undefined, letGo: () => {} }));
  const last = useRef(shown);
  const show = (next: typeof shown) => {
    last.current = next;
    setShown(next);
  };
  useEffect(() => {
    if (!address) {
      if (last.current.cover === undefined) return;
      last.current.letGo();
      return show({ cover: undefined, letGo: () => {} });
    }
    const held = holdCover(address);
    let alive = true, taken = false;
    const take = (cover: Cover | null) => {
      if (!alive) return;
      taken = true;
      const before = last.current;
      // One that could not be had leaves the component uncovered rather than away.
      show({ cover: cover ?? undefined, letGo: held.letGo });
      requestAnimationFrame(() => before.letGo());
    };
    if (held.now()) take(held.now());
    else void held.ready.then(take);
    return () => {
      alive = false;
      if (!taken) held.letGo();
    };
  }, [address]);
  useEffect(() => () => last.current.letGo(), []);
  return address ? shown.cover : undefined;
}

// Holds what is drawn of a component over a whole picture, covered by what is served at `by`. Where nothing
// covers it, it is as if this were not there. `blend`: what it is blended with the wallpaper by (blend.ts),
// which what it holds has as well: a masked element is blended as a whole, or not at all.
export function Covered({ by, blend, children }: { by: string | undefined; blend?: Blend; children: ReactNode }) {
  const cover = useCover(by);
  const style: CSSProperties = cover === undefined ? { display: 'contents' }
    : { position: 'absolute', inset: 0, pointerEvents: 'none', mixBlendMode: blend, ...(cover ? { mask: `url(#${cover.mask})` } : { visibility: 'hidden' }) };
  return <div style={style}>{children}</div>;
}
