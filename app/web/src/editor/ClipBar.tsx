// Clips on the timeline (clips.ts, clipview.ts): what stands over the tracks' names, which says what the timeline shows,
// the main timeline or the clip that is open, opens another and takes back; a clip's properties, over the timeline,
// where its blocks change with them; what the tracks' menus do with clips, in the dope sheet and the curves alike; and
// the mark of a track that is in one.
import { Menu, MenuDivider, MenuItem, MenuItemRadio, MenuList, MenuPopover, MenuTrigger, Popover, PopoverSurface } from '@fluentui/react-components';
import { Add16Regular, ArrowLeft16Regular, ArrowMaximizeVerticalRegular, ArrowMinimizeVerticalRegular, Checkmark16Regular, ChevronDown12Regular, Delete16Regular, Dismiss12Regular, Filmstrip16Regular, Options16Regular, Search16Regular } from '@fluentui/react-icons';
import { useRef, useSyncExternalStore, type CSSProperties } from 'react';
import { t as tr, tn } from '../i18n';
import type { ProjectScene, SceneClip } from '../types';
import { cx, Button, IconButton, NumberInput, TextInput } from '../ui/controls';
import { deleteClip, makeClip, moveInto, repeatOf, restsOf, restsText, tracksIn, type Rests } from './clips';
import { leaveClip, openClip, openedClip } from './clipview';
import { ChoiceField, Prop, ToggleField } from './fields';
import { clipName, holderName, inputName, setClip, trackLabel } from './keyframes';
import { closeLoops, loopsClosed, selectSheet, tracksActedOn } from './keying';
import { lengthSet } from './loops';
import { edit, nextId, scene } from './scene';
import { trackKey, type Open, type SheetRow } from './sheet';
import { trackOf, type Track, type TrackRef } from './tracks';

// Each clip's colour, by where it is among them.
const COLOURS = ['#8a6fdf', '#3fa7a0', '#d0698f', '#6f9be0', '#b7973c', '#6fae5a'];
export const clipColour = (s: ProjectScene, clip: string) => COLOURS[Math.max(0, s.clips.findIndex(c => c.id === clip)) % COLOURS.length];

/* --- what is done with clips --- */
const tracksAt = (s: ProjectScene, refs: TrackRef[]) => refs.map(r => trackOf(s, r)).filter((t): t is Track => !!t);
// A clip with these tracks in it, whose properties are shown; one with none is opened, for tracks to be keyed in it.
export async function newClip(refs: TrackRef[]) {
  const s = scene();
  if (!s) return;
  const tracks = tracksAt(s, refs), id = nextId('clip', s);
  const a = await edit(makeClip(tracks, id, s), { step: tr('step.clip_add') });
  if (!a.ok) return;
  if (!tracks.length) openClip(id);
  showClip(id);
}
// Into the clip, or with '' back to the main timeline: one step.
function putTracks(refs: TrackRef[], clip: string) {
  const s = scene(), edits = s ? moveInto(tracksAt(s, refs), clip, s) : [];
  if (!s || !edits.length) return;
  const n = new Set(edits.filter(e => e.do === 'trackClip').map(e => `${e.id}|${e.property}|${e.track ?? ''}`)).size;
  // Of one, what it is called as any edit is (steps.ts); of several, counted.
  void edit(edits, n > 1 ? { step: clip ? tn('step.tracks_clip', n, { clip: clipName(clip, s) }) : tn('step.tracks_main', n) } : { step: one(edits, s) });
}
function one(edits: { do: string }[], s: ProjectScene): string {
  const e = edits.find(x => x.do === 'trackClip') as { id?: string; property?: string; track?: string; clip?: string } | undefined;
  if (!e) return '';
  const what = trackWords({ id: e.id ?? '', property: e.property ?? '', track: e.track }, s);
  return e.clip ? tr('step.track_clip', { ...what, clip: clipName(e.clip, s) }) : tr('step.track_main', what);
}
const trackWords = (t: TrackRef, s: ProjectScene) => ({ name: holderName(t.id, s), what: trackLabel(t, s) });
function dropClip(clip: string) {
  const s = scene();
  if (!s) return;
  showClip('');
  void edit(deleteClip(clip, s), { step: tr('step.clip_remove', { name: clipName(clip, s) }) });
}

