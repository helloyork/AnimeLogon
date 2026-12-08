// Where the discover page's cards go: columns of one width, as many as fit, and each card in the
// column that is shortest so far. A card's place depends only on the cards before it, so cards added
// at the end move none. Nothing here touches the page (DiscoverPage.tsx).

export const COLUMN = 208;  // the narrowest a column gets, in CSS pixels
export const GAP = 16;      // between columns
export const ROW = 20;      // under each card
export const CAPTION = 48;  // the title and the author under a picture

export interface Place { x: number; y: number; width: number; picture: number }
export interface Wall { columns: number; places: Place[]; height: number }

// A preview is shown in its own proportions (width over height), but for one so long or so flat that
// it would push everything else away: that one is cut.
const NARROWEST = 9 / 21, WIDEST = 32 / 9;
export const shown = (ratio: number) => (ratio > 0 && Number.isFinite(ratio) ? Math.min(WIDEST, Math.max(NARROWEST, ratio)) : 1);

export function arrange(ratios: number[], width: number): Wall {
  const columns = Math.max(1, Math.floor((width + GAP) / (COLUMN + GAP)));
  const column = Math.max(0, (width - GAP * (columns - 1)) / columns);
  const foot = new Array<number>(columns).fill(0);
  const places = ratios.map(ratio => {
    // The leftmost of the shortest: a fraction of a pixel does not make one shorter.
    let at = 0;
    for (let c = 1; c < columns; c++) if (foot[c] < foot[at] - 1) at = c;
    const picture = Math.round(column / shown(ratio));
    const place = { x: at * (column + GAP), y: foot[at], width: column, picture };
    foot[at] += picture + CAPTION + ROW;
    return place;
  });
  return { columns, places, height: Math.max(0, ...foot) };
}

// Whether someone born on `born` (yyyy-mm-dd) is at least `years` old on `today`; null for no such date.
export function isAtLeast(years: number, born: string, today: Date): boolean | null {
  const m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(born);
  if (!m) return null;
  const [year, month, day] = [+m[1], +m[2], +m[3]];
  const date = new Date(year, month - 1, day);
  if (year < 1900 || date.getMonth() !== month - 1 || date.getDate() !== day || date > today) return null;
  return new Date(year + years, month - 1, day) <= today;
}

// The age ratings of `shown` with `rating` turned on or off, in the order of `all`. One is always shown:
// with the last turned off, the first is, Everyone.
export function withRating(all: string[], shown: string[], rating: string, on: boolean): string[] {
  const next = all.filter(r => (r === rating ? on : shown.includes(r)));
  return next.length ? next : all.slice(0, 1);
}
