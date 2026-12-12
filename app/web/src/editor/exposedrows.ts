// The rows of the Editor's list of what the theme leaves to whoever uses it (ExposedList.tsx), and where one dragged
// among them goes: the settings in no group first, then each group with those in it, as the theme page shows them
// (wallpaper.tsx wallpaperFields). Nothing here edits; ExposedList.tsx does (app/src/sceneedit.h MoveSetting).
import type { SceneSetting } from '../types';

export interface ExposedRow {
  key: string;            // "s:<id>" for a setting, "g:<label>" for a group
  kind: 'setting' | 'group';
  id: string;             // a setting's id, or a group's label
  group: string;          // the group a setting is in, empty for none; a group's own label
  index: number;          // a setting's place among those of its group (or of none); a group's among the groups
  count?: number;         // a group's settings
  open?: boolean;         // a group's: its settings are listed under it
}

export const settingKey = (id: string) => 's:' + id;
export const groupKey = (label: string) => 'g:' + label;

// Every group, in its order: those the scene lists, and any a setting names that it does not.
export function groupsOf(settings: SceneSetting[], groups: { label: string }[] = []): string[] {
  const out = groups.map(g => g.label);
  for (const s of settings) if (s.group && !out.includes(s.group)) out.push(s.group);
  return out;
}

export function exposedRows(settings: SceneSetting[], groups: { label: string }[] = [], folded: ReadonlySet<string> = new Set()): ExposedRow[] {
  const rows: ExposedRow[] = [];
  settings.filter(s => !s.group).forEach((s, index) => rows.push({ key: settingKey(s.id), kind: 'setting', id: s.id, group: '', index }));
  groupsOf(settings, groups).forEach((label, gi) => {
    const inIt = settings.filter(s => s.group === label), open = !folded.has(label);
    rows.push({ key: groupKey(label), kind: 'group', id: label, group: label, index: gi, count: inIt.length, open });
    if (open) inIt.forEach((s, index) => rows.push({ key: settingKey(s.id), kind: 'setting', id: s.id, group: label, index }));
  });
  return rows;
}

// Where a setting dragged so that the line is before row `line` (rows.length: after the last) goes: the group, empty
// for none, and its place there once it has left where it was. Null where it would stay where it is.
export function settingDrop(rows: ExposedRow[], dragged: string, line: number): { group: string; at: number } | null {
  const from = rows.find(r => r.kind === 'setting' && r.id === dragged);
  if (!from) return null;
  const above = rows.slice(0, line).reverse().find(r => !(r.kind === 'setting' && r.id === dragged));
  let to: { group: string; at: number };
  if (!above) to = { group: '', at: 0 };
  else if (above.kind === 'group') to = { group: above.id, at: above.open ? 0 : above.count ?? 0 };
  else to = { group: above.group, at: above.index + 1 };
  // Counted without it, where it leaves a place before.
  if (to.group === from.group && to.at > from.index) to.at -= 1;
  if (to.group === from.group && to.at === from.index) return null;
  return to;
}

// The line a group dragged to row `line` stands at (before a group, or after the last row), and the place among
// the groups it comes to once it has left its own; null where it would stay.
export function groupDrop(rows: ExposedRow[], dragged: string, line: number): { line: number; at: number } | null {
  const from = rows.find(r => r.kind === 'group' && r.id === dragged);
  if (!from) return null;
  // The nearest place between groups.
  const starts = rows.map((r, i) => (r.kind === 'group' ? i : -1)).filter(i => i >= 0);
  const stops = [...starts, rows.length];
  const near = stops.reduce((best, i) => (Math.abs(i - line) < Math.abs(best - line) ? i : best), stops[0]);
  let at = rows.slice(0, near).filter(r => r.kind === 'group').length;
  if (at > from.index) at -= 1;
  if (at === from.index) return null;
  return { line: near, at };
}

// The setting a condition names, and the value it asks for: "on" or "off" for a switch, an option's value, or one
// after "!" for any value but that.
export function conditionOf(when: string | undefined): { id: string; show: string } | null {
  if (!when) return null;
  const not = when.startsWith('!$'), at = not ? 2 : when.startsWith('$') ? 1 : 0;
  if (!at) return null;
  const ne = when.indexOf('!=', at), eq = when.indexOf('=', at);
  if (ne >= 0) return { id: when.slice(at, ne), show: '!' + when.slice(ne + 2) };
  if (eq >= 0) return { id: when.slice(at, eq), show: when.slice(eq + 1) };
  return { id: when.slice(at), show: not ? 'off' : 'on' };
}
// The condition that asks for it, as the format writes it.
export function conditionFor(id: string, show: string): string {
  if (!id) return '';
  if (show === 'on') return '$' + id;
  if (show === 'off') return '!$' + id;
  if (show.startsWith('!')) return `$${id}!=${show.slice(1)}`;
  return `$${id}=${show}`;
}

// The settings another can be shown under: switches and choices, not itself, and none shown under it however far
// round (the format refuses that).
export function conditionSources(settings: SceneSetting[], id: string): SceneSetting[] {
  const under = (s: SceneSetting): boolean => {
    for (let at: SceneSetting | undefined = s, n = 0; at && n <= settings.length; n++) {
      const c = conditionOf(at.when);
      if (!c) return false;
      if (c.id === id) return true;
      at = settings.find(x => x.id === c.id);
    }
    return false;
  };
  return settings.filter(s => s.id !== id && (s.kind === 'toggle' || s.kind === 'choice') && !under(s));
}

// An option value no other option of the setting has: "option-<n>".
export function newOptionValue(options: { value: string }[]): string {
  let n = options.length + 1;
  while (options.some(o => o.value === `option-${n}`)) n++;
  return `option-${n}`;
}
