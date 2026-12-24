// The confirmation before components come in that can do more than show things: for a component,
// and for a theme, or a project built into one, that brings such components, what each of them can do on the lock screen, as
// AnimeLogon worked it out from the component itself (common/src/capabilities.cpp), grouped by
// component. Install goes on to the administrator's prompt; closing the dialog any other way
// installs nothing (app/src/host.cpp ConfirmCapabilities).
import { useEffect, useRef } from 'react';
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle, Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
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

// Whether a capability's detail words are the component author's: what <permissions>, <keys> and
// <namespace> say each thing is for. A token's are not words about it but the label of the Feed
// module it is filled in on.
export const byAuthor = (id: string) => id !== 'secret';

// A component author's words about a permission, behind a small "⋯": shown with AnimeLogon's own
// text, they could pass for it ("checked by AnimeLogon", "reads nothing"). A click shows them in a
// bubble that says whose they are, each after what it is about when that is not beside the dots.
export function AuthorWords({ items }: { items: { what?: string; words: string }[] }) {
  if (!items.length) return null;
  return (
    <Popover withArrow positioning={{ position: 'above', align: 'start', offset: 4 }}>
      <PopoverTrigger disableButtonEnhancement>
        <button type="button" className="author-dots" aria-label={t('capabilities.author.show')} title={t('capabilities.author.show')}>
          ⋯
        </button>
      </PopoverTrigger>
      <PopoverSurface className="pop author-words" aria-label={t('capabilities.author')}>
        <span className="t-cap">{t('capabilities.author')}</span>
        {items.map((x, i) => (
          <p key={i} className="selectable">
            {x.what && <span className="author-what">{x.what}</span>}
            {x.words}
          </p>
        ))}
      </PopoverSurface>
    </Popover>
  );
}

export function CapabilitiesDialog({ d }: { d: Extract<DialogState, { kind: 'capabilities' }> }) {
  const answered = useRef(false);
  // Cancel takes the focus as the dialog opens, as it did before the dots were the first thing that
  // could: the safe answer, not the author's words. Fluent's dialog puts the focus on the first
  // focusable element in an effect of its own, which runs before this one.
  useEffect(() => {
    document.querySelector<HTMLButtonElement>('.capabilities-cancel')?.focus();
  }, []);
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
                    {c.items.map(item => {
                      const parts = item.details.map(d => capabilityDetail(item.id, d));
                      const author = byAuthor(item.id);
                      const address = item.id.startsWith('network') && item.id !== 'network_feed';
                      // The author's words about the row as a whole (a <permissions> entry's own) go
                      // behind dots beside its name; those about an address, a key or an action, beside it.
                      const loose = author ? parts.filter(p => !p.what && p.words) : [];
                      const listed = author ? parts.filter(p => p.what) : parts;
                      return (
                        <li key={item.id}>
                          <span className="capability-name">
                            {t(`capability.${item.id}` as Key)}
                            <AuthorWords items={loose.map(p => ({ words: p.words }))} />
                          </span>
                          <span className="t-cap">{t(`capability.${item.id}.detail` as Key)}</span>
                          {listed.length > 0 && (
                            <ul className="capability-list">
                              {listed.map((p, i) => (
                                <li key={i}>
                                  {p.what && <span className={cx('selectable', address && 'capability-addr')}>{p.what}</span>}
                                  {p.words &&
                                    (author ? <AuthorWords items={[{ words: p.words }]} /> : <span className="t-cap selectable">{p.words}</span>)}
                                </li>
                              ))}
                            </ul>
                          )}
                        </li>
                      );
                    })}
                  </ul>
                </section>
              ))}
            </div>
          </DialogContent>
          <DialogActions>
            <Button className="capabilities-cancel" onClick={() => answer(false)}>{t('button.cancel')}</Button>
            <Button variant="primary" shield onClick={() => answer(true)}>{t('capabilities.install')}</Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}
