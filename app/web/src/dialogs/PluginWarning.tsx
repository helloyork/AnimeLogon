// The confirmation before a plugin's program comes in, every time: a new install and an update alike,
// whether the plugin was picked on the settings page or opened from its file. It is laid out as the
// confirmation for components that can do more than show things (Capabilities.tsx): for each plugin,
// what its program can do. A plugin's program runs as SYSTEM on the logon screen, sees what is typed
// there and can do anything to the computer. One AnimeLogon's maintainer signed says so, and that the
// signature limits nothing; of any other, its name, version and author are shown as it states them, and
// said to be unverified. A signed plugin is confirmed the same way as any, so that confirming one does
// not become a habit. Cancel has the focus; the install
// button stays off until the person ticks that they trust where it comes from. Closing the dialog in
// any way other than that button installs nothing. The administrator's prompt comes after it
// (app/src/host.cpp ConfirmPlugins).
import { useEffect, useRef, useState } from 'react';
import { Checkbox, Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { t, tn } from '../i18n';
import { send } from '../native';
import { closeDialog, type Dialog as DialogState } from '../store';
import { Button } from '../ui/controls';

export function PluginWarningDialog({ d }: { d: Extract<DialogState, { kind: 'pluginWarning' }> }) {
  const [trusted, setTrusted] = useState(false);
  const cancel = useRef<HTMLButtonElement>(null);
  const answered = useRef(false);
  const answer = (accept: boolean) => {
    if (answered.current) return;
    answered.current = true;
    closeDialog(d.id);
    send('pluginWarning', { accept });
  };
  // The dialog puts the focus on its first control as it opens, which would be the box to tick;
  // Cancel takes it once the dialog has done so.
  useEffect(() => {
    const timer = window.setTimeout(() => cancel.current?.focus(), 60);
    return () => clearTimeout(timer);
  }, []);
  const n = d.plugins.length;
  const update = d.plugins.every(p => !!p.previous);
  return (
    <Dialog open modalType="alert" onOpenChange={(_, data) => !data.open && answer(false)}>
      <DialogSurface className="dialog" style={{ maxWidth: '520px' }}>
        <DialogBody>
          <DialogTitle>{tn(update ? 'plugin_warning.title_update' : 'plugin_warning.title', n)}</DialogTitle>
          <DialogContent>
            <div className="dlg-stack">
              <p className="capabilities-lead">{tn('plugin_warning.lead', n)}</p>
              {d.plugins.map(p => (
                <section key={p.id} className="capabilities" aria-label={p.name}>
                  <h3>
                    <span className="selectable">{p.name}</span>
                    <span className="capability-keys selectable">
                      {p.previous ? t('plugin_warning.replaces', { version: p.version, previous: p.previous }) : t('plugin_warning.version', { version: p.version })}
                    </span>
                  </h3>
                  <ul>
                    <li>
                      <span className="capability-name">{t('plugin_warning.system')}</span>
                      <span className="t-cap">{t('plugin_warning.system.detail')}</span>
                    </li>
                    <li>
                      <span className="capability-name">{t('plugin_warning.input')}</span>
                      <span className="t-cap">{t('plugin_warning.input.detail')}</span>
                    </li>
                    {p.verified ? (
                      <li>
                        <span className="capability-name">{t('plugin_warning.verified')}</span>
                        <span className="t-cap">{t('plugin_warning.verified.detail')}</span>
                      </li>
                    ) : (
                      <li>
                        <span className="capability-name">{t('plugin_warning.source')}</span>
                        <span className="t-cap selectable">{t('plugin_warning.source.detail', { author: p.author || t('plugin_warning.author_none') })}</span>
                      </li>
                    )}
                  </ul>
                </section>
              ))}
              <Checkbox checked={trusted} onChange={(_, data) => setTrusted(data.checked === true)} label={tn('plugin_warning.ack', n)} />
            </div>
          </DialogContent>
          <DialogActions>
            <Button ref={cancel} onClick={() => answer(false)}>{t('button.cancel')}</Button>
            <Button variant="primary" shield disabled={!trusted} onClick={() => answer(true)}>
              {t(update ? 'plugin_warning.update' : 'plugin_warning.install')}
            </Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}
