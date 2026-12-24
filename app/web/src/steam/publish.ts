// What the publish dialog holds and how it starts: for a new item, or from an item published before.
// The native side checks every answer again (app/src/workshop_publish.h). Nothing here touches the page.
import tags from '../../../../steam/tags.json';

// What an item is: a theme, or a component.
export type Kind = 'theme' | 'component';

// An item of the account's, as Steam describes it now.
export interface OwnItem {
  id: string;
  kind: Kind;
  title: string;
  description: string;
  visibility: string;
  rating: string;
  tags: string[];
  descriptors: string[];
  preview: string;      // its preview picture's address, or empty
  subscriptions: number;
  votesUp: number;
  timeUpdated: number;
  source: string;       // the theme or component of this library it was made from, or empty
  project: string;      // the folder of the project it was published from, or empty
}

export const VISIBILITIES = ['public', 'friends', 'unlisted', 'private'] as const;
// The answers to the two questions the age rating follows from, mildest first (steam/WORKSHOP.md).
export const SEXUAL = ['none', 'suggestive', 'nudity', 'explicit'] as const;
export const VIOLENCE = ['none', 'mild', 'severe'] as const;

// The preview picture: the theme's lock screen drawn for it, a picture of the author's, or with an
// update the one the item has.
export type Preview = 'drawn' | 'own' | 'kept';

export interface PublishForm {
  item: string;         // the item to update, or empty for a new one
  title: string;
  description: string;
  changeNote: string;
  visibility: string;
  genre: string;        // of a theme: a tag of the genre group, or empty until chosen
  sexual: string;       // one of SEXUAL, or empty until answered
  violence: string;     // one of VIOLENCE, or empty until answered
  rerate: boolean;      // of an item's details: the two questions are answered again
  preview: Preview;
  pictures: boolean;    // the pictures chosen for the theme's components go with it
  rights: boolean;      // the author may share what is in it
  undecided?: boolean;  // which item is not chosen yet: of a project whose item is not known to be from the folder it is in
}

export const newForm = (name: string, description = ''): PublishForm => ({
  item: '', title: name, description, changeNote: '', visibility: 'public', genre: '', sexual: '', violence: '', rerate: false, preview: 'drawn', pictures: false, rights: false,
});

// The form for updating `item`: as it is on Steam now. Of its age rating only what Steam keeps can be
// read back: for everyone means neither question was answered with more than none, and a content
// descriptor says which answer it came from. A question whose answer cannot be told is asked again.
// An item whose first upload failed has no title yet: it starts with the theme's `name`.
export function formOf(item: OwnItem, name: string): PublishForm {
  const has = (d: string) => item.descriptors.includes(d);
  const everyone = item.rating === 'Everyone';
  return {
    ...newForm(item.title || name),
    item: item.id,
    preview: item.preview ? 'kept' : 'drawn',
    description: item.description,
    visibility: (VISIBILITIES as readonly string[]).includes(item.visibility) ? item.visibility : 'public',
    genre: tags.genre.find(g => item.tags.includes(g)) ?? '',
    sexual: everyone ? 'none' : has('adultOnlySexual') || has('gratuitousSexual') ? 'explicit' : has('nuditySexual') ? 'nudity' : '',
    violence: everyone ? 'none' : has('violenceGore') ? 'severe' : '',
  };
}

// The age rating that follows from the answers (steam_workshop.h RatingFor), or empty until both are given.
export function ratingOf(f: Pick<PublishForm, 'sexual' | 'violence'>) {
  if (!f.sexual || !f.violence) return '';
  if (f.sexual === 'nudity' || f.sexual === 'explicit' || f.violence === 'severe') return 'Mature';
  return f.sexual === 'suggestive' || f.violence === 'mild' ? 'Questionable' : 'Everyone';
}

// The item a theme or component is published as again: the one it was published as from this computer.
// A component's new version is imported as another component, so without that record its item is the one
// of the account's components that has its name, if just one has.
export function itemFor(own: OwnItem[], kind: Kind, item: string, name: string): OwnItem | undefined {
  const known = own.find(i => i.id === item && i.kind === kind);
  if (known || kind === 'theme') return known;
  const named = own.filter(i => i.kind === kind && i.title === name);
  return named.length === 1 ? named[0] : undefined;
}

// How the form starts. `copied`: `item` is only what the project's folder says, as after it was copied or came from
// another computer, or was published on this one from a project of its id in another folder; and whether this is another item or the next version of that one is the author's to say; unless it is
// none of the account's.
export function startForm(own: OwnItem[], p: { kind: Kind; item: string; name: string; description: string; copied?: boolean }): PublishForm {
  const item = itemFor(own, p.kind, p.item, p.name);
  if (item && !p.copied) return formOf(item, p.name);
  return item ? { ...newForm(p.name, p.description), undecided: true } : newForm(p.name, p.description);
}

// Steam's limits, in bytes of UTF-8 (app/src/workshop_item.h).
export const MAX_TITLE = 128;
export const MAX_TEXT = 7999;
const bytes = (s: string) => new TextEncoder().encode(s.trim().replace(/\r/g, '')).length;

export type Wrong = 'required' | 'too_long';
// What keeps the form from being published, by field. `details`: of an item that keeps its files, whose
// rights were confirmed with them, and whose rating stays unless it is rated again.
export function wrongIn(f: PublishForm, details = false, kind: Kind = 'theme'): Partial<Record<keyof PublishForm, Wrong>> {
  const wrong: Partial<Record<keyof PublishForm, Wrong>> = {};
  if (f.undecided) wrong.item = 'required';
  if (!f.title.trim()) wrong.title = 'required';
  else if (bytes(f.title) > MAX_TITLE) wrong.title = 'too_long';
  if (bytes(f.description) > MAX_TEXT) wrong.description = 'too_long';
  if (f.item && bytes(f.changeNote) > MAX_TEXT) wrong.changeNote = 'too_long';
  const asked = [...(kind === 'theme' ? ['genre'] as const : []), ...(details && !f.rerate ? [] : ['sexual', 'violence'] as const), ...(details ? [] : ['rights'] as const)] as const;
  for (const key of asked) if (!f[key]) wrong[key] = 'required';
  return wrong;
}