/* --- a clip's properties --- */
// The clip whose properties are shown, over the names' head; '' for none.
let shown = '';
const listeners = new Set<() => void>();
const listen = (f: () => void) => {
  listeners.add(f);
  return () => { listeners.delete(f); };
};
export function showClip(clip: string) {
  shown = clip;
  listeners.forEach(f => f());
}

const SECONDS = 'seconds';
function ClipPanel({ c, s }: { c: SceneClip; s: ProjectScene }) {
  const set = (values: Parameters<typeof setClip>[1]) => void setClip(c.id, values, true), rests = restsOf(c), repeat = repeatOf(c);
  const name = c.name || clipName(c, s), unit = tr('unit.seconds');
  const inputs = [...new Set(['clock.day', 'wake', ...(c.by ? [c.by] : [])])];
  const rest = (r: Rests) => set({ gap: restsText(r) });
  const refs = tracksIn(s, c.id).map(t => t.ref), closed = loopsClosed(refs, s);
  return (
    <>
      <h3>{tr('clip.properties')}</h3>
      <div className="props">
        <Prop id="clip-name" label={tr('clip.name')}>
          <TextInput id="clip-name" size="sm" label={tr('clip.name')} value={name} maxLength={40} onCommit={v => { if (v.trim() && v.trim() !== name) void edit([{ do: 'rename', id: c.id, name: v.trim() }]); }} />
        </Prop>
        <ChoiceField id="clip-by" label={tr('clip.by')} value={c.by ?? SECONDS} modified={false} onReset={() => {}}
          options={[{ value: SECONDS, label: tr('clip.by.seconds') }, ...inputs.map(by => ({ value: by, label: inputName(by, s) }))]}
          write={by => { if (by !== (c.by ?? SECONDS)) set(by === SECONDS ? { length: s.length || 12 } : { by }); }} />
        {!c.by && (
          <>
            <Prop id="clip-length" label={tr('clip.length')} detail={tr('clip.length.tip')}>
              <NumberInput id="clip-length" label={tr('clip.length')} value={+(c.length ?? 1)} min={0.01} max={3600} step={0.1} digits={2} unit={unit} onCommit={(length, alt) => void edit(lengthSet(s, c.id, length, !alt))} />
            </Prop>
            <ChoiceField id="clip-repeat" label={tr('clip.repeat')} value={repeat} modified={false} onReset={() => {}}
              options={(['loop', 'bounce', 'once'] as const).map(value => ({ value, label: tr(`clip.repeat.${value}`) }))}
              write={v => set(v === 'once' ? { repeat: 'once', gap: null } : { repeat: v === 'bounce' ? 'bounce' : null })} />
            {closed !== null && <ToggleField id="clip-smooth" label={tr('timeline.smooth')} value={closed} write={on => closeLoops(refs, on)} />}
            <Prop id="clip-delay" label={tr('clip.delay')}>
              <NumberInput id="clip-delay" label={tr('clip.delay')} value={+(c.delay ?? 0)} min={0} max={3600} step={0.1} digits={2} unit={unit} onCommit={v => set({ delay: v > 0 ? v : null })} />
            </Prop>
            {repeat !== 'once' && (
              <Prop id="clip-rest" label={tr('clip.gap')}>
                <div className="range-ends clip-gap">
                  <NumberInput id="clip-rest" label={tr('clip.gap.min')} value={rests.min} min={0} max={3600} step={0.5} digits={1} unit={unit} onCommit={min => rest({ min, max: Math.max(min, rests.max) })} />
                  <span aria-hidden="true">–</span>
                  <NumberInput label={tr('clip.gap.max')} value={rests.max} min={0} max={3600} step={0.5} digits={1} unit={unit} onCommit={max => rest({ min: Math.min(rests.min, max), max })} />
                </div>
              </Prop>
            )}
          </>
        )}
      </div>
      <div className="clip-foot"><Button size="sm" danger icon={<Delete16Regular />} onClick={() => dropClip(c.id)}>{tr('clip.delete')}</Button></div>
    </>
  );
}

