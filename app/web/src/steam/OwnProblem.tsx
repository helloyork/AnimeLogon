// What the account published could not be read: why, and it is asked for again by itself once Steam can
// be used. Shown in place of the Editor's list of it and of the publish dialog's form.
import { useEffect, useRef } from 'react';
import { ArrowClockwise16Regular } from '@fluentui/react-icons';
import { t } from '../i18n';
import { Button } from '../ui/controls';
import { SteamProblem } from './DiscoverPage';
import { askOwn, askStatus, steamReady, useSteam } from './state';

export function OwnProblem() {
  const { own, status } = useSteam();
  const ready = steamReady(status);
  useEffect(() => {
    askStatus();
    const timer = window.setInterval(askStatus, 5000);
    return () => window.clearInterval(timer);
  }, []);
  const wasReady = useRef(ready);
  useEffect(() => {
    if (ready && !wasReady.current) askOwn();
    wasReady.current = ready;
  }, [ready]);
  if (status && !ready) return <SteamProblem status={status} />;
  return (
    <div className="pub-wait" role="status">
      <p className="t-cap selectable">{t('publish.list_failed', { why: own.error?.message || own.error?.code || '' })}</p>
      <Button icon={<ArrowClockwise16Regular />} disabled={own.asking} onClick={askOwn}>{t('discover.retry')}</Button>
    </div>
  );
}
