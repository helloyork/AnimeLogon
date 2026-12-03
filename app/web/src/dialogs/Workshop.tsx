// Wallpaper Engine's video and web wallpapers on this computer (app/src/workshop.h), to look at before
// they are brought in: as new themes, any number at once, or one video as the open theme's wallpaper
// (a web wallpaper always comes as a theme of its own). A video plays while it is pointed at, and the
// one chosen last plays large beside the list, in the shape of the main display, filling it as the
// logon screen fills it by default; a web wallpaper shows its preview picture. With web wallpapers
// chosen, the dialog asks whether they take clicks on the logon screen.
import { useState, type CSSProperties } from 'react';
import { t as tr, tn } from '../i18n';
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { Checkmark12Filled, Search16Regular } from '@fluentui/react-icons';
import { calm } from '../motion';
import { send } from '../native';
import { closeDialog, mainMonitor, useStore, type Dialog as DialogState } from '../store';
import type { WorkshopItem } from '../types';
import { Button, cx } from '../ui/controls';
import { InteractiveSwitch } from './Import';

const fileUrl = (w: WorkshopItem, file: string) => `${w.base}${encodeURIComponent(w.dir)}/${encodeURIComponent(file)}`;

function sizeText(bytes: number) {
  const mb = bytes / 1048576;
  if (mb >= 1024) return `${(mb / 1024).toFixed(1)} GB`;
  return `${mb < 10 ? mb.toFixed(1) : Math.round(mb)} MB`;
}

const sourceText = (w: WorkshopItem) => tr(w.source === 'mine' ? 'we.source.mine' : 'we.source.workshop');

function duration(seconds: number) {
  const s = Math.max(0, Math.round(seconds));
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
}

// Videos this page could not play: their pictures stand in for them from then on.
const unplayable = new Set<string>();

