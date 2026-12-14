// Every dialog the page opens, from the store's list: the newest is on top. Fluent's Dialog keeps
// the focus inside, closes on Esc and animates itself in and out; what is in it is the page's own.
import { useEffect, useRef, useState, type ReactNode } from 'react';
import { t as tr, tn, type Key } from '../i18n';
import { Checkbox, Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle, useRestoreFocusTarget } from '@fluentui/react-components';
import { Checkmark12Filled, FolderOpen16Regular, Video16Regular } from '@fluentui/react-icons';
import { UacShield } from '../icons';
import { send, thumbUrl, wallpaperUrl } from '../native';
import { edit } from '../preview';
import { DisplaySketch } from '../displays';
import { addToList, apply, closeDialog, copyText, favoritesFirst, importFlow, listShown, periodLabel, placeOf, screenTheme, themeOf, useStore, workshopFlow, type Dialog as DialogState } from '../store';
import { Button, cx, Segmented, TextInput } from '../ui/controls';
import { AgeDialog } from './Age';
import { ImportDialog } from './Import';
import { WorkshopDialog } from './Workshop';
import { PluginWarningDialog } from './PluginWarning';
import { PresetsDialog } from './Presets';
import { Shortcuts } from './Shortcuts';
import { CapabilitiesDialog } from './Capabilities';
import { PublishComponentDialog } from '../steam/PublishComponentDialog';
import { PublishDialog } from '../steam/PublishDialog';

export function Dialogs() {
  const { dialogs } = useStore();
  return (
    <>
      {dialogs.map(d => <One key={d.id} d={d} />)}
    </>
  );
}

