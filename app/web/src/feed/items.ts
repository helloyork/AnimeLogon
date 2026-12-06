// A list module's items (common/include/animelogon/alc.h FeedModule, kind list): each a table of
// its fields' values.
import type { FeedModule, FeedValue } from '../types';

export type Fields = { [key: string]: FeedValue };

// A new item for a list with `fields`: `words` in its words field `main` (empty leaves it out), each
// switch off, and each other field it must have at a value that field takes.
export function newItem(fields: FeedModule[], main: FeedModule | undefined, words: string): Fields {
  const item: Fields = {};
  for (const f of fields) {
    if (f === main) {
      if (words) item[f.id] = words;
      continue;
    }
    if (f.kind === 'toggle') item[f.id] = false;
    else if (!f.required) continue;
    else if (f.kind === 'choice' && f.options?.length) item[f.id] = f.options[0].value;
    else if (f.kind === 'number') item[f.id] = f.hasMin ? f.min ?? 0 : Math.min(Math.max(0, f.min ?? 0), f.max ?? 0);
    else if (f.kind === 'date') item[f.id] = f.from || new Date().toISOString().slice(0, 10);
    else if (f.kind === 'time') item[f.id] = f.from || '09:00';
  }
  return item;
}
