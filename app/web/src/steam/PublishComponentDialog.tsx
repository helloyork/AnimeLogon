// Which component of the person's own to publish to the Steam Workshop, opened from the Editor's list of
// what they published: those imported on their own, as the native side says which can be (state.ts Own).
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { ComponentPicture, kindName, kindOf } from '../components/shared';
import { t } from '../i18n';
import { closeDialog, useStore, type Dialog as DialogState } from '../store';
import { Button } from '../ui/controls';
import { openPublish, useSteam } from './state';

export function PublishComponentDialog({ d }: { d: Extract<DialogState, { kind: 'publishComponent' }> }) {
  const { lib } = useStore();
  const { own } = useSteam();
  const can = (lib?.components ?? []).filter(c => own.components.includes(c.id));
  return (
    <Dialog open onOpenChange={(_, data) => !data.open && closeDialog(d.id)}>
      <DialogSurface className="dialog" style={{ maxWidth: '720px' }}>
        <DialogBody>
          <DialogTitle>{t('publish.component.title')}</DialogTitle>
          <DialogContent>
            <div className="dlg-stack">
              <p className="t-cap">{t(can.length ? 'publish.component.lead' : 'publish.component.none')}</p>
              {can.length > 0 && (
                <div className="cgrid pub-components">
                  {can.map(c => (
                    <button key={c.id} type="button" className="ctile" onClick={() => { closeDialog(d.id); openPublish('component', c.id); }}>
                      <ComponentPicture c={c} />
                      <span className="nm ellipsis">{c.name}</span>
                      <span className="by ellipsis">{kindName(kindOf(c))}</span>
                    </button>
                  ))}
                </div>
              )}
            </div>
          </DialogContent>
          <DialogActions>
            <Button onClick={() => closeDialog(d.id)}>{t('button.cancel')}</Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}
