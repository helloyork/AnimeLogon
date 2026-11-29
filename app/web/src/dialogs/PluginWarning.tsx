// The warning before a plugin's program comes in, every time: a new install and an update alike,
// whether the plugin was picked on the settings page or opened from its file. A plugin's program
// runs as SYSTEM on the logon screen, sees what is typed there and can do anything to the computer,
// and nothing vouches for who made it: what it says of itself is shown as it says it, marked as not
// verified. Cancel is the default and has the focus; the install button stays off until the person
// ticks that they understand. Closing the dialog in any way other than that button installs nothing.
// The administrator's prompt comes after it (app/src/host.cpp ConfirmPlugins).
import { useEffect, useId, useRef, useState } from 'react';
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { ShieldError24Filled } from '@fluentui/react-icons';
import { t, tn } from '../i18n';
import { send } from '../native';
import { closeDialog, type Dialog as DialogState } from '../store';
import { Button } from '../ui/controls';

export function PluginWarningDialog({ d }: { d: Extract<DialogState, { kind: 'pluginWarning' }> }) {
  const [understood, setUnderstood] = useState(false);
  const cancel = useRef<HTMLButtonElement>(null);
  const ackId = useId();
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
      <DialogSurface className="dialog danger-dialog" style={{ maxWidth: '520px' }}>
        <DialogBody>
          <DialogTitle>
            <span className="danger-title">
              <ShieldError24Filled aria-hidden="true" />
              {tn('plugin_warning.title', n)}
            </span>
          </DialogTitle>
          <DialogContent>
            <div className="dlg-stack">
              <div className="danger-box" role="alert">
                <p className="danger-lead">{tn('plugin_warning.lead', n)}</p>
                <ul>
                  <li>{t('plugin_warning.passwords')}</li>
                  <li>{t('plugin_warning.control')}</li>
                  <li>{t('plugin_warning.unchecked')}</li>
                </ul>
                <p className="danger-lead">{tn('plugin_warning.trust', n)}</p>
              </div>
              {d.plugins.map(p => (
                <section key={p.id} className="stated" aria-label={t('plugin_warning.stated')}>
                  <h3 className="t-cap">{t('plugin_warning.stated')}</h3>
                  <dl>
                    <dt>{t('plugin_warning.name')}</dt>
                    <dd className="selectable">{p.name}</dd>
                    <dt>{t('plugin_warning.version')}</dt>
                    <dd className="selectable">{p.previous ? t('plugin_warning.replaces', { version: p.version, previous: p.previous }) : p.version}</dd>
                    <dt>{t('plugin_warning.author')}</dt>
                    <dd className="selectable">{p.author || t('plugin_warning.author_none')}</dd>
                  </dl>
                </section>
              ))}
              <label className="ack" htmlFor={ackId}>
                <input id={ackId} type="checkbox" checked={understood} onChange={e => setUnderstood(e.currentTarget.checked)} />
                <span>{tn('plugin_warning.ack', n)}</span>
              </label>
            </div>
          </DialogContent>
          <DialogActions>
            <Button ref={cancel} onClick={() => answer(false)}>{t('button.cancel')}</Button>
            <Button variant="primary" danger shield disabled={!understood} onClick={() => answer(true)}>
              {t(update ? 'plugin_warning.update' : 'plugin_warning.install')}
            </Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}
