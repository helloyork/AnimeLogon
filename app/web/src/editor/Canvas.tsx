// The theme's lock screen at the shape of its display, with the marks for adjusting it drawn over
// it: what the pointer is over, what is selected, the anchor it is placed by, and while dragging,
// the nine anchors and a guide when it snaps to one.
//
// A drag moves pixels at once: when the component was lifted out of the picture beforehand (on
// hover or selection, see preview.ts), the stage shows the picture without it and moves the
// component's own layer under the pointer, the components drawn over it kept over it; the native
// side draws the exact result when the drag ends. A drag that starts before its lift has come moves
// only its marks until it does (lifting), and one pressed again while its result is on its way goes
// on from where it was let go. Its steps are shown where the pointer is about to be (track), and each
// way of lifting is drawn once beforehand, so that the GPU's first drawing of it does not hold up a
// drag's first frames (Warm).
//
// Of the components under the pointer, the one drawn on top is the one pointed at; a press inside the
// selected one still holds it there, so that one covered by another can be dragged; a double click,
// and each quick press after it, picks the next one down under the pointer. The right button
// opens the commands that change the order the components are drawn in (stacking.tsx). Without a lift (scene layers; a component drawn on several displays of a wall; a panel
// that hangs past its display's edge, whose cut-off part is in no picture) the picture is
// redrawn live as before.
//
// A panel may hang past its display's edges (geometry.ts edgeRange). The pictures are cut at the
// display's edge, as the logon screen cuts them; the marks are not, so the box and its handles
// still show, and can be grabbed, beyond it.
//
// A theme has two pages (store.ts pagesOf): the lock screen, and the sign-in screen after a wake,
// which only a plugin's theme has anything on -- the parts its program draws there. The stage shows
// one at a time, and marks, moves and sizes only what is on it. The sign-in screen is shown as the
// lock screen preview shows it once woken: a sketch of Windows' own, with the program's frames over
// it, the program told where the sketch's controls are, as it keeps clear of Windows' real ones.
import { Fragment, useCallback, useEffect, useLayoutEffect, useReducer, useRef, useState, type CSSProperties, type MouseEvent as ReactMouseEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr } from '../i18n';
import { Desktop16Regular } from '@fluentui/react-icons';
import { MOST_PIECES, MovingFrames, sceneCost, SceneFrames, ScenePiece, useFetched, usePieceSlots, WallpaperVideo } from '../media';
import { calm } from '../motion';
import {
  cancelGesture,
  dropLive,
  endGesture,
  forgetPrevious,
  hold,
  liftFor,
  liveSet,
  motion,
  newGesture,
  pv,
  requestLift,
  requestPreviewAgain,
  sceneBounds,
  setValues,
  stageFrame,
  subscribeLifts,
  subscribePreview,
  askPreview,
  wantLifts,
  type Lift,
} from '../preview';
import { ratioLabel } from '../ratio';
import { addComponent, underPlace, displayName, getState, instOf, layerOf, multiPanel, pageOfBound, pagesOf, panelKey, panelOf, screenOf, select, setState, shapeOf, showPage, spanning, useStore, wallSlices } from '../store';
import { componentLayerUrl, lockUrl } from '../native';
import { Covered } from '../covers';
import { GlassLayer, type PictureGlass } from '../glass';
import { mocks, SignIn } from '../lock/LockPreview';
import { DRAG_TYPE } from './AddPanel';
import type { Bound } from '../types';
import { Button, cx, Segmented } from '../ui/controls';
import { setDraft } from './draft';
import { cancelPick, colorAt, pickAt, pixelAt, setPickStage, useEyedropper, type Picking } from './eyedropper';
import { FocusMark } from './FocusMark';
import { ItemMenu, type ItemAt } from './ItemMenu';
import { LayerMark } from './LayerMark';
import { AreaMarks } from './AreaMarks';
import { pressArea } from './areapointer';
import { useAreaTool } from './areatool';
import { BoneMarks } from './BoneMarks';
import { endJoint, pointLine, pressBones } from './bonepointer';
import { useBoneTool } from './bonetool';
import { repairBrush, useLids } from './eyeslids';
import { pointPen } from './brush';
import { pressWeights } from './weightbrush';
import { pressShapes } from './shapepointer';
import { boneLayer } from './rig';
import { pickBone } from './posing';
import { mirrorsUpright } from './readymade';
import { chainPart, findLayer, stageSound } from './scene';
import { SceneMarks } from './SceneMarks';
import { stageClock } from './stageclock';
import { headHeld, playHead, stageAsks } from './clipview';
import { inputAsks } from './heldinput';
import { typedInto } from './keyplace';
import { useSpacebar } from './spacebar';
import { stageTimed } from './Timeline';
import { FIT, keptView, pannedBy, shownStage, zoomStep, type Room, type StageView, type Zooming } from './stageview';
import { endNudge, pickedAt, pointAtStage, press, pressHandle, pressPoint, setPlaces } from './scenepointer';
import { flatAbout, scaled, type Mirror, type Tilt } from '../tilt';
import { ReflectionBox, TiltedBox } from './TiltedBox';
import {
  adjustment,
  anglesOf,
  aroundOf,
  boundOf,
  boxOf,
  clamp,
  copiesOf,
  cornerOf,
  cornersTo,
  farCornerTo,
  fixedCorner,
  flatOn,
  geometry,
  hangsOff,
  hitsAt,
  hitTest,
  isLaid,
  isReflectionLaid,
  middleMoved,
  middleOf,
  mirrorIn,
  mirrorQuad,
  offsetsScaledAbout,
  panelBounds,
  placeDragged,
  planeCorners,
  placedByProgram,
  quadOf,
  rectOf,
  offsetsTurnedTo,
  pinnedMargin,
  roundTo,
  scaleRange,
  sideGrown,
  sideMoved,
  stepFor,
  shownOffset,
  tiltIn,
  turnPoint,
  unionOf,
  valueOf,
  wholePlacement,
  type Geometry,
  type Rect,
  type SnapLine,
} from './geometry';

const HANDLES: [string, CSSProperties][] = [
  ['nw', { left: -5, top: -5, cursor: 'nwse-resize' }],
  ['ne', { right: -5, top: -5, cursor: 'nesw-resize' }],
  ['sw', { left: -5, bottom: -5, cursor: 'nesw-resize' }],
  ['se', { right: -5, bottom: -5, cursor: 'nwse-resize' }],
];
// On the middle of each side of a panel whose width and height change apart (a format 2 panel
// that says resize="free"): they change the one the side runs across.
const SIDES: [string, CSSProperties][] = [
  ['n', { left: 'calc(50% - 4px)', top: -5, cursor: 'ns-resize' }],
  ['s', { left: 'calc(50% - 4px)', bottom: -5, cursor: 'ns-resize' }],
  ['w', { left: -5, top: 'calc(50% - 4px)', cursor: 'ew-resize' }],
  ['e', { right: -5, top: 'calc(50% - 4px)', cursor: 'ew-resize' }],
];
// A handle's resize cursor on a box turned `turn` degrees: the one of the four nearest the way the
// handle points once turned (e at 0 degrees, s at 90, clockwise).
const POINTS: Record<string, number> = { e: 0, se: 45, s: 90, sw: 135, w: 180, nw: 225, n: 270, ne: 315 };
const CURSORS = ['ew-resize', 'nwse-resize', 'ns-resize', 'nesw-resize'];
const cursorAlong = (degrees: number) => CURSORS[((Math.round(degrees / 45) % 4) + 4) % 4];
const cursorAt = (name: string, turn: number) => cursorAlong(POINTS[name] + turn);
// Degrees from -180 to 180.
const wrapTurn = (d: number) => {
  const w = d - 360 * Math.round(d / 360);
  return w === -180 ? 180 : w + 0;
};

// A drag or resize under way, or one that has ended and waits for its exact picture.
interface Drag {
  inst: string;
  pk: string;
  g: Geometry;
  lift: Lift | null;
  // A move: where the panel is, and what the sliders would say.
  left: number;
  top: number;
  anchor?: string;
  col?: number;
  row?: number;
  bx?: number;
  by?: number;
  rx?: number;      // the point it is held by
  ry?: number;
  lines?: SnapLine[];  // what it has snapped to
  // A resize: how much larger the panel is drawn than it was, about which point.
  scale?: number;
  origin?: { x: number; y: number };
  // A side moved: the box it makes, as if not turned (the panel's turn is g.turn), and how that is seen.
  box?: Rect;
  tilt?: Tilt | null;
  // Its reflection laid by a far corner: where that is.
  mirror?: Mirror;
  // A turn: the degrees the panel is turned to, about the middle of its box.
  turn?: number;
  about?: { x: number; y: number };
  readout: string;
  settling?: number;  // the request whose picture ends it
  view: string;       // where the stage was and how large (viewKey), which its marks are reckoned at
}

// Where the middle of the moving box is, as the panel's horizontal and vertical position say it.
const centreText = (x: number, y: number, digits: number) => tr('canvas.position', { x: x.toFixed(digits), y: y.toFixed(digits) });
// How many decimals a value set to a step (geometry.ts Geometry.step) is said with.
const digitsOf = (step: number) => (step < 0.1 ? 2 : 1);

/* --- zooming and moving the stage (stageview.ts) --- */
const pad = (r: Rect, p: number, turn = 0): CSSProperties => ({
  left: r.left - p, top: r.top - p, width: r.width + p * 2, height: r.height + p * 2,
  ...(turn ? { transform: `rotate(${turn}deg)` } : {}),
});
// All a box turned `turn` degrees about its middle, and seen at `tilt`, covers.
function covered(r: Rect, turn: number, tilt: Tilt | null): Rect {
  if (!turn && !tilt) return r;
  const ps = quadOf(r, turn, tilt);
  const xs = ps.map(p => p.x), ys = ps.map(p => p.y);
  return { left: Math.min(...xs), top: Math.min(...ys), width: Math.max(...xs) - Math.min(...xs), height: Math.max(...ys) - Math.min(...ys) };
}

// Presses closer together than this, at one place, are a double click and on.
const DOUBLE_MS = 500;
// How long a gesture waits for its lift before its steps are drawn live meanwhile.
const LIFT_WAIT = 500;
// Where the pointer will be a frame from now, as the browser predicts it from how it has been moving
// (its first predicted event, a frame ahead), but no more than LEAD_MS ahead, so that where the
// pointer stops short on a slow display the step does not overshoot by much; where it is when it
// predicts nothing or a leap of over LEAD_MAX pixels. A gesture shows its steps there (track); once
// the pointer has made no move for REST_MS, it has stopped, and its step is shown where it is.
const LEAD_MS = 10;
const LEAD_MAX = 48;
const REST_MS = 40;
function ahead(ev: PointerEvent) {
  const at = { x: ev.clientX, y: ev.clientY };
  const p = ev.getPredictedEvents?.()[0];
  const dt = p ? p.timeStamp - ev.timeStamp : 0;
  if (!p || !(dt > 0)) return at;
  const f = Math.min(1, LEAD_MS / dt), x = at.x + (p.clientX - at.x) * f, y = at.y + (p.clientY - at.y) * f;
  return Math.hypot(x - at.x, y - at.y) <= LEAD_MAX ? { x, y } : at;
}

