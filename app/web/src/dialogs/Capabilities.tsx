// The confirmation before components come in that can do more than show things: for a component,
// and for a theme that brings such components, what each of them can do on the lock screen, as
// AnimeLogon worked it out from the component itself (common/src/capabilities.cpp), grouped by
// component. Install goes on to the administrator's prompt; closing the dialog any other way
// installs nothing (app/src/host.cpp ConfirmCapabilities).
import { useRef } from 'react';
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
// The words of each line are under capability.<id> and capability.<id>.detail, one pair a row of
// capabilities.cpp's table: a new row needs only its words.
import { t, tn, type Key } from '../i18n';
import { send } from '../native';
import { closeDialog, type Dialog as DialogState } from '../store';
import { Button, cx } from '../ui/controls';

// A key as <keys key> names it, as the keyboard labels it.
const KEY_NAMES: Record<string, string> = { pageup: 'Page Up', pagedown: 'Page Down', backspace: 'Backspace' };
const keyName = (k: string) => KEY_NAMES[k] ?? (k.length === 1 ? k.toUpperCase() : k.charAt(0).toUpperCase() + k.slice(1));

// A capability's detail, apart: "<address>\t<words>" for an address, "<key>\t<words>" for a key,
// or words alone: the author's for what <permissions> declares, a token's label for a secret.
export function capabilityDetail(id: string, detail: string): { what: string; words: string } {
  const tab = detail.indexOf('\t');
  const what = tab < 0 ? '' : detail.slice(0, tab);
  return { what: id === 'keys' ? keyName(what) : what, words: tab < 0 ? detail : detail.slice(tab + 1) };
}

export function CapabilitiesDialog({ d }: { d: Extract<DialogState, { kind: 'capabilities' }> }) {
  const answered = useRef(false);
  const answer = (accept: boolean) => {
    if (answered.current) return;
    answered.current = true;
    closeDialog(d.id);
    send('capabilities', { accept });
  };
  return (
    <Dialog open onOpenChange={(_, data) => !data.open && answer(false)}>
      <DialogSurface className="dialog" style={{ maxWidth: '520px' }}>
        <DialogBody>
          <DialogTitle>{t('capabilities.title')}</DialogTitle>
          <DialogContent>
            <div className="dlg-stack">
              <p className="capabilities-lead">{d.what === 'theme' ? tn('capabilities.lead.theme', d.count) : tn('capabilities.lead', d.count)}</p>
              {d.components.map((c, i) => (
                <section key={i} className="capabilities" aria-label={c.name}>
                  <h3 className="selectable">{c.name}</h3>
                  {c.description && <p className="capabilities-desc selectable">{c.description}</p>}
                  <ul>
                    {c.items.map(item => (
                      <li key={item.id}>
                        <span className="capability-name">{t(`capability.${item.id}` as Key)}</span>
                        <span className="t-cap">{t(`capability.${item.id}.detail` as Key)}</span>
                        {/* A detail each line: what it is (an address, a key) and the author's words for why. */}
                        {item.details.length > 0 && (
                          <ul className="capability-list">
                            {item.details.map((d, i) => {
                              const { what, words } = capabilityDetail(item.id, d);
                              const address = item.id.startsWith('network') && item.id !== 'network_feed';
                              return (
                                <li key={i}>
                                  {what && <span className={cx('selectable', address && 'capability-addr')}>{what}</span>}
                                  {words && <span className="t-cap selectable">{words}</span>}
                                </li>
                              );
                            })}
                          </ul>
                        )}
                      </li>
                    ))}
                  </ul>
                </section>
              ))}
            </div>
          </DialogContent>
          <DialogActions>
            <Button onClick={() => answer(false)}>{t('button.cancel')}</Button>
            <Button variant="primary" shield onClick={() => answer(true)}>{t('capabilities.install')}</Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}
