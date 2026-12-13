// The author's own presets, to keep in order (editor/ownpresets.ts): each with what it is a preset of, to rename and to
// delete; those ticked, to export to one file; and more imported from one. Those deleted lately can be had back, and files
// that cannot be read are named with why.
import { useState } from 'react';
import { Checkbox, Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { Delete16Regular, Rename16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { closeDialog, type Dialog as DialogState } from '../store';
import { deletePreset, exportPresets, importPresets, kindLabel, renamePreset, restorePreset, usePresets } from '../editor/ownpresets';
import type { OwnPreset } from '../types';
import { Button, IconButton } from '../ui/controls';

// Before the row of what was pressed goes: its neighbour's last button has the focus, or the dialog's, which hears Esc only
// while the focus is in it.
function passFocus(from: HTMLElement) {
  const row = from.closest('li'), next = row?.nextElementSibling ?? row?.previousElementSibling;
  const to = next ? [...next.querySelectorAll('button')].at(-1) : from.closest('[role="dialog"]')?.querySelector<HTMLElement>('.fui-DialogActions button:last-of-type');
  to?.focus();
}

export function PresetsDialog({ d }: { d: Extract<DialogState, { kind: 'presets' }> }) {
  const { list, deleted, unread } = usePresets(), [ticked, setTicked] = useState<ReadonlySet<string>>(new Set());
  const picked = list.filter(p => ticked.has(p.id)).map(p => p.id);
  const tick = (id: string, on: boolean) => setTicked(was => {
    const next = new Set(was);
    if (on) next.add(id);
    else next.delete(id);
    return next;
  });
  return (
    <Dialog open onOpenChange={(_, data) => !data.open && closeDialog(d.id)}>
      <DialogSurface className="dialog" style={{ maxWidth: '560px' }}>
        <DialogBody>
          <DialogTitle>{tr('preset.manage.title')}</DialogTitle>
          <DialogContent>
            {list.length > 0 ? (
              <>
                <Checkbox className="dlg-tick" checked={picked.length === list.length ? true : picked.length ? 'mixed' : false} label={tr('preset.pick_all')}
                  onChange={() => setTicked(new Set(picked.length === list.length ? [] : list.map(p => p.id)))} />
                <ul className="own-presets">{list.map(p => <Row key={p.id} p={p} on={ticked.has(p.id)} tick={on => tick(p.id, on)} />)}</ul>
              </>
            ) : <p className="t-cap">{tr('preset.empty')}</p>}
            {unread.length > 0 && (
              <>
                <h3 className="pgroup">{tr('preset.unread')}</h3>
                <ul className="own-presets">
                  {unread.map(f => (
                    <li key={f.id} className="unread">
                      <span className="nm ellipsis selectable">{f.id}.alpreset</span>
                      <span className="t-cap">{f.why}</span>
                    </li>
                  ))}
                </ul>
              </>
            )}
            {deleted.length > 0 && (
              <>
                <h3 className="pgroup">{tr('preset.recent')}</h3>
                <ul className="own-presets">
                  {deleted.map(p => (
                    <li key={p.id}>
                      <span className="nm ellipsis" title={p.name}>{p.name}</span>
                      <span className="t-cap kind-of">{kindLabel(p.kind, p.as)}</span>
                      <Button size="sm" aria-label={tr('preset.restore_named', { name: p.name })} onClick={e => { passFocus(e.currentTarget); void restorePreset(p.id); }}>{tr('preset.restore')}</Button>
                    </li>
                  ))}
                </ul>
              </>
            )}
          </DialogContent>
          <DialogActions>
            <Button onClick={() => void importPresets()}>{tr('preset.import')}</Button>
            <Button disabled={!picked.length} onClick={() => void exportPresets(picked)}>{tr('preset.export')}</Button>
            <Button variant="primary" onClick={() => closeDialog(d.id)}>{tr('button.close')}</Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}

function Row({ p, on, tick }: { p: OwnPreset; on: boolean; tick: (on: boolean) => void }) {
  const [text, setText] = useState<string | null>(null);
  const end = (keep: boolean) => {
    if (keep && text !== null) void renamePreset(p, text);
    setText(null);
  };
  return (
    <li>
      <Checkbox checked={on} aria-label={p.name} onChange={(_, data) => tick(data.checked === true)} />
      {text === null ? <span className="nm ellipsis" title={p.name} onDoubleClick={() => setText(p.name)}>{p.name}</span> : (
        <input className="name-box" autoFocus value={text} maxLength={64} spellCheck={false} aria-label={tr('preset.rename_named', { name: p.name })} onFocus={e => e.currentTarget.select()}
          onChange={e => setText(e.currentTarget.value)} onBlur={() => end(true)}
          onKeyDown={e => {
            // Esc gives up the name, not the dialog.
            e.stopPropagation();
            if (e.nativeEvent.isComposing) return;
            if (e.key === 'Enter') end(true);
            if (e.key === 'Escape') { e.preventDefault(); end(false); }
          }} />
      )}
      <span className="t-cap kind-of">{kindLabel(p.kind, p.type)}</span>
      <IconButton size="sm" label={tr('preset.rename_named', { name: p.name })} icon={<Rename16Regular />} onClick={() => setText(p.name)} />
      <IconButton size="sm" label={tr('preset.delete_named', { name: p.name })} icon={<Delete16Regular />} onClick={e => { passFocus(e.currentTarget); void deletePreset(p); }} />
    </li>
  );
}