// A gesture's lifted pictures (preview.ts Lift), and how each of its steps is shown: by moving them
// where the component can be lifted, otherwise drawn live by the native side. A lift not ready yet is
// asked for, and until it comes only the marks move: drawing each step would keep the native side
// from making the lift, which takes it less time than a few of those. Should it take longer than
// LIFT_WAIT, the steps are drawn live meanwhile; it still takes over when it comes, and `redo` shows
// the latest step with it.
interface Lifting {
  lift: Lift | null;
  live: boolean;    // a step has been sent to be drawn live
  // A step: the values it would set.
  step(values: Record<string, string>): void;
  // The gesture is over: a lift that comes later is not taken up.
  end(): void;
}
function lifting(inst: string, can: boolean, gesture: number, redo: () => void, given: Lift | null = null): Lifting {
  let waiting = false, over = false, timer = 0, last: Record<string, string> | null = null;
  const draw = () => {
    if (!last) return;
    it.live = true;
    liveSet(inst, last, gesture);
  };
  const it: Lifting = {
    lift: given ?? (can ? liftFor(inst) : null),
    live: false,
    step(values) {
      last = values;
      if (it.lift) hold(it.lift);
      else if (!waiting) draw();
    },
    end() {
      over = true;
      clearTimeout(timer);
    },
  };
  if (can && !it.lift) {
    waiting = true;
    timer = window.setTimeout(() => {
      waiting = false;
      if (!over && !it.lift) draw();
    }, LIFT_WAIT);
    requestLift(inst, l => {
      clearTimeout(timer);
      const was = waiting;
      waiting = false;
      if (over) return;
      if (l) {
        it.lift = l;
        hold(l);
        // What was to be drawn live is not now: the lift shows it, and the end sets it.
        dropLive(gesture);
        if (last) redo();
      } else if (was) draw();
    });
  }
  return it;
}

// The first time the GPU draws a component lifted (a drag's first frames), it makes the shaders for
// that, which holds those frames up by tens of milliseconds. So each way a component is lifted -- with
// components drawn over it or not, as one of several panels or not, with glass or not, covered by a layer
// or not -- is drawn so
// once beforehand, while nothing is dragged, with the first lift of that way to come: shown lifted as
// a drag shows it, for a couple of frames each moved, scaled and turned by a fraction of a pixel,
// which looks as it was. Once while the page is open: the GPU keeps the shaders.
interface Warm {
  inst: string;
  pk: string;
  g: Geometry;
  lift: Lift;
  step: number;  // moved, scaled, turned
}
const WARM_STEPS = 3;
const warmed = new Set<string>();
// A warmed lift's step as a drag shows it.
function warmAt(w: Warm, view: string): Drag {
  const { g } = w, base: Drag = { inst: w.inst, pk: w.pk, g, lift: w.lift, left: g.r.left, top: g.r.top, readout: '', view };
  if (w.step === 1) return { ...base, scale: 1.002 };
  if (w.step === 2) return { ...base, turn: g.turn + 0.2, about: { x: g.fr.left + g.fr.width / 2, y: g.fr.top + g.fr.height / 2 } };
  return { ...base, left: g.r.left + 0.4, top: g.r.top + 0.4 };
}

