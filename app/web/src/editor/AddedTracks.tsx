// The additive tracks of a value, under its row in the panel: each laid over what the value is by itself, whatever sets
// that. A line with its name, what mutes it and plays it alone, and its menu; what it adds at the playhead, with its key
// frame mark; and its weight, which may have key frames, follow something or be exposed as any value may. After them, what
// the value comes to. Here each track has its own number, so that nothing has to say which one an edit goes to; the pen is
// for what is done on the stage (keying.ts targetOf).
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Delete16Regular, Edit16Regular, MoreHorizontal16Regular, Rename16Regular } from '@fluentui/react-icons';
import { useEffect, useRef, useState, type ReactNode } from 'react';
import { t as tr } from '../i18n';
import { calm } from '../motion';
import type { ProjectScene } from '../types';
import { cx, IconButton } from '../ui/controls';
import { isSound } from './binding';
import { Prop } from './fields';
import { addAdditive, isTarget, keyedValue, setSolo, setTarget, totalNow, usePlayhead, useKeying, valueNow } from './keying';
import { followsData, inputName, trackLabel, trackName } from './keyframes';
import { keyPlace } from './keyplace';
import { edit, scene } from './scene';
import { Mark, SceneField, SceneNumber } from './scenefields';
import type { Scale } from './scenewords';
import { addedTo, mutedTrack, trackKey, type SheetRow } from './sheet';
import { TrackBinding, type Opened } from './TrackBinding';
import { ownerOf } from './trackvalue';
import { trackMute, trackOf, trackRemove, type TrackRef } from './tracks';

export const muteTracks = (tracks: string[], on: boolean) => void edit([trackMute(tracks, on)]);
export const renameTrack = (track: string, name: string) => void edit([{ do: 'rename', id: track, name: name.trim() }]);

// Its two switches, here and beside its name on the timeline; or those of several tracks that go by one name there.
export function MuteSolo({ tracks, name, s }: { tracks: TrackRef[]; name: string; s: ProjectScene }) {
  const ids = tracks.map(t => t.track!), alone = useKeying().solo, solo = ids.every(id => alone.has(id)), muted = ids.every(id => mutedTrack(s, id));
  const one = (letter: string, on: boolean, label: string, press: () => void, kind: string) => (
    <button type="button" tabIndex={-1} className={cx('track-switch', kind, on && 'on')} aria-pressed={on} aria-label={`${label} ${name}`} title={label}
      onClick={e => { e.stopPropagation(); press(); }} onDoubleClick={e => e.stopPropagation()}>{letter}</button>
  );
  return (
    <span className="track-switches">
      {one('M', muted, tr('track.mute'), () => muteTracks(ids, !muted), 'mute')}
      {one('S', solo, tr('track.solo'), () => setSolo(ids, !solo), 'solo')}
    </span>
  );
}

// Its name, typed over in place: here and on the timeline.
export function TrackNameInput({ track, s, onDone }: { track: TrackRef; s: ProjectScene; onDone: () => void }) {
  const name = trackName(track.id, track.track!, s), field = useRef<HTMLInputElement>(null), over = useRef(false);
  useEffect(() => { field.current?.focus(); field.current?.select(); }, []);
  const done = (keep: boolean) => {
    if (over.current) return;
    over.current = true;
    const text = field.current?.value.trim() ?? '';
    if (keep && text !== name) renameTrack(track.track!, text);
    onDone();
  };
  return (
    <input ref={field} className="track-name-input" aria-label={tr('layers.rename')} defaultValue={name} maxLength={64} spellCheck={false} onClick={e => e.stopPropagation()} onDoubleClick={e => e.stopPropagation()}
      onBlur={() => done(true)} onKeyDown={e => { e.stopPropagation(); if (e.key === 'Enter') done(true); else if (e.key === 'Escape') done(false); }} />
  );
}

