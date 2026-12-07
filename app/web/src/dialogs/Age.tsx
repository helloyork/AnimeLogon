// Asked before the discover page shows mature items: the date of birth. Only the answer, old enough
// or not, is kept, and only while the window is open (steam/state.ts `adult`). Someone who said they
// are not is not asked again until the app is started anew.
import { useState } from 'react';
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { t } from '../i18n';
import { closeDialog, type Dialog as DialogState } from '../store';
import { saidAge, useSteam } from '../steam/state';
import { isAtLeast } from '../steam/wall';
import { Button, Select } from '../ui/controls';

const ADULT = 18;

export function AgeDialog({ d }: { d: Extract<DialogState, { kind: 'age' }> }) {
  const { adult } = useSteam();
  const [born, setBorn] = useState<Record<Part, string>>({ year: '', month: '', day: '' });
  const close = () => closeDialog(d.id);
  const old = isAtLeast(ADULT, `${born.year}-${born.month}-${born.day}`, new Date());
  const go = () => {
    if (old === null) return;
    saidAge(old);
    if (old) close();
  };
  const refused = adult === false;
  return (
    <Dialog open onOpenChange={(_, data) => !data.open && close()}>
      <DialogSurface className="dialog" style={{ maxWidth: '440px' }}>
        <DialogBody>
          <DialogTitle>{t('age.title')}</DialogTitle>
          <DialogContent>
            {refused ? <p role="alert">{t('age.refused', { n: ADULT })}</p> : (
              <div className="dlg-stack">
                <p>{t('age.body', { n: ADULT })}</p>
                <div className="dlg-field" role="group" aria-labelledby="age-born">
                  <span className="dlg-label" id="age-born">{t('age.born')}</span>
                  <div className="age-parts">
                    {order().map(part => (
                      <Select key={part} label={t(`age.${part}`)} value={born[part]} onChange={v => setBorn({ ...born, [part]: v })}
                        options={[...(born[part] ? [] : [{ value: '', label: t(`age.${part}`) }]), ...choices(part, born)]} />
                    ))}
                  </div>
                  <p className="t-cap">{t('age.detail')}</p>
                </div>
              </div>
            )}
          </DialogContent>
          <DialogActions>
            {refused ? <Button variant="primary" onClick={close}>{t('button.ok')}</Button> : (
              <>
                <Button onClick={close}>{t('button.cancel')}</Button>
                <Button variant="primary" disabled={old === null} onClick={go}>{t('age.action')}</Button>
              </>
            )}
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}

type Part = 'year' | 'month' | 'day';

// The parts of a date as the page's language orders them.
function order(): Part[] {
  const parts = new Intl.DateTimeFormat(document.documentElement.lang || 'zh-CN').formatToParts(new Date()).map(p => p.type);
  return (['year', 'month', 'day'] as Part[]).sort((a, b) => parts.indexOf(a) - parts.indexOf(b));
}

function choices(part: Part, born: Record<Part, string>) {
  const now = new Date().getFullYear(), two = (n: number) => String(n).padStart(2, '0');
  if (part === 'year') return Array.from({ length: now - 1900 + 1 }, (_, i) => String(now - i)).map(v => ({ value: v, label: v }));
  const n = part === 'month' ? 12 : born.month ? new Date(+born.year || 2000, +born.month, 0).getDate() : 31;
  return Array.from({ length: n }, (_, i) => ({ value: two(i + 1), label: String(i + 1) }));
}