export function Canvas() {
  const s = useStore();
  const t = s.open!;
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const well = useRef<HTMLDivElement>(null);
  const stageRef = useRef<HTMLDivElement>(null);
  const characters = useRef<HTMLCanvasElement>(null);
  const pieces = usePieceSlots();
  const sketch = useRef<HTMLDivElement>(null);
  const [room, setRoom] = useState<Room>({ width: 0, height: 0, cx: 0, cy: 0, wellW: 0, wellH: 0 });
  const roomRef = useRef(room);
  roomRef.current = room;
  const [view, setView] = useState<StageView>(FIT);
  // The stage as drawn, on whole device pixels; zooming reckons with where it is exactly (stageview.ts).
  const stage = shownStage(room, view, window.devicePixelRatio || 1);
  const viewKey = `${stage.left},${stage.top},${stage.width},${stage.height}`;
  const [drag, setDrag] = useState<Drag | null>(null);
  const [dropping, setDropping] = useState(false);  // a component from the list is dragged over the stage
  const [over, setOver] = useState(false);
  const dragRef = useRef<Drag | null>(null);
  dragRef.current = drag;
  // A colour being picked off the stage (eyedropper.ts): the marks are off it meanwhile.
  const { picking } = useEyedropper();
  useEffect(() => setPickStage(stageRef.current));
  useEffect(() => () => setPickStage(null), []);

  /* --- the page shown: the lock screen, or the sign-in screen --- */
  const pages = pagesOf(t), page = s.themePage, signIn = page === 'sign-in';
  // Whether the stage shows a project's picture made of layers, which are picked and moved on it.
  const layered = pv.animated && !!s.project?.scene, tool = useBoneTool(), bones = layered && tool.on, areaTool = useAreaTool(), area = layered && !!areaTool.on;
  const weighing = bones && tool.mode === 'weights', meshing = bones && tool.mode === 'mesh';
  // A shape edited with the deform brush, or its vertices; or the eyes framed, or the skin over them repaired.
  useLids();
  const shaping = bones && tool.mode === 'shapes' && tool.shaping !== 'view', sculpting = shaping && tool.shaping !== 'vertices' && (tool.shaping !== 'eyes' || repairBrush().on);
  // While eyes are worked on nothing over their layer is drawn (bonepointer.ts): neither are the components there.
  const eyed = shaping && tool.shaping === 'eyes' ? findLayer(boneLayer()?.id ?? null) : null, uncovered = eyed && [...eyed.groups, eyed.layer].map(l => l.id);
  const onPage = (b: Bound) => pageOfBound(b) === page;
  // The page the program's frame on the stage is of. After a change it still shows the other page's
  // until the first frame of this one; meanwhile it is hidden.
  const [framePage, setFramePage] = useState(page);

  // Whether the theme's video failed to play here (media.tsx WallpaperVideo): its picture then has the wallpaper in it.
  const unplayed = s.unplayable.includes(t.wallpaper.ref);

  /* --- the stage's size: the display's shape, as large as the well allows --- */
  const shape = shapeOf(t.id);
  useLayoutEffect(() => {
    const el = well.current;
    if (!el) return;
    const fit = () => {
      // Room around the picture, more below it for the line that says which display it is, and above
      // it for the choice of page where the theme has two.
      const r = el.getBoundingClientRect(), side = 32, above = pages.length > 1 ? 52 : 32, below = 48, ratio = shape.width / shape.height;
      let w = Math.max(0, r.width - side * 2), h = w / ratio;
      if (h > r.height - above - below) {
        h = Math.max(0, r.height - above - below);
        w = h * ratio;
      }
      const next = { width: Math.floor(w), height: Math.floor(h), cx: r.width / 2, cy: above + (r.height - above - below) / 2, wellW: r.width, wellH: r.height };
      roomRef.current = next;
      setRoom(next);
      setView(v => keptView(next, v));
    };
    const ro = new ResizeObserver(fit);
    ro.observe(el);
    fit();
    return () => ro.disconnect();
  }, [shape.width, shape.height, unplayed, pages.length]);
  // A picture frozen for picking a colour no longer fits a stage that has moved or changed size.
  useEffect(() => cancelPick(), [stage.left, stage.top, stage.width, stage.height]);
  // Another theme, or a display of another shape, is shown whole again.
  useEffect(() => setView(FIT), [t.id, shape.width, shape.height]);

  // Ctrl and the wheel (or a pinch on a touchpad) zoom about the pointer, and so do Ctrl and + or -
  // while the pointer is over the well (about the middle otherwise): the point of the picture under it
  // stays under it. The wheel moves the stage up and down, with Shift across, and a touchpad's two
  // fingers both ways; the middle button held drags it, and the left one while the space bar is held.
  // Ctrl+0 shows it whole. Not while a panel is dragged, whose marks are reckoned at the stage's size
  // when the drag began.
  const zooming = useRef<Zooming | null>(null);
  const zoomAt = useCallback((x: number, y: number, factor: number) => setView(v => {
    const room = roomRef.current, el = well.current;
    if (!el || !room.width) return v;
    const wr = el.getBoundingClientRect();
    const step = zoomStep(room, v, x - wr.left, y - wr.top, factor, window.devicePixelRatio || 1, zooming.current);
    zooming.current = step.zooming;
    return step.view;
  }), []);
  const panBy = useCallback((dx: number, dy: number) => setView(v => pannedBy(roomRef.current, v, dx, dy)), []);
  // Where the pointer last was over the well, in the page's pixels; null once it has left.
  const pointer = useRef<{ x: number; y: number } | null>(null);
  useEffect(() => {
    const el = well.current;
    if (!el) return;
    const move = (e: PointerEvent) => { pointer.current = { x: e.clientX, y: e.clientY }; };
    const leave = () => { pointer.current = null; };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerleave', leave);
    return () => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerleave', leave);
    };
  }, []);
  const zoomBy = (factor: number) => {
    const el = well.current;
    if (!el) return;
    const r = el.getBoundingClientRect(), at = pointer.current;
    if (at) zoomAt(at.x, at.y, factor);
    else zoomAt(r.left + roomRef.current.cx, r.top + roomRef.current.cy, factor);
  };
  const busyDragging = () => !!dragRef.current && !dragRef.current.settling;
  useEffect(() => {
    const el = well.current;
    if (!el) return;
    const onWheel = (e: WheelEvent) => {
      e.preventDefault();
      if (busyDragging()) return;
      const unit = e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? el.clientHeight : 1;
      if (e.ctrlKey) zoomAt(e.clientX, e.clientY, Math.exp(-e.deltaY * unit * 0.0015));
      else {
        let dx = e.deltaX * unit, dy = e.deltaY * unit;
        if (e.shiftKey && !dx) [dx, dy] = [dy, 0];
        panBy(-dx, -dy);
      }
    };
    el.addEventListener('wheel', onWheel, { passive: false });
    return () => el.removeEventListener('wheel', onWheel);
  }, [zoomAt, panBy]);
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (!e.ctrlKey || e.altKey || busyDragging()) return;
      if (typedInto(e.target)) return;
      if (e.key === '0') setView(FIT);
      else if (e.key === '=' || e.key === '+') zoomBy(1.25);
      else if (e.key === '-') zoomBy(0.8);
      else return;
      e.preventDefault();
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  });
  const [panning, setPanning] = useState(false);
  // The space bar held over the stage: the left button moves it too. Pressed, it plays and pauses a project's.
  const space = useSpacebar(well, { busy: busyDragging, play: s.project?.scene && stageTimed() ? () => playHead(headHeld()) : null });
  const onWellDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 1 && !(e.button === 0 && space.held.current)) return;
    space.used();
    // Nothing on the stage is pressed by it; of the middle button, no scrolling, which the browser would start.
    e.preventDefault();
    e.stopPropagation();
    if (busyDragging()) return;
    const el = e.currentTarget, id = e.pointerId;
    el.setPointerCapture(id);
    let x = e.clientX, y = e.clientY;
    setPanning(true);
    const move = (ev: PointerEvent) => {
      panBy(ev.clientX - x, ev.clientY - y);
      x = ev.clientX;
      y = ev.clientY;
    };
    const up = () => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      setPanning(false);
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  // A video that would not play, or a wallpaper put in its place: the picture is asked for again, with the wallpaper
  // in it or without (preview.ts stageMoves). Not when the stage first comes up, which asks for its own.
  const wasUnplayed = useRef(unplayed);
  useEffect(() => {
    if (wasUnplayed.current === unplayed) return;
    wasUnplayed.current = unplayed;
    requestPreviewAgain();
  }, [unplayed]);

  const k = pv.width ? stage.width / pv.width : 0;
  // The size the stage's picture is drawn at: as large as the stage is shown, but once zoomed past its
  // room no larger than the display's own pixels, which are all the logon screen has; the page scales
  // it from there. The moving panels drawn over it are asked for at the same size.
  const dpr = window.devicePixelRatio || 1;
  const most = Math.max(room.width * dpr, shape.width), shown = stage.width * dpr;
  const asked = shown > most ? most / shown : 1;
  const askW = Math.round(stage.width * dpr * asked), askH = Math.round(stage.height * dpr * asked);
  useEffect(() => {
    if (askW > 0 && askH > 0) askPreview(askW, askH);
  }, [askW, askH]);
  const liveSize = `w=${askW}&h=${askH}`;
  // How finely a gesture sets offsets and sizes on the stage as large as it is shown.
  const step = stepFor(stage.width, stage.height);

  /* --- lifting: what the pointer is over and what is selected are made ready to drag --- */
  // A layer is no component to lift: the list of them points at it, and the stage marks its shape.
  const lifts = (id: string | null | undefined) => (id && !layerOf(id) && instOf(id) ? id : null);
  const hoverInst = lifts(s.hover?.inst), marked = layerOf(s.hover?.inst ?? null) ?? layerOf(s.sel.inst);
  // Not while a drag holds a lift; again once it has settled, for the next one.
  const busy = !!drag;
  useEffect(() => {
    if (!busy) wantLifts([lifts(s.sel.inst), hoverInst]);
  }, [s.sel.inst, hoverInst, pv.rev, pv.url, busy]);
  // A lift of a way not drawn yet, for what is selected or pointed at, is warmed as it comes (Warm).
  const [warm, setWarm] = useState<Warm | null>(null);
  useEffect(() => subscribeLifts(redraw), []);
  useEffect(() => {
    if (drag || warm || !k || picking || signIn || s.lock) return;
    const sought: [string | null, string][] = [[s.sel.inst, panelKey(s.sel)], [hoverInst, s.hover?.pk ?? 'p1']];
    for (const [inst, pk] of sought) {
      const l = inst && inst !== 'wallpaper' ? liftFor(inst) : null;
      if (!l || !inst) continue;
      const way = [l.above ? 'under' : '', multiPanel(inst) ? 'panels' : '', pv.shownGlass.glass.some(x => x.instance === inst) ? 'glass' : '', l.cover ? 'covered' : ''].join('|');
      if (warmed.has(way)) continue;
      const g = geometry(inst, pk, k, stage, s.screen, step);
      if (!g || !canLift(inst, pk, g)) continue;
      warmed.add(way);
      setWarm({ inst, pk, g, lift: l, step: 0 });
      return;
    }
  });
  // Each step is drawn for two frames.
  useEffect(() => {
    if (!warm) return;
    let n = 0;
    const tick = () => {
      if (++n < 2) id = requestAnimationFrame(tick);
      else setWarm(w => (w && w.step + 1 < WARM_STEPS ? { ...w, step: w.step + 1 } : null));
    };
    let id = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(id);
  }, [warm]);

  // A finished drag stays on the stage until the picture that answers it is shown, and the component's
  // panels drawn from frames have one as new as that picture: shown again before, they were back for a
  // moment where they had been.
  const settle = () => {
    setDrag(null);
    hold(null);
    setDraft(null);
  };
  const framesOf = useRef(new Map<string, number>());
  const onFrame = useCallback((part: string, rev: number) => {
    framesOf.current.set(part, rev);
    if (dragRef.current?.settling) redraw();
  }, []);
  // The glass of the panels drawn from frames, which comes with their frames and not with the picture.
  const framesGlass = useRef(new Map<string, PictureGlass | null>());
  const onGlass = useCallback((part: string, glass: PictureGlass | null) => {
    framesGlass.current.set(part, glass);
    if (!dragRef.current) redraw();
  }, []);
  const ofDrag = (part: string) => !!drag && part.startsWith(drag.inst + '.');
  const answered = !!drag?.settling && pv.shownSeq >= drag.settling;
  const shownAgain = !drag?.lift || !pv.moving.some(p => ofDrag(p) && (framesOf.current.get(p) ?? -1) < pv.shown);
  useEffect(() => {
    if (answered && shownAgain) settle();
  });
  // Not for long, should no frame come.
  useEffect(() => {
    if (!answered) return;
    const timer = window.setTimeout(settle, 500);
    return () => clearTimeout(timer);
  }, [answered]);
  useEffect(() => {
    if (!drag?.settling) return;
    const timer = window.setTimeout(settle, 4000);
    return () => clearTimeout(timer);
  }, [drag?.settling]);

  /* --- pointer --- */
  const local = (e: { clientX: number; clientY: number }) => {
    const r = stageRef.current!.getBoundingClientRect();
    return { x: e.clientX - r.left, y: e.clientY - r.top };
  };
  const setHover = (hover: { inst: string; pk: string | null } | null) => {
    const cur = getState().hover;
    if (cur === hover || (cur && hover && cur.inst === hover.inst && cur.pk === hover.pk)) return;
    setState({ hover });
  };
  const onMove = (e: ReactPointerEvent) => {
    if (dragRef.current || e.buttons) return;
    if (area || weighing || meshing || sculpting) return pointPen(local(e));
    if (bones) {
      // The mesh shown: its vertices near the pointer are.
      if (tool.mesh) pointPen(local(e));
      return pointLine(local(e), stage);
    }
    const p = local(e), hit = hitTest(p.x, p.y, k, onPage);
    if (layered) {
      // Under the components, the layers of the project's picture.
      pointAtStage(hit ? null : p, stage, id => {
        setOver(!!id);
        setHover(id ? { inst: id, pk: null } : null);
      });
      if (!hit) return;
    }
    setOver(!!hit);
    setHover(hit ? { inst: hit.instance, pk: hit.key.split('.')[0] } : null);
  };
  // Presses in quick succession at one place: the time and place of the last, and how many there
  // have been (a double click is two).
  const presses = useRef({ t: -Infinity, x: 0, y: 0, n: 0 });
  // Of the components under such a run of presses, the one it is at (pickKey): each press after the
  // first goes on to the one under it, and from the lowest round to the top again.
  const series = useRef('');
  // What a click on a bound picks, as a key: the component, and its panel or layer where it is one of
  // several (pick); and what is selected, alike.
  const pickKey = (b: Bound) => b.instance + '|' + (multiPanel(b.instance) || b.instance === 'wallpaper' ? b.key.split('.')[0] : '');
  const selKey = () => {
    const sel = getState().sel;
    return sel.inst ? sel.inst + '|' + (sel.inst === 'wallpaper' ? sel.part ?? '' : multiPanel(sel.inst) ? panelOf(sel) ?? '' : '') : '';
  };
  // What is under a point of the stage, one of each that a click picks, the one drawn on top first.
  const layersAt = (x: number, y: number) => {
    const seen = new Set<string>();
    return hitsAt(x, y, k, onPage).filter(b => {
      const key = pickKey(b);
      if (seen.has(key)) return false;
      seen.add(key);
      return true;
    });
  };
  // Whether a point is on a moved panel where it was let go: in its box there, turned as it is.
  const droppedHas = (d: Drag, x: number, y: number) => {
    if (d.box || d.turn != null || d.scale != null) return false;
    const fr = d.g.fr, cx = fr.left + d.left - d.g.r.left + fr.width / 2, cy = fr.top + d.top - d.g.r.top + fr.height / 2;
    const on = flatAbout(d.g.tilt, { x: cx, y: cy }, { x, y }), q = turnPoint(on.x, on.y, cx, cy, -d.g.turn);
    return Math.abs(q.x - cx) <= fr.width / 2 + 4 && Math.abs(q.y - cy) <= fr.height / 2 + 4;
  };
  const onDown = (e: ReactPointerEvent) => {
    if (area || meshing) return pressArea(local(e), stage, e.nativeEvent);
    if (e.button !== 0 && !(weighing && e.button === 2)) return;
    const before = presses.current;
    const n = e.timeStamp - before.t < DOUBLE_MS && Math.hypot(e.clientX - before.x, e.clientY - before.y) < 5 ? before.n + 1 : 1;
    presses.current = { t: e.timeStamp, x: e.clientX, y: e.clientY, n };
    const dropped = dragRef.current;
    if (dropped?.settling) {
      // A panel moved and let go a moment ago, pressed again before the picture drawn with it has
      // come: the press takes it up where it was let go, and a drag goes on moving it. Anything else
      // waits for that picture.
      const p = local(e);
      if (dropped.view === viewKey && dropped.inst === getState().sel.inst && droppedHas(dropped, p.x, p.y)) {
        e.preventDefault();
        startDrag(e, dropped.inst, dropped.pk, null, null, dropped);
      }
      return;
    }
    endNudge();
    if (bones) {
      endJoint();
      if (weighing) return pressWeights(boneLayer()?.id, chainPart(getState().sel.part) ?? undefined, local(e), stage, e.nativeEvent);
      if (shaping) return pressShapes(boneLayer()?.id, (e.target as Element).closest<HTMLElement>('[data-mark]')?.dataset.mark, local(e), stage, e.nativeEvent);
      return pressBones((e.target as Element).closest<HTMLElement>('[data-mark]')?.dataset.mark, local(e), stage, e.nativeEvent, n);
    }
    const { layerHandle, layerPoint, handle } = (e.target as HTMLElement).dataset;
    if (layerHandle || layerPoint) {
      e.preventDefault();
      if (layerHandle) pressHandle(layerHandle, local(e), stage, e.nativeEvent);
      else {
        const [layer, effect, name] = layerPoint!.split(' ');
        pressPoint(layer, effect, name, local(e), stage, e.nativeEvent);
      }
      return;
    }
    if (handle) {
      e.preventDefault();
      if (handle === 'turn') startTurn(e);
      else if (/^(lay|far)-/.test(handle)) {
        // The corners of a small panel are closer together than the room round their marks: the nearest is meant.
        const from = (h: HTMLElement) => { const r = h.getBoundingClientRect(); return Math.hypot(r.left + r.width / 2 - e.clientX, r.top + r.height / 2 - e.clientY); };
        const all = [...e.currentTarget.querySelectorAll<HTMLElement>('.handle.lay')].sort((a, b) => from(a) - from(b));
        const [kind, at] = (all[0]?.dataset.handle ?? handle).split('-');
        if (kind === 'far') startFar(e, +at);
        else startCorner(e, ['nw', 'ne', 'se', 'sw'].indexOf(at));
      } else if (handle.length === 1) startSide(e, handle);
      else startResize(e, handle);
      return;
    }
    const p = local(e);
    // The second and later presses of a quick run at one place, where components are drawn over each
    // other: each picks the one under the one the run is at, and after the lowest the project's layers.
    // Pressed on what is selected, a drag still moves it, whatever is over it: only a click that does not
    // move goes on down the run. A click and then a drag would otherwise move a layer over a component
    // the click had just picked.
    if (n > 1 && series.current) {
      const under = layersAt(p.x, p.y);
      if (under.length > 1 || (under.length === 1 && layered)) {
        e.preventDefault();
        const at = under.findIndex(b => pickKey(b) === series.current);
        const toLayers = layered && at === under.length - 1, next = under[(at + 1) % under.length];
        const mine = under.find(b => pickKey(b) === selKey());
        if (mine) {
          return startDrag(e, mine.instance, mine.key.split('.')[0], null, () => {
            if (!toLayers) {
              series.current = pickKey(next);
              return pick(next);
            }
            series.current = '';
            void pickedAt(p, stage).then(([id]) => id && select(id));
          });
        }
        if (toLayers) return pressLayers(e, p, 1);
        series.current = pickKey(next);
        pick(next);
        startDrag(e, next.instance, next.key.split('.')[0], null);
        return;
      }
    }
    let hit = hitTest(p.x, p.y, k, onPage);
    if (layered && (!hit || (n > 1 && !series.current))) return pressLayers(e, p, n);
    if (!hit) {
      series.current = '';
      select(null);
      return;
    }
    e.preventDefault();
    // A run of presses starts at what is selected where it is under the press, otherwise at what the
    // press picks: the one on top.
    const mineKey = selKey();
    series.current = mineKey && layersAt(p.x, p.y).some(b => pickKey(b) === mineKey) ? mineKey : pickKey(hit);
    const sel = getState().sel;
    // Pressed inside what is selected, where another component is drawn over it: the press holds what
    // is selected, so a drag moves it; a click that does not move picks the one on top.
    let instead: Bound | null = null;
    if (sel.inst && hit.instance !== sel.inst) {
      const mine = hitTest(p.x, p.y, k, b => onPage(b) && b.instance === sel.inst);
      if (mine && (!multiPanel(sel.inst) || panelOf(sel) === mine.key.split('.')[0])) {
        instead = hit;
        hit = mine;
      }
    }
    const pk = hit.key.split('.')[0], multi = multiPanel(hit.instance);
    const was = sel.inst === hit.instance && (!multi || panelOf(sel) === pk);
    setState({ screen: hit.screen });
    if (!was) select(hit.instance, multi || hit.instance === 'wallpaper' ? pk : null);
    const held = hit;
    const part = was && held.key.includes('.') && !!instOf(held.instance)?.parts?.some(p => p.key === held.key);
    startDrag(e, hit.instance, pk, part ? hit.key : null, instead);
  };
  // A press on the project's picture (scenepointer.ts): the runs of presses there are its own.
  const pressLayers = (e: ReactPointerEvent, p: { x: number; y: number }, count: number) => {
    e.preventDefault();
    series.current = '';
    press({ p, size: stage, event: e.nativeEvent, count });
  };
  // What a click picks: a component, or one of its panels where it has several, or a layer.
  const pick = (b: Bound) => {
    setState({ screen: b.screen });
    select(b.instance, multiPanel(b.instance) || b.instance === 'wallpaper' ? b.key.split('.')[0] : null);
  };
  // The right button on a component: it is picked, and the commands that change the order its
  // theme's components are drawn in open where the pointer is.
  const [menu, setMenu] = useState<ItemAt | null>(null);
  const onContext = async (e: ReactMouseEvent) => {
    e.preventDefault();
    if (dragRef.current || signIn || area || weighing || meshing || shaping) return;
    if (bones) {
      const [what, bone, at] = (e.target as Element).closest<HTMLElement>('[data-mark]')?.dataset.mark?.split(' ') ?? [], layer = boneLayer();
      if (!bone || !layer) return;
      const one = { chain: bone, at: what === 'joint' ? Math.max(0, +at - 1) : +at };
      pickBone(layer.id, one);
      return setMenu({ x: e.clientX, y: e.clientY, id: layer.id, bone, at: one.at });
    }
    const p = local(e), hit = hitTest(p.x, p.y, k, b => onPage(b) && b.instance !== 'wallpaper');
    if (!hit) {
      const x = e.clientX, y = e.clientY, id = layered ? (await pickedAt(p, stage))[0] : undefined;
      if (!id) return;
      const { sel, also } = getState();
      if (sel.inst !== id && !also.includes(id)) select(id);
      return setMenu({ x, y, id });
    }
    if (getState().sel.inst !== hit.instance) pick(hit);
    setMenu({ x: e.clientX, y: e.clientY, id: hit.instance });
  };

  // A gesture's steps, from its first move of 3 pixels or more. Each step is shown where the pointer
  // is about to be (ahead): what the page draws reaches the screen a frame or two after the pointer,
  // which Windows draws at once. Where the pointer rests, and where it is let go, the step is shown
  // where it is, which is what the gesture sets. Esc gives it up, and does nothing else.
  function track(onMoveTo: (dx: number, dy: number, ev: PointerEvent) => void, onEnd: (moved: boolean, cancelled: boolean) => void, x0: number, y0: number) {
    let moved = false, rest = 0, last: PointerEvent | null = null, early = false;
    // The step at the pointer itself, where one ahead of it was shown.
    const settleStep = () => {
      clearTimeout(rest);
      if (early && last) onMoveTo(last.clientX - x0, last.clientY - y0, last);
      early = false;
    };
    const move = (ev: PointerEvent) => {
      const dx = ev.clientX - x0, dy = ev.clientY - y0;
      if (!moved && Math.hypot(dx, dy) < 3) return;
      moved = true;
      last = ev;
      const p = ahead(ev);
      clearTimeout(rest);
      early = p.x !== ev.clientX || p.y !== ev.clientY;
      onMoveTo(p.x - x0, p.y - y0, ev);
      if (early) rest = window.setTimeout(settleStep, REST_MS);
    };
    const stop = () => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      window.removeEventListener('pointercancel', up);
      window.removeEventListener('keydown', key, true);
    };
    const up = () => {
      stop();
      settleStep();
      onEnd(moved, false);
    };
    const key = (ev: KeyboardEvent) => {
      if (ev.key !== 'Escape') return;
      ev.preventDefault();
      ev.stopPropagation();
      stop();
      clearTimeout(rest);
      onEnd(moved, true);
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', up);
    window.addEventListener('pointercancel', up);
    window.addEventListener('keydown', key, true);
  }

  // The other panels on the same display, which a dragged one snaps to.
  const othersOf = (inst: string, pk: string, screen: number) => {
    const own = boundOf(inst, pk, screen);
    return pv.bounds
      .filter(b => onPage(b) && (b.instance !== 'wallpaper' ? /^p\d+$/.test(b.key) : signIn) && !(b.instance === inst && b.key === pk) && b.screen === own?.screen)
      .map(b => rectOf(b, k));
  };

  // The end of a drag or resize: what it set is written, and the stage keeps showing the moved
  // component (or, where its lift never came, its marks) until the picture drawn with it arrives.
  // Steps drawn live are kept as they are. Given up, it is shown where it was, and what was drawn live is put back.
  const finish = (inst: string, last: Record<string, string> | null, lf: Lifting | null, gesture: number, cancelled: boolean) => {
    lf?.end();
    if (cancelled) {
      if (!lf || lf.live) cancelGesture(gesture);
      return settle();
    }
    if (last && lf && (lf.lift || !lf.live)) {
      dropLive(gesture);
      const seq = setValues(inst, last, gesture);
      setDrag(d => (d ? { ...d, settling: seq } : null));
    } else {
      endGesture();
      settle();
    }
  };
  const canLift = (inst: string, pk: string, g: Geometry) => inst !== 'wallpaper' && copiesOf(inst, pk) === 1 && !hangsOff(g);

  // `from`: a move let go a moment ago and pressed again before its exact picture came. This drag
  // goes on from where that one was let go, reckoned as it was and moving the same lift.
  // `instead`: what a click that does not move picks, or does.
  function startDrag(e: ReactPointerEvent, inst: string, pk: string, partOnClick: string | null, instead: Bound | (() => void) | null = null, from: Drag | null = null) {
    const screen = getState().screen, g = from ? from.g : geometry(inst, pk, k, stage, screen, step);
    if (!g) return;
    const x0 = from ? from.left - g.r.left : 0, y0 = from ? from.top - g.r.top : 0;
    if (from) setDrag({ ...from, settling: undefined });
    const others = othersOf(inst, pk, screen);
    const gesture = newGesture();
    let last: Record<string, string> | null = null, latest: [number, number, boolean, boolean] | null = null;
    const show = (dx: number, dy: number, shift: boolean, free: boolean) => {
      latest = [dx, dy, shift, free];
      // Shift keeps to the axis it has moved along most; Ctrl drags without snapping.
      if (shift) {
        if (Math.abs(dx) >= Math.abs(dy)) dy = 0;
        else dx = 0;
      }
      const place = placeDragged(g, x0 + dx, y0 + dy, { free, others });
      last = wholePlacement(inst, pk, g, { [pk + '.anchor']: place.anchor, [pk + '.offset-x']: String(place.ox), [pk + '.offset-y']: String(place.oy) });
      const at = middleMoved(g, place.left - g.r.left, place.top - g.r.top);
      setDrag({ inst, pk, g, lift: lf.lift, left: place.left, top: place.top, anchor: place.anchor, col: place.col, row: place.row, bx: place.bx, by: place.by,
        rx: place.rx, ry: place.ry, lines: place.lines, readout: placeText(g, at, place.ox, place.oy), view: from ? from.view : viewKey });
      setDraft({ inst, values: { ...last, '#x': at.x.toFixed(digitsOf(g.step)), '#y': at.y.toFixed(digitsOf(g.step)) } });
      lf.step(last);
    };
    const lf = lifting(inst, !from && canLift(inst, pk, g), gesture, () => latest && show(...latest), from?.lift);
    track((dx, dy, ev) => show(dx, dy, ev.shiftKey, ev.ctrlKey), (moved, cancelled) => {
      // Back to waiting for the picture it was let go for.
      if (from && (!moved || cancelled)) {
        lf.end();
        return setDrag(from);
      }
      if (!moved) {
        lf.end();
        settle();
        if (cancelled) return;
        if (typeof instead === 'function') instead();
        else if (instead) pick(instead);
        else if (partOnClick) select(inst, partOnClick);
        return;
      }
      finish(inst, last, lf, gesture, cancelled);
    }, e.clientX, e.clientY);
  }

  function startResize(e: ReactPointerEvent, handle: string) {
    const sel = getState().sel, inst = sel.inst;
    if (!inst || !instOf(inst)) return;
    const pk = panelKey(sel), g = geometry(inst, pk, k, stage, getState().screen, step);
    if (!g) return;
    // A part its program places itself has no size yet: the height it is drawn at, in percent of its display's.
    const a = adjustment(inst, pk + '.size'), s0 = placedByProgram(inst, pk) ? roundTo((g.r.height / g.H) * 100, g.step) : +(a ? a.value : 10);
    const lo = a ? a.min : 1, hi = a ? a.max : 50;
    // A layer filling the picture has no corner to keep: it grows about the point it is held by.
    const full = inst === 'wallpaper' && valueOf(inst, pk + '.anchor') === 'full';
    const origin = full ? { x: g.rx, y: g.ry } : fixedCorner(g, handle);
    // As large and as small as keeps a quarter of it (or of the display) on its display and it no larger
    // than it may be (geometry.ts scaleRange); never so that the first move
    // jumps away from the size it has.
    const [least, most] = full ? [0, Infinity] : scaleRange(g, origin);
    const top = full ? hi : Math.max(s0, lo, Math.min(hi, roundTo(Math.floor((s0 * most) / g.step + 1e-9) * g.step, g.step)));
    const bottom = full ? lo : Math.min(s0, Math.max(lo, roundTo(Math.ceil((s0 * least) / g.step - 1e-9) * g.step, g.step)));
    // How far along the box's diagonal the pointer is, from the fixed corner; the size follows it.
    const rs = stageRef.current!.getBoundingClientRect();
    const far = full ? { x: origin.x === g.r.left ? g.r.left + g.r.width : g.r.left, y: origin.y === g.r.top ? g.r.top + g.r.height : g.r.top } : cornerOf(g, handle);
    const dx0 = far.x - origin.x || 1, dy0 = far.y - origin.y || 1, len = dx0 * dx0 + dy0 * dy0;
    const along = (x: number, y: number) => ((x - rs.left - origin.x) * dx0 + (y - rs.top - origin.y) * dy0) / len;
    const t0 = Math.max(0.05, along(e.clientX, e.clientY));
    const gesture = newGesture();
    let last: Record<string, string> | null = null, latest: [number, number] | null = null;
    const show = (x: number, y: number) => {
      latest = [x, y];
      const size = clamp(roundTo((s0 * along(x, y)) / t0, g.step), bottom, top);
      const scale = size / s0;
      last = { [pk + '.size']: String(size) };
      if (full) last[pk + '.anchor'] = 'center';
      else {
        const o = offsetsScaledAbout(g, origin, scale);
        last[pk + '.offset-x'] = String(o.ox);
        last[pk + '.offset-y'] = String(o.oy);
      }
      last = wholePlacement(inst, pk, g, last);
      setDrag({ inst, pk, g, lift: lf.lift, left: g.r.left, top: g.r.top, scale, origin, readout: tr('canvas.size', { size: size.toFixed(digitsOf(g.step)) }), view: viewKey });
      const at = middleMoved(g, 0, 0, scale, origin);
      setDraft({ inst, values: { ...last, '#x': at.x.toFixed(digitsOf(g.step)), '#y': at.y.toFixed(digitsOf(g.step)) } });
      lf.step(last);
    };
    const lf = lifting(inst, canLift(inst, pk, g), gesture, () => latest && show(...latest));
    track((dx, dy) => show(e.clientX + dx, e.clientY + dy), (moved, cancelled) => {
      if (!moved) {
        lf.end();
        return settle();
      }
      finish(inst, last, lf, gesture, cancelled);
    }, e.clientX, e.clientY);
  }

  // A side of a box moved: the panel's width or height changes, the side across from it stays
  // where it is, and what the panel holds is laid out again in the new box. Not lifted, as the
  // picture changes rather than moves: the logon screen's drawing follows the pointer. On a turned
  // panel the side moves along the way it faces once turned, and on a tilted one it is seen under the
  // pointer. The width and height go by hundredths of an em.
  function startSide(e: ReactPointerEvent, handle: string) {
    const sel = getState().sel, inst = sel.inst;
    if (!inst || !instOf(inst)) return;
    const pk = panelKey(sel), g = geometry(inst, pk, k, stage, getState().screen, step);
    if (!g) return;
    const across = handle === 'e' || handle === 'w', attr = across ? 'width' : 'height';
    const a = adjustment(inst, pk + '.' + attr);
    if (!a) return;
    // 1 em on the stage: the panel's size is in percent of its display's height.
    const size = +valueOf(inst, pk + '.size') || 10, em = (size / 100) * g.H;
    const length = across ? g.fr.width : g.fr.height;
    // A box as large as what it holds (0) starts from how large that is drawn.
    const v0 = +a.value > 0 ? +a.value : em > 0 ? roundTo(length / em, 0.01) : 1;
    const near = handle === 'e' || handle === 's';  // the left or top edge stays
    const angles = anglesOf(inst, pk), least = Math.max(a.min, 0.1);
    const gesture = newGesture();
    let last: Record<string, string> | null = null;
    track((x, y) => {
      const grown = sideGrown(g, across, near, { x, y }, size, angles, least * em, a.max * em);
      const v = clamp(roundTo(v0 + grown / (em || 1), 0.01), least, a.max);
      // The side across stays.
      const { box, tilt, ox, oy, plane } = sideMoved(g, across, near, (v - v0) * em, size, angles);
      last = { [pk + '.' + attr]: String(v) };
      if (across || g.turn || g.tilt) last[pk + '.offset-x'] = String(ox);
      if (!across || g.turn || g.tilt) last[pk + '.offset-y'] = String(oy);
      if (plane) last[pk + '.plane'] = plane;
      setDrag({ inst, pk, g, lift: null, left: box.left, top: box.top, box, tilt, readout: tr(across ? 'canvas.width' : 'canvas.height', { value: v.toFixed(2) }), view: viewKey });
      setDraft({ inst, values: last });
      liveSet(inst, last, gesture);
    }, (moved, cancelled) => {
      if (!moved) return settle();
      finish(inst, last, null, gesture, cancelled);
    }, e.clientX, e.clientY);
  }

  // A corner of a panel dragged on its own (p1.plane): the panel lies as its four corners say, the other three
  // staying where they are, and its reflection goes with it. Shift keeps to the axis it has moved along most. Where
  // it could not lie so -- seen from behind, or with a corner past the eye -- it stays as it last could.
  function startCorner(e: ReactPointerEvent, i: number) {
    const sel = getState().sel, inst = sel.inst, pk = panelKey(sel), g = inst ? geometry(inst, pk, k, stage, getState().screen, step) : null;
    if (!inst || !g || i < 0) return;
    const quad = planeCorners(g), gesture = newGesture();
    let last: Record<string, string> | null = null;
    track((dx, dy, ev) => {
      const way = ev.shiftKey ? (Math.abs(dx) >= Math.abs(dy) ? [dx, 0] : [0, dy]) : [dx, dy];
      const p = { x: quad[i].x + way[0], y: quad[i].y + way[1] }, on = cornersTo(g, quad.map((q, j) => (j === i ? p : q)));
      if (!on) return;
      last = { [pk + '.plane']: on.plane, [pk + '.offset-x']: String(on.ox), [pk + '.offset-y']: String(on.oy) };
      setDrag({ inst, pk, g, lift: null, left: on.box.left, top: on.box.top, box: on.box, tilt: on.tilt, readout: cornerText(g, p), view: viewKey });
      setDraft({ inst, values: last });
      liveSet(inst, last, gesture);
    }, (moved, cancelled) => {
      if (!moved) return settle();
      finish(inst, last, null, gesture, cancelled);
    }, e.clientX, e.clientY);
  }
  // A far corner of its reflection, at the start (0) or the end (1) of the edge it is mirrored across
  // (p1.reflection-plane): the edge stays, and so does the line the other far corner is on (tilt.ts lieTo).
  function startFar(e: ReactPointerEvent, which: number) {
    const sel = getState().sel, inst = sel.inst, pk = panelKey(sel), g = inst ? geometry(inst, pk, k, stage, getState().screen, step) : null;
    if (!inst || !g?.mirror) return;
    const mirror = g.mirror, from = mirrorQuad(mirror, g.fr, g.tilt)[3 - which], gesture = newGesture();
    let last: Record<string, string> | null = null;
    track((dx, dy, ev) => {
      const way = ev.shiftKey ? (Math.abs(dx) >= Math.abs(dy) ? [dx, 0] : [0, dy]) : [dx, dy];
      const p = { x: from.x + way[0], y: from.y + way[1] }, on = farCornerTo(g, which, p);
      if (!on) return;
      last = { [pk + '.reflection-plane']: on.text };
      setDrag({ inst, pk, g, lift: null, left: g.fr.left, top: g.fr.top, box: g.fr, tilt: g.tilt, mirror: { ...mirror, lie: on.lie }, readout: cornerText(g, p), view: viewKey });
      setDraft({ inst, values: last });
      liveSet(inst, last, gesture);
    }, (moved, cancelled) => {
      if (!moved) return settle();
      finish(inst, last, null, gesture, cancelled);
    }, e.clientX, e.clientY);
  }
  // Where a panel moved to these offsets is, as its position fields say it: its middle on the display, or, pinned,
  // how far it is from where it is pinned.
  const placeText = (g: Geometry, at: { x: number; y: number }, ox: number, oy: number) => {
    const m = pinnedMargin(g);
    return g.pin ? centreText(m.x + ox, m.y + oy, digitsOf(g.step)) : centreText(at.x, at.y, digitsOf(g.step));
  };
  const cornerText = (g: Geometry, p: { x: number; y: number }) => centreText(((p.x - g.f.left) / g.W) * 100, ((p.y - g.f.top) / g.H) * 100, digitsOf(g.step));

  // The knob above a panel turns it about the middle of its box, following the pointer round. Shift
  // keeps to steps of 15 degrees; otherwise it stops at the quarter turns it comes within 3 degrees
  // of, unless Ctrl is held. The panel turns about the point its anchor holds (boxview.cpp), so the
  // offsets carry that point round the middle with it (offsetsTurnedTo). Lifted where it can be, as a
  // move is: the stage turns the component's own layer at once, and the native side draws it turned
  // exactly when the turn ends. Not with a reflection that stays upright: it would turn with the layer,
  // and lean the other way once let go. Nor when it is tilted: it turns in its own plane, which the pointer
  // is followed on, and not in the stage's as its layer would.
  function startTurn(e: ReactPointerEvent) {
    const sel = getState().sel, inst = sel.inst;
    if (!inst || !instOf(inst)) return;
    const pk = panelKey(sel), g = geometry(inst, pk, k, stage, getState().screen, step);
    if (!g || !adjustment(inst, pk + '.rotate')) return;
    const rs = stageRef.current!.getBoundingClientRect();
    const about = middleOf(g.fr);
    const angle = (ev: { clientX: number; clientY: number }) => {
      const p = flatOn(g, { x: ev.clientX - rs.left, y: ev.clientY - rs.top });
      return (Math.atan2(p.y - about.y, p.x - about.x) * 180) / Math.PI;
    };
    const a0 = angle(e), t0 = g.turn;
    const gesture = newGesture();
    let shifted = false;  // a step has moved the offsets: the ones after it, back at the turn it had too, say them
    let last: Record<string, string> | null = null, latest: [number, number, PointerEvent] | null = null;
    const show = (x: number, y: number, ev: PointerEvent) => {
      latest = [x, y, ev];
      let turn = t0 + angle({ clientX: x, clientY: y }) - a0;
      if (ev.shiftKey) turn = Math.round(turn / 15) * 15;
      else {
        turn = Math.round(turn);
        const quarter = Math.round(turn / 90) * 90;
        if (!ev.ctrlKey && Math.abs(turn - quarter) <= 3) turn = quarter;
      }
      turn = wrapTurn(turn);
      last = { [pk + '.rotate']: String(turn) };
      const o = offsetsTurnedTo(g, turn), was = shownOffset(g);
      if (o.ox !== was.ox || o.oy !== was.oy) shifted = true;
      if (shifted) Object.assign(last, { [pk + '.offset-x']: String(o.ox), [pk + '.offset-y']: String(o.oy) });
      if (o.plane) last[pk + '.plane'] = o.plane;
      setDrag({ inst, pk, g, lift: lf.lift, left: g.r.left, top: g.r.top, turn, about, readout: tr('canvas.rotate', { value: String(turn) }), view: viewKey });
      setDraft({ inst, values: last });
      lf.step(last);
    };
    const of = instOf(inst), upright = !!of && 'groups' in of && mirrorsUpright(of.groups, of.settings);
    const lf = lifting(inst, !upright && !g.tilt && canLift(inst, pk, g), gesture, () => latest && show(...latest));
    track((dx, dy, ev) => show(e.clientX + dx, e.clientY + dy, ev), (moved, cancelled) => {
      if (!moved) {
        lf.end();
        return settle();
      }
      finish(inst, last, lf, gesture, cancelled);
    }, e.clientX, e.clientY);
  }

  /* --- the marks --- */
  const sel = s.sel;
  const whole = !!sel.inst && multiPanel(sel.inst) && !panelOf(sel);
  const pk = panelKey(sel);
  // The selected panel's box as if not turned, how far it is turned about its middle, and how it is tilted.
  let selRect: Rect | null = null, partRect: Rect | null = null, selTurn = 0, selTilt: Tilt | null = null;
  // On its 3D transform page, a panel laid by its corners is held by those, and its reflection, once laid too, by
  // its far ones.
  const laying = !!sel.inst && /^p\d+\.tilt$/.test(sel.part ?? '') && isLaid(sel.inst, pk);
  let reflected: { x: number; y: number }[] | null = null, around: Rect | null = null;
  if (sel.inst && k) {
    if (whole) {
      const all = panelBounds(sel.inst);
      if (all.length) selRect = rectOf(unionOf(all), k);
    } else {
      const b = boundOf(sel.inst, pk, s.screen);
      if (b) {
        selRect = rectOf(boxOf(b), k);
        selTurn = b.rotate ?? 0;
        selTilt = tiltIn(b, k);
        const pb = sel.part && sel.part.includes('.') ? boundOf(sel.inst, sel.part, s.screen) : undefined;
        if (pb) partRect = rectOf(pb, k);
      }
    }
  }
  // While dragging, the box is where the panel is going.
  if (drag && selRect && drag.inst === sel.inst) {
    const fr = drag.g.fr;
    selTurn = drag.g.turn;
    selTilt = drag.g.tilt;
    if (drag.box) {
      selRect = drag.box;
      selTilt = drag.tilt ?? null;
    } else if (drag.turn != null) {
      selRect = fr;
      selTurn = drag.turn;
    } else if (drag.scale != null) {
      // Scaled about a point, its box keeps its turn about its middle, which moves with the rest.
      const sc = drag.scale, o = drag.origin ?? { x: drag.g.rx, y: drag.g.ry };
      const cx = o.x + (fr.left + fr.width / 2 - o.x) * sc, cy = o.y + (fr.top + fr.height / 2 - o.y) * sc;
      selRect = { left: cx - (fr.width * sc) / 2, top: cy - (fr.height * sc) / 2, width: fr.width * sc, height: fr.height * sc };
      selTilt = scaled(selTilt, sc);
    } else selRect = { ...fr, left: fr.left + drag.left - drag.g.r.left, top: fr.top + drag.top - drag.g.r.top };
    partRect = null;
  }
  if (laying && selRect) {
    const b = boundOf(sel.inst!, pk, s.screen), of = drag?.inst === sel.inst ? drag : null;
    const was = of ? of.g.fr : b && rectOf(boxOf(b), k), a = of ? of.g.around : b && aroundOf(b, k);
    if (was && a) {
      // Both go with the panel's box.
      const to = middleOf(selRect), at = middleOf(was), dx = to.x - at.x, dy = to.y - at.y;
      const m = isReflectionLaid(sel.inst!, pk) ? (of ? of.mirror ?? of.g.mirror : mirrorIn(b!, k)) : null;
      around = { ...a, left: a.left + dx, top: a.top + dy };
      if (m) reflected = mirrorQuad({ ...m, from: { x: m.from.x + dx, y: m.from.y + dy } }, selRect, selTilt);
    }
  }
  // Corners scale a panel unless it says it cannot be resized (a format 2 panel without a size
  // to set); sides change the width or height of one whose box changes apart.
  const scales = !!sel.inst && (sel.inst === 'wallpaper' || !!adjustment(sel.inst, pk + '.size'));
  const sides = !!sel.inst && !!adjustment(sel.inst, pk + '.width');
  // A component's panel can be turned (p1.rotate): a knob above its box.
  const turns = !!sel.inst && sel.inst !== 'wallpaper' && !!adjustment(sel.inst, pk + '.rotate');
  const hover = s.hover;
  const hoverRects: { r: Rect; turn: number; tilt: Tilt | null }[] = [];
  if (hover && !drag && instOf(hover.inst) && k) {
    for (const b of panelBounds(hover.inst)) {
      if (!onPage(b) || (hover.pk && b.key !== hover.pk)) continue;
      if (sel.inst === hover.inst && (!multiPanel(hover.inst) || !panelOf(sel) || panelKey(sel) === b.key)) continue;
      hoverRects.push({ r: rectOf(boxOf(b), k), turn: b.rotate ?? 0, tilt: tiltIn(b, k) });
    }
  }
  // Above the box, or below it near the top; from its left edge, or from its right edge on the
  // right half of the stage, so the text stays on the stage.
  const readoutStyle = (r: Rect): CSSProperties => ({
    ...(r.left + r.width / 2 > stage.width / 2 ? { right: Math.max(4, stage.width - r.left - r.width - 6) } : { left: Math.max(4, r.left - 6) }),
    top: r.top - 6 - 26 < 4 ? r.top + r.height + 12 : r.top - 6 - 26,
  });

  /* --- the lifted component --- */
  // What is shown lifted: a drag's component, or else one being warmed, as long as its lift is of the
  // picture shown.
  const warming = !drag && warm && warm.lift.rev === pv.rev ? warm : null;
  const moving = drag ?? (warming && warmAt(warming, viewKey));
  const lifted = moving?.lift ?? null;
  // The glass of the picture a drag started from, which its lift was made from, and of the panels drawn
  // from frames. The picture drawn with the result comes while the lift is still shown, its glass where
  // the component went: that glass moved by the drag as well would stand off by as much again for a frame.
  const startGlass = useRef<PictureGlass[]>([]);
  if (!drag) startGlass.current = [pv.shownGlass, ...pv.moving.map(p => framesGlass.current.get(p)).filter(g => !!g)];
  let sprite: CSSProperties | null = null, rest: CSSProperties | null = null, cut: CSSProperties | null = null;
  let back: (width: number) => CSSProperties | undefined = () => undefined;
  const blend = moving ? pv.blends[moving.inst] : undefined;  // the lifted component's (blend.ts)
  if (lifted && moving) {
    // Cut at the edges of the panel's own display: on a wall, what goes past them is not drawn on
    // the next one.
    const f = moving.g.f;
    cut = { clipPath: `inset(${f.top}px ${stage.width - f.left - f.width}px ${stage.height - f.top - f.height}px ${f.left}px)` };
    const multi = multiPanel(moving.inst), r = moving.g.r, W = stage.width, H = stage.height, m = 8;
    const transform = moving.turn != null ? `rotate(${moving.turn - moving.g.turn}deg)`
      : moving.scale != null ? `scale(${moving.scale})` : `translate(${moving.left - r.left}px, ${moving.top - r.top}px)`;
    const origin = moving.turn != null && moving.about ? moving.about : moving.origin ?? { x: moving.g.rx, y: moving.g.ry };
    sprite = {
      transform,
      transformOrigin: `${origin.x}px ${origin.y}px`,
      ...(multi ? { clipPath: `inset(${r.top - m}px ${W - r.left - r.width - m}px ${H - r.top - r.height - m}px ${r.left - m}px)` } : {}),
    };
    // The same the other way, in the pixels of the picture the glass is of, `width` wide, for what covers the
    // glass to stay where it is.
    if (lifted.cover)
      back = width => {
        const q = width / W, t = new DOMMatrix(transform);
        const way = new DOMMatrix().scale(q).translate(origin.x, origin.y).multiply(t).translate(-origin.x, -origin.y).scale(1 / q).inverse();
        return { transform: `matrix(${way.a}, ${way.b}, ${way.c}, ${way.d}, ${way.e}, ${way.f})`, transformOrigin: '0 0' };
      };
    if (multi) {
      const l = r.left - m, tp = r.top - m, rr = r.left + r.width + m, b = r.top + r.height + m;
      rest = { clipPath: `path(evenodd, "M0 0 H${W} V${H} H0 Z M${l} ${tp} H${rr} V${b} H${l} Z")` };
    }
  }

  // What only the lock screen has: the components, the wallpaper's own picture. While an area is made nothing lies
  // over the picture.
  const lockShown = !signIn && !area;
  // The panels drawn from frames, from the bottom up, all of them over the picture of the others: those that move
  // and whatever lies over one (livepanels.h). The lifted component is where its own are, or under them all; those
  // of the picture that are over it stay over it, unless it is over the picture itself.
  // Where the wallpaper is in pieces, each of its levels has its own: a picture, those drawn from frames, and
  // the lifted component if it is there, under the piece that comes next (media.tsx ScenePiece).
  const levelOf = (inst: string) => Math.min(pv.shownPieces, pv.shownLevels[inst] ?? 0);
  const framedAt = (level: number) => (lockShown && pv.url && !s.lock ? [...pv.leaving, ...pv.moving].filter(p => levelOf(p.slice(0, p.lastIndexOf('.'))) === level) : []);
  const liftedLevel = moving ? levelOf(moving.inst) : 0;
  const ownFrames = moving ? framedAt(liftedLevel).findIndex(p => p.startsWith(moving.inst + '.')) : -1;
  const liftedOver = ownFrames >= 0, liftedAt = Math.max(0, ownFrames);
  const aboveLifted = lifted?.above && <img className="layer" src={lifted.above} alt="" draggable={false} />;
  const frames = (p: string) => (
    <MovingFrames key={p} theme={t.id} part={p} query={liveSize} hidden={!!lifted && !!moving && p.startsWith(moving.inst + '.')}
      rev={pv.rev} onFrame={onFrame} onGlass={onGlass}
      cover={pv.covers[p.slice(0, p.lastIndexOf('.'))]} />
  );

  const wallpaper = t.wallpaper;
  // A plugin's program draws its frames as a scene's renderer does (its settings come as a scene's), and
  // so does a web wallpaper's page in web.exe.
  const scene = (wallpaper.kind === 'scene' || wallpaper.kind === 'plugin' || wallpaper.kind === 'web') && wallpaper.scene || pv.animated && { static: false };
  // A picture in pieces comes as a frame that does not move, under the picture without them until it is there.
  const divided = !scene && pv.pieces + pv.shownPieces > 0 && { static: true };
  const frame = scene || divided;
  useEffect(() => () => stageFrame(false), [t.id, !!frame]);
  const video = wallpaper.kind === 'video' && !!wallpaper.video && pv.shownLayer && !scene && !signIn;
  // The still under the sketch of the sign-in screen, as large as the stage, through shared memory (media.tsx).
  const signInStill = useFetched(signIn ? lockUrl(t.id, 'still', `w=${Math.max(640, pv.width)}&r=${t.revision}`) : '');
  const m = screenOf(t.id);
  // The components with `level` of the wallpaper's pieces under them.
  // Components at one level have no layer between them, so that all of them are over a layer or none.
  // The background is under all of them, and not in the stack.
  const stack = s.open?.stack ?? [], eyedAt = uncovered ? stack.findIndex(i => uncovered.includes(i.id)) : -1;
  const covering = (level: number) => !!uncovered && stack.some((i, n) => n > eyedAt && i.kind === 'component' && levelOf(i.id) === level);
  const componentsAt = (level: number) => {
    const framed = framedAt(level), here = liftedLevel === level ? lifted : null;
    return (
      <>
        {/* The components' glass, over the wallpaper playing here, where the picture is the
            components alone and so has nothing under its glass (glass.tsx); the one lifted
            carries its own with it, below. */}
        {lockShown && pv.url && pv.shownLayer && (
          <GlassLayer glass={pv.shownGlass.glass.filter(g => levelOf(g.instance) === level && (!lifted || g.instance !== moving?.inst))}
            width={pv.shownGlass.width} height={pv.shownGlass.height} covers={pv.covers} />
        )}
        {lockShown && pv.urls[level] && <Picture url={pv.urls[level]} hidden={!!here} />}
        {here && <img className="layer" src={here.base} alt="" draggable={false} />}
        {level === (s.addUnder && s.project ? 0 : pv.shownPieces) && lockShown && s.adding && s.addHover && pv.width > 0 && (
          <Ghost key={s.addHover} id={s.addHover} under={s.addUnder && !!s.project} width={pv.width} height={pv.height} tick={s.tick} />
        )}
        {(framed.length > 0 || here) && (
          // The panels that move -- with the sound, or on their own -- those that blend with a
          // wallpaper playing here, and those over any of them, left out of the picture and drawn from
          // frames over it, not while the lock-screen preview covers the page; and the component being dragged with a lift, at
          // the place among them where it lies once drawn again. Its own frames are hidden meanwhile
          // rather than taken away, so that they are there again, with one of where it went, in the
          // frame the lift goes.
          <div className="live-panels" aria-hidden="true">
            {here && liftedOver && aboveLifted}
            {[
              ...framed.slice(0, here ? liftedAt : 0).map(frames),
              here && moving && sprite && (
                <Fragment key="lifted">
                  {/* Under the layers over it, which stay where they are (covers.tsx). */}
                  {rest && <Covered by={here.cover} blend={blend}><img className="sprite" src={here.only} style={{ ...rest, mixBlendMode: blend }} alt="" draggable={false} /></Covered>}
                  {/* Its glass, moved with it: drawn alone over nothing, its picture has nothing under
                      its glass. Not cut at its display's edges as the picture is: a clip-path round it
                      would leave the glass nothing to see. */}
                  {startGlass.current.map((of, k) => (
                    <GlassLayer key={k} glass={of.glass.filter(g => g.instance === moving.inst)} width={of.width} height={of.height}
                      style={{ transform: sprite!.transform, transformOrigin: sprite!.transformOrigin }}
                      covers={here.cover ? { [moving.inst]: here.cover } : undefined} back={back(of.width)} />
                  ))}
                  <Covered by={here.cover} blend={blend}><div className="cut" style={{ ...cut, mixBlendMode: blend }}><img className="sprite" src={here.only} style={sprite} alt="" draggable={false} /></div></Covered>
                  {!liftedOver && aboveLifted}
                </Fragment>
              ),
              ...framed.slice(here ? liftedAt : 0).map(frames),
            ]}
          </div>
        )}
      </>
    );
  };
  return (
    <div className="stage-area">
      {pages.length > 1 && (
        <div className="stage-pages">
          <Segmented label={tr('canvas.pages')} value={page} onChange={v => showPage(v as typeof page)}
            options={[{ value: 'lock', label: tr('canvas.page.lock') }, { value: 'sign-in', label: tr('canvas.page.sign_in') }]} />
        </div>
      )}
      <div className={cx('well', space.on && 'movable', panning && 'panning')} ref={well} onPointerDownCapture={onWellDown} onMouseDown={e => { if (e.button === 1) e.preventDefault(); }}
        onAuxClick={e => { if (e.button === 1) e.preventDefault(); }}>
        {stage.width > 0 && (
          <div
            ref={stageRef}
            data-stage
            className={cx('stage', over && 'over', !!drag && !drag.settling && 'dragging', dropping && 'dropping', bones && `bones ${tool.mode}`, area && 'areas-on', (area || meshing) && areaTool.working > 0 && 'working')}
            style={{ left: stage.left, top: stage.top, width: stage.width, height: stage.height }}
            // A component dragged from the list of those to add goes where it is dropped, on the lock screen.
            onDragOver={e => {
              if (!e.dataTransfer.types.includes(DRAG_TYPE) || signIn) return;
              e.preventDefault();
              e.dataTransfer.dropEffect = 'copy';
              setDropping(true);
            }}
            onDragLeave={e => { if (!e.currentTarget.contains(e.relatedTarget as Node)) setDropping(false); }}
            onDrop={e => {
              setDropping(false);
              const id = e.dataTransfer.getData(DRAG_TYPE);
              if (!id) return;
              e.preventDefault();
              const r = e.currentTarget.getBoundingClientRect();
              addComponent(id, { x: (e.clientX - r.left) / r.width, y: (e.clientY - r.top) / r.height });
            }}
            onPointerDown={onDown}
            onContextMenu={onContext}
            onPointerMove={onMove}
            onPointerLeave={() => { if (area || weighing || meshing || sculpting || tool.mesh) pointPen(null); setOver(false); if (!dragRef.current) setHover(null); }}
          >
            {/* What the display shows, cut at its edges. */}
            <div className="view">
              {/* The sign-in screen: a sketch of Windows' own, under the program's frames. */}
              {signIn && (
                <div ref={sketch} className="signin-sketch">
                  <SignIn still={signInStill} />
                </div>
              )}
              {/* Paused while the lock screen preview covers the page: that preview runs a program of
                  its own, and this one, unasked for frames, is let go of by the window soon after
                  instead of drawing unseen beside it. Back on this page, it starts again. On the
                  sign-in page the same program shows the sign-in screen: what it draws over Windows'
                  own, placed where it is in the frame. */}
              {frame && pv.width > 0 && (
                <div className="layer" style={framePage === page ? undefined : { visibility: 'hidden' }}>
                  <SceneFrames theme={t.id} width={pv.frame.width} height={pv.frame.height} moving={motion() && !frame.static} front={characters} slots={pieces}
                    // Asked again when the page changes too, so that a frame of it comes where frames do not follow one another.
                    // A project's picture is drawn at the moment of the stage's time (Timeline.tsx), played or held.
                    refresh={pv.rev * 2 + (signIn ? 1 : 0)} paused={!!s.lock} clock={layered ? stageClock : undefined} still={!signIn}
                    query={signIn ? () => `&phase=credential&mock=${mocks(sketch.current)}` : layered ? () => (stageSound.sample ? '&sample=1' : '') + stageAsks() + inputAsks() : undefined}
                    onFrame={asked => { stageFrame(true); setFramePage(asked.includes('phase=credential') ? 'sign-in' : 'lock'); }}
                    onLayers={setPlaces} onBounds={rects => sceneBounds(rects as Bound[], pv.frame.width)} />
                </div>
              )}
              {video && <WallpaperVideo key={wallpaper.ref} wallpaper={wallpaper.ref} file={wallpaper.video} fit={t.fit} focus={t.focus} brightness={t.brightness} blur={t.blur} crossfade={t.crossfade} slices={wallSlices()} />}
              {Array.from({ length: frame ? MOST_PIECES + 1 : 1 }, (_, level) => (
                <Fragment key={level}>
                  {level <= pv.shownPieces && !covering(level) && componentsAt(level)}
                  {level < MOST_PIECES && frame && <ScenePiece slots={pieces} n={level} />}
                </Fragment>
              ))}
              {/* A plugin's characters, over the components, when its high character drawing is on
                  (SceneFrames shows and places it with each frame). */}
              {scene && wallpaper.kind === 'plugin' && <canvas ref={characters} className="characters" />}
              {lockShown && pv.previous && <Leaving url={pv.previous} />}
            </div>

            {!picking && <svg className="marks">
              {pv.screens.length > 1 && pv.screens.map((sc, i) => {
                const a = { x: sc.left * k + 0.5, y: sc.top * k + 0.5, width: Math.max(0, (sc.right - sc.left) * k - 1), height: Math.max(0, (sc.bottom - sc.top) * k - 1), fill: 'none' };
                return (
                  <g key={i}>
                    <rect {...a} stroke="rgba(0,0,0,.45)" strokeWidth={3} />
                    <rect {...a} stroke="rgba(255,255,255,.7)" strokeWidth={1} strokeDasharray="6 4" />
                  </g>
                );
              })}
              {drag && !drag.settling && drag.lines?.map((l, i) => <Guide key={i} {...l} />)}
            </svg>}

            {!picking && meshing && <AreaMarks width={stage.width} height={stage.height} />}
            {!picking && bones && <BoneMarks width={stage.width} height={stage.height} />}
            {!picking && area && <AreaMarks width={stage.width} height={stage.height} />}
            {!picking && layered && !bones && !area && <SceneMarks width={stage.width} height={stage.height} />}
            {!picking && !drag && lockShown && marked && <LayerMark key={marked.id} layer={marked} width={stage.width} height={stage.height} />}
            {!picking && hoverRects.map((h, i) => (h.tilt ? <TiltedBox key={i} r={h.r} turn={h.turn} tilt={h.tilt} pad={4} kind="hov" /> : <div key={i} className="box hov" style={pad(h.r, 4, h.turn)} />))}
            {!picking && partRect && <div className="box part" style={pad(partRect, 2)} />}
            {!picking && reflected && <ReflectionBox quad={reflected} held={!drag?.settling} />}
            {!picking && selRect && selTilt && laying && <TiltedBox r={selRect} of={around ?? undefined} turn={selTurn} tilt={selTilt} pad={0} kind="sel" lay names={['nw', 'ne', 'se', 'sw']} />}
            {!picking && selRect && selTilt && !laying && (
              <TiltedBox r={selRect} turn={selTurn} tilt={selTilt} pad={6} kind="sel" cursor={cursorAlong}
                names={drag?.settling ? [] : [...(scales ? HANDLES : []), ...(sides ? SIDES : [])].map(([name]) => name)}
                knob={turns && !drag?.settling ? tr('canvas.rotate_hint') : undefined} />
            )}
            {!picking && selRect && !selTilt && (
              <div className={cx('box', 'sel', (drag || calm()) && 'still')} style={pad(selRect, 6, selTurn)}>
                {!whole && !drag?.settling && scales && HANDLES.map(([name, at]) => <span key={name} data-handle={name} className="handle" style={{ ...at, cursor: cursorAt(name, selTurn) }} />)}
                {!whole && !drag?.settling && sides && SIDES.map(([name, at]) => <span key={name} data-handle={name} className="handle" style={{ ...at, cursor: cursorAt(name, selTurn) }} />)}
                {!whole && !drag?.settling && turns && (
                  <>
                    <span className="turn-stem" />
                    <span data-handle="turn" className="handle turn" title={tr('canvas.rotate_hint')} />
                  </>
                )}
              </div>
            )}
            {drag && !drag.settling && selRect && <div className="readout num" style={readoutStyle(covered(selRect, selTurn, selTilt))}>{drag.readout}</div>}
            {!picking && lockShown && <FocusMark width={stage.width} height={stage.height} />}
            {picking && <PickVeil picking={picking} width={stage.width} height={stage.height} />}
          </div>
        )}
      </div>
      {/* Which display's shape the stage has; other shapes are in the toolbar's lock screen preview. */}
      <div className="stage-foot">
        <Desktop16Regular />
        <span>{spanning() ? tr('settings.monitors.span') : `${displayName(m)} · ${ratioLabel(m.width, m.height)}`}</span>
        {signIn ? <span>· {tr('canvas.sign_in_note')}</span> : !s.lib!.settings.components && <span>· {tr('canvas.components_off')}</span>}
        {/* What drawing a project's picture costs, and why it is not shown as it is now. */}
        {layered && <StageCost />}
        {layered && s.stageWhy && <span className="warn" role="status">{s.stageWhy}</span>}
      </div>
      {/* How far the stage is zoomed; pressed, it is shown whole again. */}
      <div className="stage-zoom">
        <Button size="sm" variant="ghost" className="num" title={tr('canvas.zoom.tip')} aria-label={tr('canvas.zoom.label', { value: Math.round(view.zoom * 100) })}
          onClick={() => setView(FIT)}>
          {Math.round(view.zoom * 100)}%
        </Button>
      </div>
      <ItemMenu at={menu} onClose={() => setMenu(null)} />
    </div>
  );
}