/* --- over the tracks' names --- */
// Beside that, a search of the names (`query`, null while there is none) and a button that folds every layer or unfolds
// them (`folded`: they are).
export function ClipBar({ s, open, query, onQuery, folded, onFold }: { s: ProjectScene; open: Open | null; query: string | null; onQuery: (q: string | null) => void; folded: boolean; onFold: (on: boolean) => void }) {
  const bar = useRef<HTMLDivElement>(null), of = useSyncExternalStore(listen, () => shown), c = s.clips.find(x => x.id === of);
  const list = (
    <MenuPopover className="menu">
      <MenuList>
        {s.clips.map(x => (
          <MenuItemRadio key={x.id} name="clip" value={x.id}><span className="clip-dot" style={{ '--clip': clipColour(s, x.id) } as CSSProperties} />{clipName(x, s)}</MenuItemRadio>
        ))}
        {s.clips.length > 0 && <MenuDivider />}
        <MenuItem icon={<Add16Regular />} onClick={() => void newClip([])}>{tr('clip.new')}</MenuItem>
        <MenuItem disabled={!tracksActedOn(s).length} onClick={() => void newClip(tracksActedOn(s))}>{tr('clip.new.with')}</MenuItem>
      </MenuList>
    </MenuPopover>
  );
  const pick = { checkedValues: { clip: open ? [open.clip] : [] }, onCheckedValueChange: (_: unknown, d: { checkedItems: string[] }) => { if (d.checkedItems[0]) openClip(d.checkedItems[0]); } };
  const name = open ? clipName(open.clip, s) : '';
  const search = <IconButton size="sm" label={tr('timeline.search')} icon={<Search16Regular />} onClick={() => onQuery('')} />;
  return (
    <div ref={bar} className="time-names-head" data-own-keys>
      {query !== null ? (
        <div className="time-search">
          <Search16Regular aria-hidden="true" />
          <input type="search" autoFocus aria-label={tr('timeline.search')} placeholder={tr('timeline.search')} value={query} spellCheck={false} onChange={e => onQuery(e.currentTarget.value)}
            onBlur={() => { if (!query.trim()) onQuery(null); }}
            onKeyDown={e => {
              if (e.key !== 'Escape') return;
              e.preventDefault();
              e.stopPropagation();
              onQuery(null);
            }} />
          <IconButton size="sm" label={tr('timeline.search.clear')} icon={<Dismiss12Regular />} onClick={() => onQuery(null)} />
        </div>
      ) : open ? (
        <>
          <IconButton size="sm" className="clip-back" label={tr('clip.back')} tip={tr('clip.back.tip')} icon={<ArrowLeft16Regular />} onClick={leaveClip} />
          <Menu positioning={{ position: 'above', align: 'start', offset: 4 }} {...pick}>
            <MenuTrigger disableButtonEnhancement>
              <button type="button" className="clip-now" title={name}><span className="clip-dot" /><span className="ellipsis">{name}</span><ChevronDown12Regular /></button>
            </MenuTrigger>
            {list}
          </Menu>
          <IconButton size="sm" label={tr('clip.properties')} icon={<Options16Regular />} aria-pressed={of === open.clip} onClick={() => showClip(of === open.clip ? '' : open.clip)} />
          {search}
        </>
      ) : (
        <>
          <span className="grow">{tr('timeline.tracks')}</span>
          {search}
          <IconButton size="sm" label={tr(folded ? 'timeline.unfold_all' : 'timeline.fold_all')} icon={folded ? <ArrowMaximizeVerticalRegular fontSize={16} /> : <ArrowMinimizeVerticalRegular fontSize={16} />} onClick={() => onFold(!folded)} />
          <Menu positioning={{ position: 'above', align: 'end', offset: 4 }} {...pick}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" className="clip-menu" label={tr('clip.title')} icon={<Filmstrip16Regular />} />
            </MenuTrigger>
            {list}
          </Menu>
        </>
      )}
      <Popover open={!!c} onOpenChange={(_, d) => { if (!d.open) showClip(''); }} positioning={{ target: bar.current, position: 'above', align: 'start', offset: 6 }} trapFocus>
        <PopoverSurface className="pop bind-pop clip-pop" aria-label={tr('clip.properties')}>{c && <ClipPanel key={c.id} c={c} s={s} />}</PopoverSurface>
      </Popover>
    </div>
  );
}

