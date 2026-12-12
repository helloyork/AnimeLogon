// How the stage is zoomed and moved in the well it is shown in (Canvas.tsx). Pure, so that it can be
// tested: everything is in the page's pixels (CSS pixels), measured from the well's top left.
//
// Zooming about a point keeps the point of the picture under it where it was, at every zoom: the stage is
// placed from the view without rounding, and only the stage drawn is put on whole device pixels
// (shownStage), within half of one, so that no error is carried from one step of the wheel to the next. A stage is never
// pulled back to the middle, nor stopped short of where the zoom puts it, while the point zoomed about is
// on it; it is only kept from being moved away altogether (keptView).

// The room the stage has in the well: the display's shape as large as the well allows, which is the
// stage at zoom 1, the middle of the space it is placed in, and the well's size.
export interface Room {
  width: number;
  height: number;
  cx: number;
  cy: number;
  wellW: number;
  wellH: number;
}

// How the stage is zoomed and moved: `zoom` times the room's size, with the point of the stage at
// fx, fy (fractions of its width and height) at the room's middle.
export interface StageView {
  zoom: number;
  fx: number;
  fy: number;
}

export interface Box {
  left: number;
  top: number;
  width: number;
  height: number;
}

export const FIT: StageView = { zoom: 1, fx: 0.5, fy: 0.5 };
// From a fifth of the room, where a component far larger than the display can be seen whole with what it
// reaches past the display's edges, to eight times it.
export const ZOOM_MIN = 0.2, ZOOM_MAX = 8;
// How much of a stage moved towards a side of the well stays in it, in pixels, or all of a smaller stage.
export const KEEP_IN = 48;

const clamp = (v: number, a: number, b: number) => Math.min(b, Math.max(a, v));

// Where the stage is in the well, exactly.
export function stageAt(room: Room, v: StageView): Box {
  const width = room.width * v.zoom, height = room.height * v.zoom;
  return { left: room.cx - v.fx * width, top: room.cy - v.fy * height, width, height };
}

// The stage as it is drawn: its edges on whole device pixels (`dpr` of them to a page pixel), each
// within half a device pixel of where it is.
export function shownStage(room: Room, v: StageView, dpr = 1): Box {
  const s = stageAt(room, v), k = dpr > 0 ? dpr : 1;
  const snap = (x: number) => Math.round(x * k) / k;
  const left = snap(s.left), top = snap(s.top);
  return { left, top, width: snap(s.left + s.width) - left, height: snap(s.top + s.height) - top };
}

// Along one direction: the fractions the stage's point at the room's middle may be at, so that at least
// KEEP_IN pixels of a stage `size` long (all of it, when it is shorter) stay in a well `well` long.
function reach(size: number, middle: number, well: number): [number, number] {
  const keep = Math.min(size, KEEP_IN);
  // The stage's near edge, at middle - f * size, at most well - keep; its far edge at least keep.
  return [(middle - well + keep) / size, (middle + size - keep) / size];
}

// A view kept within reach, at a zoom within its limits. `from`, a view at the same zoom the stage is
// moved from, may itself be out of reach (after a zoom about a point near the well's edge): it is then
// let go no further out, so that a move never jumps.
export function keptView(room: Room, v: StageView, from?: StageView): StageView {
  const zoom = clamp(v.zoom, ZOOM_MIN, ZOOM_MAX);
  if (!room.width || !room.height) return { zoom, fx: v.fx, fy: v.fy };
  const along = (f: number, size: number, middle: number, well: number, was?: number) => {
    let [lo, hi] = reach(size, middle, well);
    if (was !== undefined) [lo, hi] = [Math.min(lo, was), Math.max(hi, was)];
    return clamp(f, lo, hi);
  };
  const same = from && from.zoom === zoom ? from : undefined;
  return {
    zoom,
    fx: along(v.fx, room.width * zoom, room.cx, room.wellW, same?.fx),
    fy: along(v.fy, room.height * zoom, room.cy, room.wellH, same?.fy),
  };
}

// The view zoomed `factor` times about the point (x, y) of the well: the point of the stage under it
// stays under it -- the point at fractions `at` of the stage, where given, else the one under it now. A
// point off the stage stays put as well, unless the stage would be moved out of reach.
export function zoomedAbout(room: Room, v: StageView, x: number, y: number, factor: number, at?: { u: number; w: number }): StageView {
  if (!room.width || !room.height) return v;
  const st = stageAt(room, v);
  const zoom = clamp(v.zoom * factor, ZOOM_MIN, ZOOM_MAX);
  const ux = at ? at.u : (x - st.left) / st.width, uy = at ? at.w : (y - st.top) / st.height;
  const w = room.width * zoom, h = room.height * zoom;
  const next = { zoom, fx: (room.cx - (x - ux * w)) / w, fy: (room.cy - (y - uy * h)) / h };
  const on = ux >= 0 && ux <= 1 && uy >= 0 && uy <= 1;
  return on ? next : keptView(room, next);
}

// A zoom about a point that goes on over several steps of the wheel or a pinch. Its point is the one of
// the stage as drawn (shownStage) under the pointer when it begins, which is what is seen there; each
// step after keeps that same point under the pointer exactly, so the stage drawn has it within half a
// device pixel of the pointer however far it is zoomed, rather than the half pixel the drawn stage was
// off when it began being carried that many times larger. A zoom begins again where the pointer has
// moved, or the view has been changed by anything else since its last step.
export interface Zooming {
  x: number;
  y: number;
  u: number;
  w: number;
  view: StageView;  // the view its last step gave
}
export function zoomStep(room: Room, v: StageView, x: number, y: number, factor: number, dpr: number, last: Zooming | null): { view: StageView; zooming: Zooming } {
  let at: { u: number; w: number };
  if (last && last.view === v && Math.abs(last.x - x) < 1e-3 && Math.abs(last.y - y) < 1e-3) at = { u: last.u, w: last.w };
  else {
    const seen = shownStage(room, v, dpr);
    at = { u: (x - seen.left) / seen.width, w: (y - seen.top) / seen.height };
  }
  const view = zoomedAbout(room, v, x, y, factor, at);
  return { view, zooming: { x, y, ...at, view } };
}

// The view moved by (dx, dy) pixels.
export function pannedBy(room: Room, v: StageView, dx: number, dy: number): StageView {
  if (!room.width || !room.height) return v;
  return keptView(room, { ...v, fx: v.fx - dx / (room.width * v.zoom), fy: v.fy - dy / (room.height * v.zoom) }, v);
}