// What drawing a project's picture costs: the graphics card's time for a frame and the memory its renderer
// takes, as it last said (media.tsx sceneCost), twice a second without going through React. Nothing while
// it has said nothing for a while, as when the stage is held.
const COST_MS = 500, COST_KEPT_MS = 12000;
function StageCost() {
  const line = useRef<HTMLSpanElement>(null);
  useEffect(() => {
    const show = () => {
      const el = line.current;
      if (!el) return;
      const { milliseconds, bytes, at } = sceneCost, fresh = at && performance.now() - at < COST_KEPT_MS;
      const text = fresh && bytes ? `· ${tr('canvas.cost', { ms: milliseconds.toFixed(1) })} · ${tr('canvas.memory', { mb: Math.round(bytes / (1 << 20)) })}` : '';
      if (el.textContent !== text) el.textContent = text;
    };
    show();
    const timer = window.setInterval(show, COST_MS);
    return () => window.clearInterval(timer);
  }, []);
  return <span ref={line} className="num stage-cost" />;
}

// Over the stage while a colour is picked: the stage as it was captured, frozen, and beside the
// pointer a magnified view of the pixels around it with the colour under it. A press picks that
// colour; a right press puts the pick away. Until the capture has arrived the stage shows through
// and a press does nothing.
const LOUPE_CELLS = 11, LOUPE_CELL = 10;
function PickVeil({ picking, width, height }: { picking: Picking; width: number; height: number }) {
  const frozen = useRef<HTMLCanvasElement>(null);
  const loupe = useRef<HTMLCanvasElement>(null);
  const [at, setAt] = useState<{ x: number; y: number } | null>(null);
  const pixels = picking.pixels, area = picking.area;
  useEffect(() => {
    if (pixels) frozen.current?.getContext('2d')?.putImageData(pixels, 0, 0);
  }, [pixels]);
  // The pixels around the pointer, a cell each, the one under it outlined.
  useEffect(() => {
    const c = loupe.current;
    if (!c || !pixels || !at) return;
    const ctx = c.getContext('2d')!, n = LOUPE_CELLS, half = (n - 1) / 2;
    const under = pixelAt({ pixels, area }, at.x, at.y), cx0 = under.px - half, cy0 = under.py - half;
    const cell = c.width / n;
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, c.width, c.height);
    for (let j = 0; j < n; j++) {
      for (let i = 0; i < n; i++) {
        const px = cx0 + i, py = cy0 + j;
        if (px < 0 || py < 0 || px >= pixels.width || py >= pixels.height) continue;
        const k = (py * pixels.width + px) * 4, d = pixels.data;
        ctx.fillStyle = `rgb(${d[k]},${d[k + 1]},${d[k + 2]})`;
        ctx.fillRect(Math.floor(i * cell), Math.floor(j * cell), Math.ceil(cell), Math.ceil(cell));
      }
    }
    const o = Math.round(half * cell), w = Math.round(cell);
    ctx.lineWidth = Math.max(1, Math.round(c.width / 110));
    ctx.strokeStyle = 'rgba(0,0,0,.7)';
    ctx.strokeRect(o - ctx.lineWidth * 1.5, o - ctx.lineWidth * 1.5, w + ctx.lineWidth * 3, w + ctx.lineWidth * 3);
    ctx.strokeStyle = '#fff';
    ctx.strokeRect(o - ctx.lineWidth * 0.5, o - ctx.lineWidth * 0.5, w + ctx.lineWidth, w + ctx.lineWidth);
  }, [pixels, area, at]);

  const where = (e: ReactPointerEvent) => {
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
    return { x: clamp(e.clientX - r.left, 0, width - 0.01), y: clamp(e.clientY - r.top, 0, height - 0.01) };
  };
  const size = LOUPE_CELLS * LOUPE_CELL, gap = 18, dpr = window.devicePixelRatio || 1;
  const hex = pixels && at ? colorAt({ pixels, area }, at.x, at.y) : '';
  // Below and to the right of the pointer, or on the other side where the stage ends.
  const place: CSSProperties | undefined = at
    ? {
        left: at.x + gap + size > width ? at.x - gap - size : at.x + gap,
        top: at.y + gap + size + 30 > height ? Math.max(0, at.y - gap - size - 30) : at.y + gap,
      }
    : undefined;
  return (
    <div className="pick-veil" data-pick-veil aria-label={tr('color.pick_hint')} title={pixels ? undefined : tr('color.pick_hint')}
      onPointerDown={e => {
        e.stopPropagation();
        e.preventDefault();
        if (e.button === 2) return cancelPick();
        if (e.button !== 0) return;
        const p = where(e);
        pickAt(p.x, p.y);
      }}
      onPointerMove={e => { e.stopPropagation(); setAt(where(e)); }}
      onPointerLeave={() => setAt(null)}
      onContextMenu={e => e.preventDefault()}>
      {pixels && <canvas ref={frozen} className="layer" width={pixels.width} height={pixels.height}
        style={{ left: area.x, top: area.y, width: area.width, height: area.height }} />}
      {pixels && at && (
        <div className="loupe" style={place}>
          <canvas ref={loupe} width={Math.round(size * dpr)} height={Math.round(size * dpr)} style={{ width: size, height: size }} />
          <div className="loupe-color num"><i style={{ background: hex }} />{hex}</div>
        </div>
      )}
    </div>
  );
}

