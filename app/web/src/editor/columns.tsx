// The Editor's side columns: the edge each shares with the stage is dragged to make it wider or narrower,
// and drawn in past its narrowest it folds away, as it does on a double click; three buttons side by
// side at the end of the tool strip fold them and the timeline, and bring them back, as do their keys. How they were left is kept in the page's own storage. A
// column the person has not touched has the width the window's size gives it (styles/outline.css). The
// timeline under the stage is kept the same way (useDock); its edge is Timeline.tsx's.
import { useState, type CSSProperties, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { PanelBottom20Filled, PanelBottom20Regular, PanelLeft20Filled, PanelLeft20Regular, PanelRight20Filled, PanelRight20Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { cx, IconButton } from '../ui/controls';
import { withKey } from './shortcuts';
import { dragged, LIMITS, parseColumns, parseDock, type Columns, type Dock, type Side } from './columnwidths';

const STORED = 'editor.columns';
function stored(): Columns {
  try {
    return parseColumns(localStorage.getItem(STORED));
  } catch {
    return parseColumns(null);
  }
}

export function useColumns() {
  const [columns, set] = useState(stored);
  const keep = (next: Columns) => {
    set(next);
    try {
      localStorage.setItem(STORED, JSON.stringify(next));
    } catch { /* as it is until the window closes */ }
  };
  const fold = (side: Side, folded: boolean) => keep({ ...columns, [side]: { ...columns[side], folded } });
  const px = (side: Side) => (columns[side].width ? `${columns[side].width}px` : undefined);
  return {
    columns, set, keep, fold,
    className: cx(columns.left.folded && 'no-left', columns.right.folded && 'no-right'),
    style: { '--left': px('left'), '--right': px('right') } as CSSProperties,
  };
}
type Held = ReturnType<typeof useColumns>;

// The timeline's height and whether it is folded, kept as the columns are.
const DOCKED = 'editor.timeline';
export function useDock() {
  const [dock, set] = useState<Dock>(() => {
    try {
      return parseDock(localStorage.getItem(DOCKED));
    } catch {
      return parseDock(null);
    }
  });
  const keep = (next: Dock) => {
    set(next);
    try {
      localStorage.setItem(DOCKED, JSON.stringify(next));
    } catch { /* as it is until the window closes */ }
  };
  return {
    dock, set, keep,
    fold: (folded: boolean) => keep({ ...dock, folded }),
    style: { '--time': dock.height ? `${dock.height}px` : undefined } as CSSProperties,
  };
}
export type DockHeld = ReturnType<typeof useDock>;

const NAMES = { left: 'layers.title', bottom: 'timeline.title', right: 'inspector.label' } as const;
const STEP = 16;

// The edge between a column and the stage.
export function Edge({ side, of }: { side: Side; of: Held }) {
  const { columns, set, keep, fold } = of;
  const [held, setHeld] = useState(false);
  if (columns[side].folded) return null;
  // As wide as it is drawn: a narrow window may hold it to less than was set.
  const width = (el: HTMLElement) => {
    const page = el.closest('.project')!;
    return Math.round(page.querySelector(side === 'left' ? '.layers' : '.inspector')!.getBoundingClientRect().width);
  };
  const out = side === 'left' ? 1 : -1;  // the way that makes it wider
  const down = (e: ReactPointerEvent<HTMLElement>) => {
    if (e.button !== 0) return;
    e.preventDefault();
    e.currentTarget.focus();
    const el = e.currentTarget, x0 = e.clientX, from = width(el);
    let next = columns;
    el.setPointerCapture(e.pointerId);
    setHeld(true);
    const move = (ev: PointerEvent) => {
      if (ev.clientX === x0 && next === columns) return;
      next = { ...columns, [side]: dragged(side, from + (ev.clientX - x0) * out, columns[side].width) };
      // Folded only once let go: until then it can be drawn out again.
      set({ ...next, [side]: { ...next[side], folded: false, width: next[side].folded ? LIMITS[side].min : next[side].width } });
    };
    const up = (ev: PointerEvent) => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      setHeld(false);
      if (ev.type === 'pointercancel') set(columns);
      else if (next !== columns) keep(next);
    };
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  const key = (e: ReactKeyboardEvent<HTMLElement>) => {
    const step = e.key === 'ArrowRight' ? out : e.key === 'ArrowLeft' ? -out : 0;
    if (e.key === 'Enter') fold(side, true);
    else if (step && !e.altKey) {
      const { min, max } = LIMITS[side];
      keep({ ...columns, [side]: { folded: false, width: Math.min(max, Math.max(min, width(e.currentTarget) + step * STEP)) } });
    } else return;
    e.preventDefault();
  };
  return (
    <div className={cx('edge', side, held && 'held')} role="separator" tabIndex={0} aria-orientation="vertical" aria-label={tr('columns.edge', { name: tr(NAMES[side]) })}
      aria-valuemin={LIMITS[side].min} aria-valuemax={LIMITS[side].max} aria-valuenow={columns[side].width || LIMITS[side].usual} title={tr('columns.edge.tip')}
      data-own-keys onPointerDown={down} onDoubleClick={() => fold(side, true)} onKeyDown={key} />
  );
}

const ICONS = {
  left: [<PanelLeft20Filled />, <PanelLeft20Regular />], bottom: [<PanelBottom20Filled />, <PanelBottom20Regular />], right: [<PanelRight20Filled />, <PanelRight20Regular />],
};
// Each folds what is at that side of the stage, or brings it back; filled while it shows. `timed` is whether there is a
// timeline to fold.
export function PanelButtons({ of, dock, timed }: { of: Held; dock: DockHeld; timed: boolean }) {
  const one = (side: 'left' | 'bottom' | 'right', folded: boolean, fold: () => void, there = true) => {
    const name = tr(NAMES[side]);
    return (
      <IconButton key={side} size="sm" className="fold" aria-expanded={!folded} disabled={!there} label={name} tip={withKey(tr(folded ? 'columns.show' : 'columns.hide', { name }), `panel.${side}`)}
        icon={ICONS[side][folded || !there ? 1 : 0]} onClick={fold} />
    );
  };
  return (
    <div className="panels" role="group" aria-label={tr('shortcuts.group.panels')}>
      {one('left', of.columns.left.folded, () => of.fold('left', !of.columns.left.folded))}
      {one('bottom', dock.dock.folded, () => dock.fold(!dock.dock.folded), timed)}
      {one('right', of.columns.right.folded, () => of.fold('right', !of.columns.right.folded))}
    </div>
  );
}
