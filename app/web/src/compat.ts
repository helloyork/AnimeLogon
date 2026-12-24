// What end-to-end test scripts driving the page through DevTools read and call on it: the state
// as globals and the actions a person would take. Nothing in the page uses these.
import * as keyframes from './editor/keyframes';
import * as tracks from './editor/tracks';
import * as bonetool from './editor/bonetool';
import * as shapepointer from './editor/shapepointer';
import * as eyeslids from './editor/eyeslids';
import * as eyespointer from './editor/eyespointer';
import { boxOf } from './editor/scenepointer';
import * as sheet from './editor/sheet';
import * as keying from './editor/keying';
import * as curves from './editor/curves';
import * as keydrag from './editor/keydrag';
import * as loops from './editor/loops';
import * as snapping from './editor/snapping';
import * as exposed from './editor/exposed';
import * as clips from './editor/clips';
import * as clipview from './editor/clipview';
import * as stageclock from './editor/stageclock';
import * as physics from './editor/physics';
import * as areatool from './editor/areatool';
import * as ownpresets from './editor/ownpresets';
import * as presetapply from './editor/presetapply';
import { liftFor, pv } from './preview';
import { send } from './native';
import { timing as thumbTiming } from './editor/fxthumbs';
import { applyFlow, apply, closeProject, deleteFlow, getState, leaveTheme, openDialog, openFeed, openRotation, openTheme, select, setState, setTab, type Tab } from './store';

export function exposeForTests() {
  const w = window as unknown as Record<string, unknown>;
  const getters: Record<string, () => unknown> = {
    L: () => getState().lib,
    T: () => getState().open,
    ENV: () => getState().env,
    UI: () => ({ view: getState().view, tab: getState().tab, sel: getState().sel, screen: getState().screen, noVideo: getState().unplayable.length > 0 }),
    PV: () => pv,
    FEED: () => getState().feed,
    PROJECT: () => getState().project,
    STATE: () => getState(),
    // When the effect browser's thumbnails came (editor/fxthumbs.ts).
    FXTIMING: () => thumbTiming,
  };
  for (const [name, get] of Object.entries(getters)) Object.defineProperty(w, name, { get, configurable: true });
  Object.assign(w, {
    send,
    openTheme,
    leaveTheme: () => leaveTheme(),
    closeProject,
    openRotation: (list?: number) => openRotation(list),
    apply,
    applyFlow,
    deleteFlow,
    setTab: (tab: Tab) => setTab(tab),
    selectSel: (inst: string | null, part?: string | null) => select(inst, part ?? null),
    pickWallpaper: () => openDialog({ kind: 'wallpaper' }),
    lockPreview: (theme: string, ratio?: number) => setState({ lock: { theme, ratio } }),
    // The setup wizard, as an install that left switching on to the person shows it: for looking
    // at it in a sandbox, which otherwise stands for an AnimeLogon that is on. The next environment
    // message from the native side puts `on` back. `others` names other programs drawing the logon
    // screen as on, which a sandbox never lists.
    setupWizard: (on = false, others: string[] = []) =>
      setState({ setup: true, env: { ...getState().env, on, setupPending: !on, others: others.map(name => ({ name, on: true })) } }),
    // The Feed page at a component's card, as a theme's page opens it.
    openFeed: (component: string) => openFeed(component),
    // The Feed page as a window sees it with the page locked, with or without an administrator's
    // approval: for looking at it in a sandbox, which never needs one. The next environment message
    // from the native side puts them back.
    feedLockView: (locked: boolean, elevated: boolean) => setState({ env: { ...getState().env, feedLocked: locked, elevated } }),
    // Whether a drag of this component would move its own pixels (preview.ts).
    liftReady: (inst: string) => !!liftFor(inst),
    // The old page rebuilt itself on render(); this one follows its state, so there is nothing to do.
    render: () => {},
    fitPreview: () => {},
    // The keyframe edits of the project's scene as the Editor makes them (editor/keyframes.ts), and the edits and
    // track readers they are made of (editor/tracks.ts); where the dope sheet puts keys (editor/sheet.ts), and the keys
    // selected on it and automatic keying (editor/keying.ts); the curve editor's model (editor/curves.ts), whose canvases
    // each say where they drew their keys and handles (`marks()` on the canvas element, CurveCanvas.tsx).
    keyframes,
    tracks,
    // The bone tool's state, the vertices of a shape that are picked and the eyes framed (editor/bonetool.ts,
    // editor/shapepointer.ts, editor/eyespointer.ts, editor/eyeslids.ts), and where a layer's box is on a stage of a size (editor/scenepointer.ts).
    bonetool,
    physics,
    shapepointer,
    eyespointer,
    eyeslids,
    boxOf,
    sheet,
    keying,
    curves,
    // Keys moved together along the time, loops kept smooth, and what is dragged lands on (editor/keydrag.ts,
    // editor/loops.ts, editor/snapping.ts).
    keydrag,
    loops,
    snapping,
    // The panel of exposed properties (editor/exposed.ts): opened, a row selected, values tried out.
    exposed,
    // Clips: the edits of them, and the one open on the timeline (editor/clips.ts, editor/clipview.ts).
    clips,
    clipview,
    // The stage's clock, and the tools that make an area (editor/stageclock.ts, editor/areatool.ts).
    stageclock,
    areatool,
    // The author's own presets: those there are, files of them read and written without a dialog, and what one holds of a
    // scene (editor/ownpresets.ts, editor/presetapply.ts).
    ownpresets,
    presetapply,
  });
}