// The picture on the stage; the first one of a page fades in.
function Picture({ url, hidden }: { url: string; hidden: boolean }) {
  const ref = useRef<HTMLImageElement>(null);
  const first = useRef(true);
  useEffect(() => {
    if (first.current && !calm()) ref.current?.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 150, easing: 'linear' });
    first.current = false;
  }, [url]);
  return <img ref={ref} className="layer" style={hidden ? { visibility: 'hidden' } : undefined} src={url} alt="" draggable={false} />;
}

// The picture before a new wallpaper or fit, fading out over the new one.
function Leaving({ url }: { url: string }) {
  const ref = useRef<HTMLImageElement>(null);
  useEffect(() => {
    if (calm() || !ref.current) return forgetPrevious();
    const a = ref.current.animate([{ opacity: 1 }, { opacity: 0 }], { duration: 250, easing: 'linear', fill: 'forwards' });
    a.onfinish = () => forgetPrevious();
    return () => a.cancel();
  }, [url]);
  return <img ref={ref} className="layer" src={url} alt="" draggable={false} />;
}

function Guide(p: { x1: number; y1: number; x2: number; y2: number }) {
  return (
    <>
      <line {...p} stroke="rgba(0,0,0,.45)" strokeWidth={3} />
      <line {...p} stroke="#fff" strokeWidth={1} />
    </>
  );
}

// A component pointed at in the list of those to add, faded, where it would go: on top, or under every layer of the
// picture, which cover it as they will once it is added, at the place it is given there (store.ts underPlace), once
// that is known.
function Ghost({ id, under, width, height, tick }: { id: string; under: boolean; width: number; height: number; tick: number }) {
  const [place, setPlace] = useState<{ dx: number; dy: number } | null>(null);
  useEffect(() => {
    if (!under) return;
    let alive = true;
    void underPlace(id).then(p => { if (alive) setPlace({ dx: p ? p.to.x - p.from.x : 0, dy: p ? p.to.y - p.from.y : 0 }); });
    return () => { alive = false; };
  }, [id, under]);
  if (under && !place) return null;
  const shift = place && (place.dx || place.dy) ? { transform: `translate(${place.dx * 100}%, ${place.dy * 100}%)` } : undefined;
  return <img className="layer ghost" src={componentLayerUrl(id, width, height, tick)} style={shift} alt="" draggable={false} />;
}