// The clip a track is in, in its colour: pressed, it opens.
// `small`: as its colour alone, beside a name that needs the room.
export function ClipTag({ clip, s, small = false }: { clip: string; s: ProjectScene; small?: boolean }) {
  const name = clipName(clip, s);
  return (
    <button type="button" tabIndex={-1} className={cx('tag clip-tag', small && 'small')} aria-label={tr('clip.open', { name })} style={{ '--clip': clipColour(s, clip) } as CSSProperties} title={tr('clip.open', { name })}
      onClick={e => { e.stopPropagation(); openClip(clip); }}>{small ? null : name}</button>
  );
}

/* --- in the tracks' menus --- */
// A row the menu is opened on is what it acts on, unless its tracks are among those already picked.
export function rowTracks(row: SheetRow) {
  const s = scene(), acted = new Set((s ? tracksActedOn(s) : []).map(trackKey));
  if (row.of.length && row.of.every(r => acted.has(trackKey(r)))) return;
  // A value whose tracks are all additive ones has no keys of its own, and is picked as itself.
  selectSheet(new Map(), (row.of.length || !row.ref ? row.of : [row.ref]).map(trackKey));
}
// `first` where nothing is over them in the menu.
export function ClipItems({ first }: { first?: boolean }) {
  const s = scene(), refs = s ? tracksActedOn(s) : [];
  if (!s) return null;
  const tracks = tracksAt(s, refs), clips = [...new Set(tracks.map(t => t.motion.clip ?? ''))], one = clips.length === 1 ? clips[0] : '', closed = loopsClosed(refs, s);
  return (
    <>
      {!first && <MenuDivider />}
      {closed !== null && <MenuItem role="menuitemcheckbox" aria-checked={closed} icon={<Checkmark16Regular style={closed ? undefined : { visibility: 'hidden' }} />} onClick={() => closeLoops(refs, !closed)}>{tr('timeline.smooth')}</MenuItem>}
      {one && openedClip() !== one && <MenuItem onClick={() => openClip(one)}>{tr('clip.open', { name: clipName(one, s) })}</MenuItem>}
      <Menu checkedValues={{ into: one ? [one] : [] }} onCheckedValueChange={(_, d) => { if (d.checkedItems[0]) putTracks(refs, d.checkedItems[0]); }}>
        <MenuTrigger disableButtonEnhancement><MenuItem disabled={!tracks.length}>{tr('clip.into')}</MenuItem></MenuTrigger>
        <MenuPopover className="menu">
          <MenuList>
            {s.clips.map(c => <MenuItemRadio key={c.id} name="into" value={c.id}><span className="clip-dot" style={{ '--clip': clipColour(s, c.id) } as CSSProperties} />{clipName(c, s)}</MenuItemRadio>)}
            {s.clips.length > 0 && <MenuDivider />}
            <MenuItem icon={<Add16Regular />} onClick={() => void newClip(refs)}>{tr('clip.new')}</MenuItem>
          </MenuList>
        </MenuPopover>
      </Menu>
      <MenuItem disabled={!clips.some(Boolean)} onClick={() => putTracks(refs, '')}>{tr('clip.out')}</MenuItem>
      {one && <MenuItem onClick={() => showClip(one)}>{tr('clip.properties.open')}</MenuItem>}
    </>
  );
}
