// How wide the Editor's side columns are (columns.tsx), as they are kept and as a drag of their edge sets them.
export type Side = 'left' | 'right';
export interface Column {
  width: number;    // in pixels; 0 until the person sets it, for the width the window's size gives it
  folded: boolean;
}
export type Columns = Record<Side, Column>;

export const LIMITS: Record<Side, { min: number; max: number; usual: number }> = {
  left: { min: 160, max: 400, usual: 232 },
  right: { min: 300, max: 520, usual: 320 },
};

const held = (side: Side, width: number) => Math.round(Math.min(LIMITS[side].max, Math.max(LIMITS[side].min, width)));

// The column once its edge asks for `asked` pixels. Less than half its narrowest folds it, and it comes back
// as wide as it was before (`was`).
export const dragged = (side: Side, asked: number, was: number): Column =>
  asked < LIMITS[side].min / 2 ? { width: was, folded: true } : { width: held(side, asked), folded: false };

// What was kept, or whatever of it makes sense.
export function parseColumns(text: string | null): Columns {
  let kept: Partial<Record<Side, Partial<Column>>> | null = null;
  try {
    kept = JSON.parse(text ?? 'null');
  } catch { /* nothing kept */ }
  const of = (side: Side): Column => {
    const c = kept?.[side], width = c?.width;
    return { width: typeof width === 'number' && width > 0 ? held(side, width) : 0, folded: c?.folded === true };
  };
  return { left: of('left'), right: of('right') };
}

// The timeline under the stage and the list of layers (Timeline.tsx): as high as its top edge was dragged,
// or folded to its line of controls.
export interface Dock {
  height: number;   // in pixels; 0 until the person sets it, for the height the window's size gives it
  folded: boolean;
}
export const DOCK = { min: 120, max: 720 };

const heldDock = (height: number) => Math.round(Math.min(DOCK.max, Math.max(DOCK.min, height)));

// The dock once its edge asks for `asked` pixels: as for a column, less than half its lowest folds it, and it
// comes back as high as it was before (`was`).
export const dockDragged = (asked: number, was: number): Dock =>
  asked < DOCK.min / 2 ? { height: was, folded: true } : { height: heldDock(asked), folded: false };

export function parseDock(text: string | null): Dock {
  let kept: Partial<Dock> | null = null;
  try {
    kept = JSON.parse(text ?? 'null');
  } catch { /* nothing kept */ }
  const height = kept?.height;
  return { height: typeof height === 'number' && height > 0 ? heldDock(height) : 0, folded: kept?.folded === true };
}