// `width` where neither the usual 440 px nor `wide` 720 suits: room for three long buttons in a row.
function Frame({ d, title, children, actions, wide, width }: { d: DialogState; title: string; children: ReactNode; actions?: ReactNode; wide?: boolean; width?: number }) {
  return (
    <Dialog open onOpenChange={(_, data) => !data.open && closeDialog(d.id)}>
      <DialogSurface className="dialog" style={{ maxWidth: width ? `${width}px` : wide ? '720px' : '440px' }}>
        <DialogBody>
          <DialogTitle>{title}</DialogTitle>
          <DialogContent>{children}</DialogContent>
          {actions && <DialogActions>{actions}</DialogActions>}
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}

function One({ d }: { d: DialogState }) {
  const close = () => closeDialog(d.id);
  switch (d.kind) {
    case 'problem':
      return (
        <Frame d={d} title={d.title || tr('dialog.problem.title')} actions={<Button variant="primary" onClick={close}>{tr('button.ok')}</Button>}>
          <p className="selectable dlg-lines">{d.text}</p>
        </Frame>
      );
    case 'confirm':
      return (
        <Frame d={d} title={d.title} actions={<>
          <Button onClick={close}>{tr('button.cancel')}</Button>
          <Button variant="primary" shield={d.elevated} onClick={() => { close(); d.run(); }}>{d.action}</Button>
        </>}>
          <div className="dlg-text">
            {d.body.map((l, i) => <p key={i} className={i ? 'quiet' : undefined}>{l}</p>)}
          </div>
        </Frame>
      );
    case 'name':
      return <NameDialog d={d} />;
    case 'credit':
      return <CreditDialog d={d} />;
    case 'monitor':
      return <MonitorDialog d={d} />;
    case 'shortcuts':
      return <Frame d={d} title={tr('shortcuts.title')} width={1080} actions={<Button onClick={close}>{tr('button.close')}</Button>}><Shortcuts /></Frame>;
    case 'presets':
      return <PresetsDialog d={d} />;
    case 'newTheme':
      return <NewThemeDialog d={d} />;
    case 'wallpaper':
      return <WallpaperDialog d={d} />;
    case 'rotation':
      return <RotationDialog d={d} />;
    case 'copyComponents':
      return <CopyComponentsDialog d={d} />;
    case 'workshop':
      return <WorkshopDialog d={d} />;
    case 'import':
      return <ImportDialog d={d} />;
    case 'pluginWarning':
      return <PluginWarningDialog d={d} />;
    case 'capabilities':
      return <CapabilitiesDialog d={d} />;
    case 'export':
      return <ExportDialog d={d} />;
    case 'age':
      return <AgeDialog d={d} />;
    case 'publishComponent':
      return <PublishComponentDialog d={d} />;
    case 'publish':
      return <PublishDialog d={d} />;
    case 'componentLog':
      return <ComponentLogDialog d={d} />;
  }
}

// A component's logs, one script's at a time, read-only, the newest line at the foot and in view. The
// lock screen's background script is the signed-in person's own log; the others are the computer's.
function ComponentLogDialog({ d }: { d: Extract<DialogState, { kind: 'componentLog' }> }) {
  const s = useStore();
  const report = s.componentLog && s.componentLog.component === d.component ? s.componentLog : null;
  const logs = report?.logs ?? [];
  const [side, setSide] = useState<string>('');
  const shown = logs.find(l => l.side === side) ?? logs[0];
  const text = shown ? shown.lines.join('\n') : '';
  const view = useRef<HTMLPreElement>(null);
  useEffect(() => {
    if (view.current) view.current.scrollTop = view.current.scrollHeight;
  }, [shown?.side, text]);
  return (
    <Frame d={d} wide title={tr('complib.log.title', { name: d.name })} actions={<>
      <Button disabled={!text} onClick={() => copyText(text)}>{tr('complib.log.copy')}</Button>
      <Button variant="primary" onClick={() => closeDialog(d.id)}>{tr('button.close')}</Button>
    </>}>
      {shown && (
        <div className="dlg-stack clog">
          {logs.length > 1 && (
            <Segmented label={tr('complib.trouble.logs')} value={shown.side} onChange={setSide}
              options={logs.map(l => ({ value: l.side, label: tr(`complib.log.side.${l.side}` as Key) }))} />
          )}
          <div className="dlg-field">
            {shown.unreadable ? <p className="clog-empty">{tr('complib.log.unreadable')}</p>
              : text ? <pre ref={view} className="clog-text selectable" tabIndex={0}>{text}</pre>
              : <p className="clog-empty">{tr('complib.log.empty')}</p>}
            <div className="t-cap clog-path selectable">{shown.path}</div>
            {shown.side === 'locked' && <div className="t-cap">{tr('complib.log.own')}</div>}
            {shown.trimmed && <div className="t-cap">{tr('complib.log.trimmed', { n: shown.lines.length })}</div>}
          </div>
        </div>
      )}
    </Frame>
  );
}

// Before a theme whose components show pictures the person chose is exported, whether the pictures go
// with it: they may be the person's own photos, or someone else's. Asked each time, as the native side
// asks (host.cpp ExportTheme), or before a project's theme is written to a file (store.ts writeProject). Publishing to the Workshop asks in its own dialog.
// For a theme that uses font files of the library, also whether they are copied beside the package.
function ExportDialog({ d }: { d: Extract<DialogState, { kind: 'export' }> }) {
  const theme = themeOf(d.theme);
  const { project } = useStore();
  const [fonts, setFonts] = useState(false);
  const answer = (pictures: boolean) => {
    closeDialog(d.id);
    if (project?.id === d.theme) send('projectExport', { pictures });
    else send('export', { theme: d.theme, pictures, fonts });
  };
  const tick = d.fonts && <Checkbox className="dlg-tick" checked={fonts} onChange={(_, data) => setFonts(data.checked === true)} label={tr('dialog.export.fonts')} />;
  if (!d.pictures) {
    return (
      <Frame d={d} title={tr('dialog.pictures.title.export', { name: theme?.name ?? '' })} actions={<>
        <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
        <Button variant="primary" onClick={() => answer(false)}>{tr('dialog.export.action')}</Button>
      </>}>
        {tick}
      </Frame>
    );
  }
  return (
    // Three buttons that say what they do run long in Japanese: wider than the usual dialog.
    <Frame d={d} width={600} title={tr('dialog.pictures.title.export', { name: theme?.name ?? '' })} actions={<>
      <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
      <Button onClick={() => answer(false)}>{tr('dialog.pictures.without.export')}</Button>
      <Button variant="primary" onClick={() => answer(true)}>{tr('dialog.pictures.with.export')}</Button>
    </>}>
      <div className="dlg-text">
        <p>{tn('dialog.pictures.body', d.pictures)}</p>
        <p className="quiet">{tr('dialog.pictures.detail.export')}</p>
        {tick}
      </div>
    </Frame>
  );
}

// A label over its control.
function Labelled({ label, htmlFor, hint, children }: { label: string; htmlFor?: string; hint?: string; children: ReactNode }) {
  return (
    <div className="dlg-field">
      <div className="dlg-label">
        <label htmlFor={htmlFor}>{label}</label>
        {hint && <span className="t-cap3">{hint}</span>}
      </div>
      {children}
    </div>
  );
}

function NameDialog({ d }: { d: Extract<DialogState, { kind: 'name' }> }) {
  const [value, setValue] = useState(d.value);
  const done = () => {
    const v = value.trim();
    if (!v) return;
    closeDialog(d.id);
    d.run(v);
  };
  return (
    <Frame d={d} title={d.title} actions={<>
      <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
      <Button variant="primary" shield={!d.free} disabled={!value.trim()} onClick={done}>{d.action}</Button>
    </>}>
      <Labelled label={tr('dialog.name')} htmlFor="dlg-name">
        <TextInput id="dlg-name" value={d.value} maxLength={d.free ? 64 : 40} autoFocus live={setValue} onEnter={done} />
      </Labelled>
    </Frame>
  );
}

// Who made a theme's wallpaper and where it comes from: its author, what the work is called there and
// its Steam Workshop item. Filled in for a Wallpaper Engine wallpaper as it comes in; the person may
// change any of them, or clear them all to credit no one.
function CreditDialog({ d }: { d: Extract<DialogState, { kind: 'credit' }> }) {
  const th = themeOf(d.theme);
  const [author, setAuthor] = useState(th?.author ?? '');
  const [name, setName] = useState(th?.credit.name ?? '');
  const [workshop, setWorkshop] = useState(th?.credit.workshop ?? '');
  // An item id is a whole number from 1 (theme.h IsWorkshopId); the native side checks it again.
  const id = workshop.trim();
  const ok = id === '' || (/^[1-9][0-9]{0,19}$/.test(id) && (id.length < 20 || id <= '18446744073709551615'));
  const done = () => {
    if (!ok || !th) return;
    closeDialog(d.id);
    send('credit', { theme: d.theme, author: author.trim(), name: name.trim(), workshop: id });
  };
  return (
    <Frame d={d} title={tr('dialog.credit.title', { name: th?.name ?? '' })} actions={<>
      <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
      <Button variant="primary" shield disabled={!ok} onClick={done}>{tr('dialog.credit.action')}</Button>
    </>}>
      <div className="dlg-stack">
        <Labelled label={tr('dialog.credit.author')} htmlFor="dlg-credit-author">
          <TextInput id="dlg-credit-author" value={author} maxLength={40} autoFocus live={setAuthor} onEnter={done} />
        </Labelled>
        <Labelled label={tr('dialog.credit.name')} htmlFor="dlg-credit-name">
          <TextInput id="dlg-credit-name" value={name} maxLength={128} live={setName} onEnter={done} />
        </Labelled>
        <Labelled label={tr('dialog.credit.workshop')} htmlFor="dlg-credit-workshop" hint={ok ? undefined : tr('dialog.credit.workshop_bad')}>
          <TextInput id="dlg-credit-workshop" value={workshop} maxLength={20} mono live={setWorkshop} onEnter={done} />
        </Labelled>
        <p className="t-cap">{tr('dialog.credit.detail')}</p>
      </div>
    </Frame>
  );
}

function MonitorDialog({ d }: { d: Extract<DialogState, { kind: 'monitor' }> }) {
  const s = useStore();
  const t = themeOf(d.theme);
  const pick = (monitor: string) => {
    closeDialog(d.id);
    apply(d.theme, monitor);
  };
  return (
    <Frame d={d} title={tr('dialog.apply.title', { name: t?.name ?? '' })} wide actions={<Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>}>
      <div className="choices">
        {/* Each display named, placed beside the main one and marked in a sketch of the arrangement. */}
        {s.env.monitors.map(m => (
          <button key={m.key} type="button" className="choice" onClick={() => pick(m.key)}>
            <DisplaySketch highlight={m.key} />
            <span className="ellipsis">{m.name}</span>
            <span className="t-cap3 ellipsis">{`${placeOf(m)} · ${m.width}×${m.height}`}</span>
            <span className="t-cap3 ellipsis">{tr('dialog.apply.now', { name: themeOf(screenTheme(m.key))?.name ?? '' })}</span>
          </button>
        ))}
        <button type="button" className="choice" onClick={() => pick('all')}>
          <DisplaySketch highlight="all" />
          <span>{tr('monitor.all')}</span>
          <span className="t-cap3">{tr('dialog.apply.all.detail')}</span>
        </button>
      </div>
    </Frame>
  );
}

// The wallpapers already here, the chosen one outlined and focused first; the last cells bring in
// a new one. The import cell goes straight to a file dialog and the administrator's approval when
// it carries the `shield`, and otherwise first asks what to import; where there is Wallpaper
// Engine and `onWorkshop` is given, a last cell offers its videos. One import runs at a time: while
// one does (the busy bar is up), the cells that bring in a new one are not offered.
function WallpaperGrid({ current, onPick, onImport, importLabel, importDetail, shield, onWorkshop, focusCurrent }: {
  current: string;
  onPick: (id: string) => void;
  onImport: () => void;
  importLabel: string;
  importDetail: string;
  shield?: boolean;
  onWorkshop?: () => void;
  focusCurrent?: boolean;
}) {
  const s = useStore();
  // Closing what the import cell opened over this dialog puts the focus back on that cell.
  const restoreFocus = useRestoreFocusTarget();
  // The dialog puts the focus on its first control as it opens; where the grid is the choice, it
  // goes to the wallpaper chosen now instead, once the dialog has done so.
  const chosen = useRef<HTMLButtonElement>(null);
  useEffect(() => {
    if (!focusCurrent) return;
    const timer = window.setTimeout(() => chosen.current?.focus(), 60);
    return () => clearTimeout(timer);
  }, [focusCurrent]);
  return (
    <div className="pictures" role="listbox" aria-label={tr('inspector.wallpaper')}>
      {s.lib!.wallpapers.map(w => (
        <button key={w.id} ref={current === w.id ? chosen : undefined} type="button" className={cx('pick', current === w.id && 'on')} role="option" aria-selected={current === w.id} onClick={() => onPick(w.id)}>
          <img className="pic" src={wallpaperUrl(w.id)} alt="" draggable={false} />
          <span className="ellipsis">{w.name}</span>
          <span className="t-cap3 ellipsis">{w.meta}</span>
        </button>
      ))}
      <button type="button" className="pick" {...restoreFocus} disabled={!!s.busy} onClick={onImport}>
        <span className="pic browse"><FolderOpen16Regular /></span>
        <span className="ellipsis shielded">{shield && <UacShield />}{importLabel}</span>
        <span className="t-cap3 ellipsis">{importDetail}</span>
      </button>
      {onWorkshop && s.env.wallpaperEngine && (
        <button type="button" className="pick" disabled={!!s.busy} onClick={onWorkshop}>
          <span className="pic browse"><Video16Regular /></span>
          <span className="ellipsis">Wallpaper Engine…</span>
          <span className="t-cap3 ellipsis">{tr('dialog.wallpaper.we.detail')}</span>
        </button>
      )}
    </div>
  );
}

function NewThemeDialog({ d }: { d: Extract<DialogState, { kind: 'newTheme' }> }) {
  const [name, setName] = useState(() => tr('dialog.new.default_name'));
  const [wallpaper, setWallpaper] = useState('default');
  const create = () => {
    closeDialog(d.id);
    send('newTheme', { name: name.trim() || tr('dialog.new.default_name'), wallpaper });
  };
  return (
    <Frame d={d} title={tr('dialog.new.title')} wide actions={<>
      <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
      <Button variant="primary" shield onClick={create}>{tr('dialog.new.action')}</Button>
    </>}>
      <div className="dlg-stack">
        <Labelled label={tr('dialog.name')} htmlFor="dlg-new-name">
          <TextInput id="dlg-new-name" value={tr('dialog.new.default_name')} maxLength={40} autoFocus live={setName} />
        </Labelled>
        <Labelled label={tr('inspector.wallpaper')} hint={tr('dialog.new.hint')}>
          {/* What to import is asked as on the library's Import, Wallpaper Engine included; this
              dialog stays under that question until a kind is chosen. */}
          <WallpaperGrid current={wallpaper} onPick={setWallpaper} importLabel={tr('dialog.new.import')} importDetail={tr('dialog.new.import.detail')}
            onImport={() => importFlow(d.id)} />
        </Labelled>
      </div>
    </Frame>
  );
}

function WallpaperDialog({ d }: { d: Extract<DialogState, { kind: 'wallpaper' }> }) {
  const s = useStore();
  return (
    <Frame d={d} title={tr('dialog.wallpaper.title')} wide actions={<Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>}>
      <WallpaperGrid current={s.open?.wallpaper.ref ?? ''} focusCurrent onPick={ref => { closeDialog(d.id); edit('wallpaper', { ref }); }} importLabel={tr('dialog.import_file')}
        importDetail={tr('dialog.wallpaper.file.detail')} shield onImport={() => { closeDialog(d.id); send('importWallpaper'); }}
        onWorkshop={() => { closeDialog(d.id); workshopFlow(true); }} />
    </Frame>
  );
}

// Themes added to the end of one of the rotation's lists, chosen by their pictures, any number at once.
function RotationDialog({ d }: { d: Extract<DialogState, { kind: 'rotation' }> }) {
  const s = useStore();
  const [chosen, setChosen] = useState<string[]>([]);
  const period = d.list > 0 ? s.lib!.settings.rotation.periods[d.list - 1] : undefined;
  const inList = listShown(d.list);
  const others = favoritesFirst(s.lib!.themes.filter(t => !inList.includes(t.id)));
  const picked = chosen.filter(id => others.some(t => t.id === id));
  const all = others.length > 0 && picked.length === others.length;
  const toggle = (id: string) => setChosen(c => (c.includes(id) ? c.filter(x => x !== id) : [...c, id]));
  const run = () => {
    if (!picked.length) return;
    closeDialog(d.id);
    // In the order they were chosen.
    addToList(d.list, picked);
  };
  const title = tr(period ? 'dialog.rotation.title_period' : 'dialog.rotation.title');
  return (
    <Frame d={d} title={title} wide actions={<>
      <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
      <Button variant="primary" disabled={!picked.length} onClick={run}>{tr('dialog.rotation.action')}</Button>
    </>}>
      <div className="dlg-stack">
        <div className="dlg-text">
          <p>{period
            ? (others.length ? tr('dialog.rotation.body_period', { period: periodLabel(period) }) : tr('dialog.rotation.all_in_period'))
            : tr(others.length ? 'dialog.rotation.body' : 'dialog.rotation.all_in')}</p>
        </div>
        {others.length > 0 && (
          <div className="pictures" role="listbox" aria-multiselectable="true" aria-label={title}>
            {others.map(t => {
              const on = picked.includes(t.id);
              return (
                <button key={t.id} type="button" className={cx('pick', on && 'on')} role="option" aria-selected={on} onClick={() => toggle(t.id)}>
                  <span className="picbox">
                    <img className="pic" src={thumbUrl(t.id, t.revision, 296, s.tick)} alt="" draggable={false} />
                    <span className="tick" aria-hidden="true">{on && <Checkmark12Filled />}</span>
                  </span>
                  <span className="ellipsis">{t.name}</span>
                  <span className="t-cap3 ellipsis">{t.summary}</span>
                </button>
              );
            })}
          </div>
        )}
        {others.length > 0 && (
          <div className="dlg-foot">
            <span className="t-cap3">{picked.length ? tn('dialog.copy_components.picked', picked.length) : tr('dialog.copy_components.none')}</span>
            <Button size="sm" onClick={() => setChosen(all ? [] : others.map(t => t.id))}>{tr(all ? 'we.pick_none' : 'we.pick_all')}</Button>
          </div>
        )}
      </div>
    </Frame>
  );
}

// The open theme's components, given to other themes chosen by their pictures, any number at once.
// The components the chosen themes had are replaced; their wallpapers stay.
function CopyComponentsDialog({ d }: { d: Extract<DialogState, { kind: 'copyComponents' }> }) {
  const s = useStore();
  const [chosen, setChosen] = useState<string[]>([]);
  const open = s.open;
  const others = favoritesFirst(s.lib!.themes.filter(t => t.id !== open?.id));
  // A theme removed while the dialog is open no longer counts.
  const picked = chosen.filter(id => others.some(t => t.id === id));
  const all = others.length > 0 && picked.length === others.length;
  const toggle = (id: string) => setChosen(c => (c.includes(id) ? c.filter(x => x !== id) : [...c, id]));
  const run = () => {
    if (!picked.length) return;
    closeDialog(d.id);
    send('copyComponents', { themes: picked });
  };
  if (!open) return null;
  return (
    <Frame d={d} title={tr('dialog.copy_components.title')} wide actions={<>
      <Button onClick={() => closeDialog(d.id)}>{tr('button.cancel')}</Button>
      <Button variant="primary" disabled={!picked.length} onClick={run}>{tr('dialog.copy_components.action')}</Button>
    </>}>
      <div className="dlg-stack">
        <div className="dlg-text">
          <p>{tr('dialog.copy_components.body', { name: open.name })}</p>
          <p className="quiet">{tr('dialog.copy_components.later', { name: open.name })}</p>
        </div>
        <div className="pictures" role="listbox" aria-multiselectable="true" aria-label={tr('dialog.copy_components.title')}>
          {others.map(t => {
            const on = picked.includes(t.id);
            return (
              <button key={t.id} type="button" className={cx('pick', on && 'on')} role="option" aria-selected={on} onClick={() => toggle(t.id)}>
                <span className="picbox">
                  <img className="pic" src={thumbUrl(t.id, t.revision, 296, s.tick)} alt="" draggable={false} />
                  <span className="tick" aria-hidden="true">{on && <Checkmark12Filled />}</span>
                </span>
                <span className="ellipsis">{t.name}</span>
                <span className="t-cap3 ellipsis">{t.summary}</span>
              </button>
            );
          })}
        </div>
        <div className="dlg-foot">
          <span className="t-cap3">{picked.length ? tn('dialog.copy_components.picked', picked.length) : tr('dialog.copy_components.none')}</span>
          <Button size="sm" onClick={() => setChosen(all ? [] : others.map(t => t.id))}>{tr(all ? 'we.pick_none' : 'we.pick_all')}</Button>
        </div>
      </div>
    </Frame>
  );
}
