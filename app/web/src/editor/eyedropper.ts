// Picking a colour off the theme page's stage. The stage is a still picture, a video, scene frames
// and spectra laid over each other, and the video comes from a host the page may play but not read
// back, so the page cannot sample it itself. Instead the window is captured as it is on screen
// (host.cpp Snapshot) with the marks over the stage hidden, the stage's part of the capture is laid
// over the stage, frozen, and a press picks the pixel under the pointer. What is picked is what
// was shown, a moving video included.
//
// A colour field starts it (startPick) with what to do with the colour; Canvas.tsx draws the
// frozen picture and the magnifier and says where the pointer pressed (pickAt). Escape, a right
// press, a press anywhere off the stage or a change of the stage's size ends it without a colour.
import { useSyncExternalStore } from 'react';
import { ORIGIN, send } from '../native';

export interface Picking {
  seq: number;
  // 'hiding': the marks are being taken off the stage; 'capturing': the window is being captured;
  // 'ready': `pixels` holds the stage as it was shown, at the capture's own resolution.
  phase: 'hiding' | 'capturing' | 'ready';
  pixels: ImageData | null;
  done: (hex: string) => void;
}

let stage: HTMLElement | null = null;
let picking: Picking | null = null;
let seqs = 0;
let version = 0;
const listeners = new Set<() => void>();
const notify = () => {
  version++;
  listeners.forEach(l => l());
};
const subscribe = (l: () => void) => {
  listeners.add(l);
  return () => listeners.delete(l);
};

// Whether a stage is there to pick from, and the pick under way if any.
export function useEyedropper() {
  useSyncExternalStore(subscribe, () => version);
  return { available: !!stage, picking };
}
export const currentPick = () => picking;

// The stage that pictures are picked from; null when it goes, which ends a pick under way.
export function setPickStage(el: HTMLElement | null) {
  if (stage === el) return;
  stage = el;
  if (!el) cancelPick();
  notify();
}

export function startPick(done: (hex: string) => void) {
  const seq = ++seqs;
  picking = { seq, phase: 'hiding', pixels: null, done };
  notify();
  window.addEventListener('keydown', onKey, true);
  window.addEventListener('pointerdown', onPressAnywhere, true);
  // Two frames: one for React to take the marks off, one for them to be off the screen.
  requestAnimationFrame(() => requestAnimationFrame(() => {
    if (picking?.seq !== seq) return;
    picking = { ...picking, phase: 'capturing' };
    notify();
    send('snapshot', { seq });
  }));
}

export function cancelPick() {
  if (!picking) return;
  picking = null;
  window.removeEventListener('keydown', onKey, true);
  window.removeEventListener('pointerdown', onPressAnywhere, true);
  notify();
}

// The colour at (x, y) of the stage, in CSS pixels from its top left, as #RRGGBB.
export function colorAt(pixels: ImageData, x: number, y: number, stageWidth: number, stageHeight: number) {
  const px = Math.min(pixels.width - 1, Math.max(0, Math.floor((x / stageWidth) * pixels.width)));
  const py = Math.min(pixels.height - 1, Math.max(0, Math.floor((y / stageHeight) * pixels.height)));
  const i = (py * pixels.width + px) * 4, d = pixels.data;
  const hex = (v: number) => v.toString(16).padStart(2, '0').toUpperCase();
  return '#' + hex(d[i]) + hex(d[i + 1]) + hex(d[i + 2]);
}

// The press on the frozen stage: its colour goes to the field that started the pick.
export function pickAt(x: number, y: number, stageWidth: number, stageHeight: number) {
  const p = picking;
  if (!p || p.phase !== 'ready' || !p.pixels) return;
  const hex = colorAt(p.pixels, x, y, stageWidth, stageHeight);
  cancelPick();
  p.done(hex);
}

// The capture has been made (or could not be): the stage's part of it is cut out and kept.
export async function onSnapshot(m: { seq: number; ok: boolean }) {
  const p = picking;
  if (!p || p.seq !== m.seq || p.phase !== 'capturing') return;
  if (!m.ok || !stage) return cancelPick();
  const r = stage.getBoundingClientRect();
  try {
    const response = await fetch(`${ORIGIN}snapshot?s=${m.seq}`, { cache: 'no-store' });
    if (!response.ok) throw new Error(String(response.status));
    const bitmap = await createImageBitmap(await response.blob());
    // The capture is of the whole page, at the screen's pixels; the page is window.innerWidth CSS
    // pixels wide.
    const k = bitmap.width / window.innerWidth;
    const sx = Math.round(r.left * k), sy = Math.round(r.top * k);
    const w = Math.max(1, Math.min(bitmap.width - sx, Math.round(r.width * k)));
    const h = Math.max(1, Math.min(bitmap.height - sy, Math.round(r.height * k)));
    const canvas = document.createElement('canvas');
    canvas.width = w;
    canvas.height = h;
    const ctx = canvas.getContext('2d', { willReadFrequently: true })!;
    ctx.drawImage(bitmap, sx, sy, w, h, 0, 0, w, h);
    bitmap.close();
    if (picking?.seq !== m.seq) return;
    picking = { ...picking, phase: 'ready', pixels: ctx.getImageData(0, 0, w, h) };
    notify();
  } catch {
    if (picking?.seq === m.seq) cancelPick();
  }
}

function onKey(e: KeyboardEvent) {
  if (e.key !== 'Escape') return;
  // Escape ends the pick and nothing else: not the theme page, not a layer that is open.
  e.preventDefault();
  e.stopPropagation();
  cancelPick();
}

// A press off the stage ends the pick and goes on to what it was pressed on; one on a field's own
// eyedropper button is left to the button, which ends or starts a pick itself.
function onPressAnywhere(e: PointerEvent) {
  const target = e.target as Element | null;
  if (target?.closest('[data-pick-veil], [data-eyedropper]')) return;
  cancelPick();
}