// `id` and `property` are of the value, `written` what is written for it; `scale` is its own. `sways`: something turns it
// that no track has, which what it comes to does not count.
export function AddedTracks({ id, property, written, scale, sways = '' }: { id: string; property: string; written: string; scale: Scale; sways?: string }) {
  const { added } = useKeying(), s = scene(), all = s ? addedTo(s, id, property) : [], time = usePlayhead(all.length > 0), [naming, setNaming] = useState(''), [bound, setBound] = useState<Opened | null>(null);
  const rows = useRef<HTMLDivElement>(null), last = all.at(-1), mine = !!last && added?.track === trackKey({ id, property, track: last.id! });
  useEffect(() => { if (mine && added && rows.current) showAdded(added, rows.current); }, [added, mine]);
  if (!s || !all.length) return null;
  const total = totalNow({ id, property }, s, written, time), span = scale.high - scale.low;
  const room: Scale = { ...scale, low: -span / 2, high: span / 2, min: -Math.max(Math.abs(scale.min), Math.abs(scale.max)), max: Math.max(Math.abs(scale.min), Math.abs(scale.max)), bend: 1 };
  return (
    <div ref={rows} className="added-tracks">
      {all.map(m => {
        const ref: TrackRef = { id, property, track: m.id! }, t = trackOf(s, ref), name = trackName(id, m.id!, s), weight = ownerOf({ id, property: `${m.id}.weight` }, s), target = isTarget(ref, s);
        if (!t) return null;
        const value = valueNow(t, s, time), by = t.motion.by ?? '';
        return (
          <div key={m.id} className={cx('added-track', mutedTrack(s, m.id) && 'muted')}>
            <div className="added-head">
              <button type="button" className={cx('track-target', target && 'on')} aria-pressed={target} aria-label={`${tr('track.target')} ${name}`} title={tr('track.target')} onClick={() => setTarget(target ? { id, property } : ref)}><Edit16Regular /></button>
              {naming === m.id ? <TrackNameInput track={ref} s={s} onDone={() => setNaming('')} /> : <span className="ellipsis" title={name} onDoubleClick={() => setNaming(m.id!)}>{name}</span>}
              <MuteSolo tracks={[ref]} name={name} s={s} />
              <Menu positioning={{ position: 'below', align: 'end' }}>
                <MenuTrigger disableButtonEnhancement><IconButton size="xs" label={tr('common.more')} icon={<MoreHorizontal16Regular />} /></MenuTrigger>
                <MenuPopover className="menu">
                  <MenuList>
                    <MenuItem icon={<Rename16Regular />} onClick={() => setNaming(m.id!)}>{tr('layers.rename')}</MenuItem>
                    <MenuItem icon={<Delete16Regular />} onClick={() => void edit([trackRemove(ref)])}>{tr('track.remove')}</MenuItem>
                  </MenuList>
                </MenuPopover>
              </Menu>
            </div>
            <div className="props scene-props">
              <Mark track={t} of={ref} name={trackLabel(ref, s)} time={time} value={value} />
              {/* Along an input it is a curve, which the row opens. */}
              {by ? <Prop label={tr('track.value')} bind={<span className="bind-gap" />}><button type="button" className="moved-by" onClick={e => setBound({ ref, x: e.currentTarget.getBoundingClientRect().left, y: e.currentTarget.getBoundingClientRect().top })}>{isSound(by) ? tr('moves.by_sound', { what: inputName(by, s) }) : followsData(inputName(by, s))}</button></Prop>
                : <SceneNumber id={`added-${trackKey(ref)}`} label={tr('track.value')} value={+value} scale={room} bind={<span className="bind-gap" />} change={v => keyedValue(ref, v) ?? []} />}
              {weight && <SceneField o={weight.o} a={weight.a} />}
            </div>
          </div>
        );
      })}
      {total !== null && (
        <div className="added-total">
          <span>{tr('track.total')}</span>
          <output className="num">{sways ? tr('track.plus', { value: saidTotal(total, scale), what: sways }) : saidTotal(total, scale)}</output>
        </div>
      )}
      <TrackBinding of={bound} onClose={() => setBound(null)} />
    </div>
  );
}
// The track made last, the last of these, with what the value comes to under it: brought into view once, and lit for a moment.
// Made here rather than on the timeline, what it adds has the focus, so that K and the arrow keys are for it.
let shown: object | null = null;
function showAdded(added: object, rows: HTMLElement) {
  if (shown === added) return;
  shown = added;
  const track = [...rows.querySelectorAll<HTMLElement>(':scope > .added-track')].at(-1);
  if (!track) return;
  rows.lastElementChild?.scrollIntoView({ block: 'nearest' });
  track.scrollIntoView({ block: 'nearest' });
  if (!calm()) track.animate([{ background: 'color-mix(in srgb, var(--accent), transparent 72%)' }, { background: 'transparent' }], { duration: 1600, easing: 'ease-out' });
  if (keyPlace() === 'panel') track.querySelector<HTMLElement>('.slider')?.focus({ preventScroll: true });
}
// Without the sign of a zero that only rounding made one.
const saidTotal = (v: number, c: Scale) => `${(v * c.factor).toFixed(c.digits).replace(/^-(?=[0.]+$)/, '')}${c.unit ? (/^[%°]$/.test(c.unit) ? c.unit : ' ' + c.unit) : ''}`;

/* --- in the menus of the timeline --- */
// What is done to the value or the additive track of the row the menu was opened on. `onRename` types its name in the row.
export function TrackItems({ row, onRename, before }: { row: SheetRow | null; onRename: (key: string) => void; before?: ReactNode }) {
  const s = scene(), solo = useKeying().solo, ref = row?.ref;
  if (!s || !ref || !mayAdd(ref, s)) return null;
  if (!ref.track) return <>{before}<MenuItem onClick={() => void addAdditive(ref.id, ref.property)}>{tr('track.add')}</MenuItem></>;
  const muted = mutedTrack(s, ref.track), alone = solo.has(ref.track);
  return (
    <>
      {before}
      {!row.made && <MenuItem onClick={() => onRename(row.key)}>{tr('layers.rename')}</MenuItem>}
      <MenuItem onClick={() => muteTracks([ref.track!], !muted)}>{tr(muted ? 'track.unmute' : 'track.mute')}</MenuItem>
      <MenuItem onClick={() => setSolo([ref.track!], !alone)}>{tr(alone ? 'track.unsolo' : 'track.solo')}</MenuItem>
      <MenuItem onClick={() => void edit([trackRemove(ref)])}>{tr('track.remove')}</MenuItem>
      <MenuItem onClick={() => void addAdditive(ref.id, ref.property)}>{tr('track.add')}</MenuItem>
    </>
  );
}
// Whether a value can have additive tracks: a number the format lets motions move, which is not a track's own weight.
export function mayAdd(ref: TrackRef, s: ProjectScene): boolean {
  if (!ref.id || ref.id === '#camera') return /^(x|y|scale|rotation)$/.test(ref.property);
  const at = ownerOf(ref, s);
  return !!at && !at.o.track && at.a.moves && (at.a.type === 'number' || at.a.type === 'integer');
}
