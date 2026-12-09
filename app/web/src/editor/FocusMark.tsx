// The wallpaper's focal point on the theme page: its row in the wallpaper section, and its marker on
// the stage (focusmode.ts says when the marker shows).
//
// The stage shows the wallpaper as fill crops it around the focal point (focus.ts), so the point a
// press lands on is read off the picture as it is shown, and the picture is left where it is while
// the marker is dragged: it is cropped afresh, and the marker follows the point to where it lands,
// once the press ends and the picture drawn with the new focal point has come.
import { useEffect, useReducer, useState, type PointerEvent as ReactPointerEvent } from 'react';
import { t as tr } from '../i18n';
import { CENTRE, place, sameFocus, type Placed } from '../focus';
import { pv, subscribePreview } from '../preview';
import { useStore } from '../store';
import type { Focus, OpenTheme } from '../types';
import { Button } from '../ui/controls';
import { Prop } from './fields';
import { setFocusing, useFocusing, whileDragged, writeFocus } from './focusmode';

const percent = (v: number) => (v * 100).toFixed(1);

// Whether a theme's wallpaper has a focal point to set: a picture or a video that fills.
export const hasFocus = (t: OpenTheme) => t.fit === 'fill' && (t.wallpaper.kind === 'video' || t.wallpaper.kind === 'image');

// The row: where the focal point is, the button that shows its marker on the stage, and putting it
// back as the theme has it.
export function FocusField() {
  const t = useStore().open!;
  const focusing = useFocusing();
  // The marker belongs to this row: gone with it.
  useEffect(() => () => setFocusing(false), []);
  // Where it is, in whole percents across and down, the full reading in its tooltip: the row is narrow.
  const centred = sameFocus(t.focus, CENTRE);
  const at = centred ? tr('inspector.focus.center') : `${Math.round(t.focus[0] * 100)}% · ${Math.round(t.focus[1] * 100)}%`;
  const full = centred ? at : tr('canvas.position', { x: percent(t.focus[0]), y: percent(t.focus[1]) });
  return (
    <Prop id="wp-focus" label={tr('inspector.focus')} detail={tr('inspector.focus.detail')} modified={t.focusModified}
      onReset={() => writeFocus(t.ownFocus)} summary={at}>
      <span className="focus-at num ellipsis" title={full}>{at}</span>
      <Button id="wp-focus" size="sm" data-focus-toggle aria-pressed={focusing} title={focusing ? undefined : tr('inspector.focus.set.tip')} onClick={() => setFocusing(!focusing)}>
        {tr(focusing ? 'inspector.focus.done' : 'inspector.focus.set')}
      </Button>
    </Prop>
  );
}

// A press or drag under way, or one that has ended and waits for the picture drawn with it.
interface Draft {
  focus: Focus;
  placed: Placed;  // the picture as it was shown when the press began
  seq: number;     // the edit whose picture ends it; 0 while the pointer is down
}

// Over the stage while the focal point is being set: the marker, and a layer that takes the presses.
export function FocusMark({ width, height }: { width: number; height: number }) {
  const s = useStore();
  const t = s.open!;
  const focusing = useFocusing();
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const [draft, setDraft] = useState<Draft | null>(null);
  useEffect(() => {
    if (draft?.seq && pv.shownSeq >= draft.seq) setDraft(null);
  });
  useEffect(() => {
    if (!draft?.seq) return;
    const timer = window.setTimeout(() => setDraft(null), 4000);
    return () => clearTimeout(timer);
  }, [draft?.seq]);
  const wp = t.wallpaper;
  const placed = hasFocus(t) && !s.sel.inst ? place(wp.width, wp.height, width, height, 'fill', t.focus) : null;
  if (!focusing || !placed) return null;

  const shown = draft?.placed ?? placed, f = draft?.focus ?? t.focus;
  const x = shown.left + f[0] * shown.width, y = shown.top + f[1] * shown.height;
  const pointAt = (e: { clientX: number; clientY: number }, r: DOMRect, on: Placed): Focus => [
    Math.min(1, Math.max(0, (e.clientX - r.left - on.left) / on.width)),
    Math.min(1, Math.max(0, (e.clientY - r.top - on.top) / on.height)),
  ];
  const onDown = (e: ReactPointerEvent<HTMLDivElement>) => {
    if (e.button !== 0) return;
    e.preventDefault();
    e.stopPropagation();
    const r = e.currentTarget.getBoundingClientRect(), on = placed;
    let last = pointAt(e, r, on);
    setDraft({ focus: last, placed: on, seq: 0 });
    const move = (ev: PointerEvent) => {
      last = pointAt(ev, r, on);
      setDraft({ focus: last, placed: on, seq: 0 });
    };
    const stop = () => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      window.removeEventListener('pointercancel', up);
      whileDragged(null);
    };
    const up = () => {
      stop();
      if (sameFocus(last, t.focus)) return setDraft(null);
      setDraft({ focus: last, placed: on, seq: writeFocus(last) });
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', up);
    window.addEventListener('pointercancel', up);
    whileDragged(() => {
      stop();
      setDraft(null);
    });
  };
  return (
    <div className="focus-veil" data-focus-veil aria-label={tr('canvas.focus_hint')} title={tr('canvas.focus_hint')} onPointerDown={onDown}>
      <span className="focus-mark" style={{ left: x, top: y }} />
      {draft && !draft.seq && (
        <div className="readout num" style={{ left: Math.min(Math.max(4, x + 14), width - 160), top: y + 14 > height - 30 ? y - 40 : y + 14 }}>
          {tr('canvas.position', { x: percent(f[0]), y: percent(f[1]) })}
        </div>
      )}
    </div>
  );
}