export function WorkshopDialog({ d }: { d: Extract<DialogState, { kind: 'workshop' }> }) {
  const s = useStore();
  const found = s.workshop;
  const [query, setQuery] = useState('');
  const [chosen, setChosen] = useState<string[]>([]);
  const [shown, setShown] = useState<string | null>(null);
  const [interactive, setInteractive] = useState(false);
  const close = () => closeDialog(d.id);

  const items = (found?.items ?? []).filter(w => !d.wallpaper || w.kind !== 'web');
  const byId = new Map(items.map(w => [w.id, w]));
  const words = query.trim().toLowerCase();
  const visible = words ? items.filter(w => w.title.toLowerCase().includes(words)) : items;
  // A new look may have lost some: only what is still there counts.
  const picked = chosen.filter(id => byId.has(id));
  const current = (shown && byId.get(shown)) || visible[0] || null;
  const bytes = picked.reduce((n, id) => n + (byId.get(id)?.bytes ?? 0), 0);
  // A web wallpaper's size is not counted: its folder is, once imported.
  const webs = picked.some(id => byId.get(id)?.kind === 'web');
  const allPicked = visible.length > 0 && visible.every(w => picked.includes(w.id));

  // One import at a time: while another runs (the busy bar is up), these wait for it.
  const busy = !!s.busy;
  const bring = (ids: string[]) => {
    if (!ids.length || busy) return;
    close();
    send('importWorkshop', { items: ids, wallpaper: d.wallpaper, interactive: webs && interactive });
  };
  const choose = (w: WorkshopItem) => {
    setShown(w.id);
    if (d.wallpaper) setChosen([w.id]);
    else setChosen(c => (c.includes(w.id) ? c.filter(x => x !== w.id) : [...c, w.id]));
  };
  const chooseAll = () => {
    const ids = new Set(visible.map(w => w.id));
    setChosen(c => (allPicked ? c.filter(id => !ids.has(id)) : [...c.filter(id => !ids.has(id)), ...ids]));
  };

  let summary: string;
  if (d.wallpaper) summary = picked.length ? tr('we.summary.wallpaper', { name: byId.get(picked[0])!.title }) : tr('we.summary.wallpaper.none');
  else if (!picked.length) summary = tr('we.summary.none');
  else summary = webs ? tn('we.summary.picked_web', picked.length) : tn('we.summary.picked', picked.length, { size: sizeText(bytes) });

  return (
    <Dialog open onOpenChange={(_, data) => !data.open && close()}>
      <DialogSurface className="dialog we-dialog">
        <DialogBody>
          <DialogTitle>{tr(d.wallpaper ? 'we.title.wallpaper' : 'we.title')}</DialogTitle>
          <DialogContent>
            {!found ? (
              <div className="we-empty" role="status"><p className="t-cap">{tr('we.searching')}</p></div>
            ) : found.folders === 0 ? (
              <div className="we-empty">
                <p>{tr('we.none')}</p>
                <p className="t-cap">{tr('we.none.detail')}</p>
              </div>
            ) : items.length === 0 ? (
              <div className="we-empty">
                <p>{tr('we.no_videos')}</p>
                {found.others > 0 && <p className="t-cap">{tn('we.others', found.others)}</p>}
              </div>
            ) : (
              <div className="we">
                <div className="we-bar">
                  <label className="field sm we-search">
                    <Search16Regular />
                    <input type="search" aria-label={tr('we.search')} placeholder={tr('we.search')} value={query} spellCheck={false}
                      onChange={e => setQuery(e.currentTarget.value)} />
                  </label>
                  <span className="t-cap num">
                    {tn('we.count', items.length, { count: words ? `${visible.length} / ${items.length}` : `${items.length}` }) +
                      (found.others ? tn('we.count.others', found.others) : '')}
                  </span>
                  {!d.wallpaper && visible.length > 0 && (
                    <Button size="sm" className="we-all" onClick={chooseAll}>{tr(allPicked ? 'we.pick_none' : 'we.pick_all')}</Button>
                  )}
                </div>
                <div className="we-main">
                  <div className="we-list" role="listbox" aria-label={tr('we.list')} aria-multiselectable={!d.wallpaper}>
                    {visible.map(w => (
                      <Card key={w.id} w={w} chosen={picked.includes(w.id)} multi={!d.wallpaper}
                        onChoose={() => choose(w)} onBring={d.wallpaper ? () => bring([w.id]) : undefined} />
                    ))}
                    {visible.length === 0 && <p className="t-cap3">{tr('we.no_match', { query: query.trim() })}</p>}
                  </div>
                  <aside className="we-detail" aria-label={tr('we.preview')}>
                    {current && <Detail key={current.id} w={current} />}
                  </aside>
                </div>
                {webs && <InteractiveSwitch value={interactive} onChange={setInteractive} />}
              </div>
            )}
          </DialogContent>
          <DialogActions position="start">
            {found && items.length > 0 && <span className="t-cap we-sum">{summary}</span>}
          </DialogActions>
          <DialogActions>
            <Button onClick={close}>{tr('button.cancel')}</Button>
            <Button variant="primary" shield disabled={!picked.length || busy} onClick={() => bring(picked)}>
              {d.wallpaper ? tr('we.import_use') : picked.length > 1 ? tr('we.import_n', { n: picked.length }) : tr('we.import')}
            </Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}

// One wallpaper in the list: its picture, playing while pointed at; a click chooses it (or, with
// several allowed, chooses it or takes it out again).
function Card({ w, chosen, multi, onChoose, onBring }: { w: WorkshopItem; chosen: boolean; multi: boolean; onChoose: () => void; onBring?: () => void }) {
  const [hover, setHover] = useState(false);
  const [, redraw] = useState(0);
  const play = hover && !calm() && w.kind !== 'web' && !unplayable.has(w.id);
  return (
    <button type="button" role="option" aria-selected={chosen} className={cx('we-card', chosen && 'on')} title={w.title}
      onClick={onChoose} onDoubleClick={onBring} onPointerEnter={() => setHover(true)} onPointerLeave={() => setHover(false)}>
      <span className="we-pic">
        {w.preview && <img src={fileUrl(w, w.preview)} alt="" loading="lazy" decoding="async" draggable={false} />}
        {play && (
          <video src={fileUrl(w, w.video)} muted loop autoPlay playsInline preload="auto" aria-hidden="true"
            onError={() => { unplayable.add(w.id); redraw(n => n + 1); }} />
        )}
        {multi && <span className="we-check" aria-hidden="true">{chosen && <Checkmark12Filled />}</span>}
      </span>
      <span className="ellipsis">{w.title}</span>
      <span className="t-cap3 ellipsis num">{`${sourceText(w)} · ${w.kind === 'web' ? tr('we.web') : sizeText(w.bytes)}`}</span>
    </button>
  );
}

// The wallpaper chosen last, large: playing as the main display would show it, and what it is.
function Detail({ w }: { w: WorkshopItem }) {
  const web = w.kind === 'web';
  const [failed, setFailed] = useState(unplayable.has(w.id));
  const [shape, setShape] = useState<{ width: number; height: number; seconds: number } | null>(null);
  const m = mainMonitor();
  const play = !calm() && !failed && !web;
  return (
    <>
      <div className="we-big" style={{ aspectRatio: `${m.width} / ${m.height}` } as CSSProperties}>
        {w.preview && <img src={fileUrl(w, w.preview)} alt="" draggable={false} />}
        {play && (
          <video src={fileUrl(w, w.video)} muted loop autoPlay playsInline preload="auto" aria-hidden="true"
            onLoadedMetadata={e => {
              const v = e.currentTarget;
              setShape({ width: v.videoWidth, height: v.videoHeight, seconds: v.duration });
            }}
            onError={() => { unplayable.add(w.id); setFailed(true); }} />
        )}
      </div>
      <h3 className="we-title selectable">{w.title}</h3>
      <dl className="facts">
        <dt>{tr('we.fact.source')}</dt>
        <dd>{tr(w.source === 'mine' ? 'we.fact.mine' : 'we.fact.workshop')}</dd>
        {shape && shape.width > 0 && (
          <>
            <dt>{tr('we.fact.picture')}</dt>
            <dd className="num">{`${shape.width}×${shape.height}` + (isFinite(shape.seconds) ? ` · ${duration(shape.seconds)}` : '')}</dd>
          </>
        )}
        {web && (
          <>
            <dt>{tr('we.fact.kind')}</dt>
            <dd>{tr('we.fact.web')}</dd>
          </>
        )}
        <dt>{tr(web ? 'we.fact.page' : 'we.fact.file')}</dt>
        <dd className="ellipsis selectable" title={web ? w.page : w.video}>{web ? w.page : w.video}</dd>
        {!web && (
          <>
            <dt>{tr('we.fact.size')}</dt>
            <dd className="num">{sizeText(w.bytes)}</dd>
          </>
        )}
      </dl>
      {failed && <p className="t-cap3">{tr('we.cannot_play')}</p>}
    </>
  );
}
