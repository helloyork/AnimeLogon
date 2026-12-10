// 发现 in a version without Steam, which has no Workshop to show: Create a wallpaper, and where
// AnimeLogon is on Steam. The native side reads discover.json in the repository the first time the
// page is shown (app/src/updates.h DiscoverCheck) and answers with discoverState; with a page in
// Steam's store, the page offers it, and the native side opens only the link it checked itself.
import { useEffect, useSyncExternalStore } from 'react';
import { t } from '../i18n';
import { listen, send } from '../native';
import { openEditor, openLink } from '../store';
import { Button } from '../ui/controls';

// Whether discover.json has been read this run (or could not be), and whether it named a store page.
interface Elsewhere {
  read: boolean;
  store: boolean;
}

let state: Elsewhere = { read: false, store: false };
const watchers = new Set<() => void>();
const subscribe = (watch: () => void) => {
  watchers.add(watch);
  return () => watchers.delete(watch);
};

listen(m => {
  const message = m as unknown as { type: string; store?: string };
  if (message.type !== 'discoverState') return;
  state = { read: true, store: !!message.store };
  watchers.forEach(watch => watch());
});

export function DiscoverElsewhere() {
  const s = useSyncExternalStore(subscribe, () => state);
  // Asked once a run: the native side keeps its answer and says it again.
  useEffect(() => send('discover'), []);
  return (
    <main className="discover">
      <div className="disc-head alone">
        <CreateWallpaper />
      </div>
      {/* Nothing while it is read: a line that would change a moment later says nothing. */}
      {s.read && (
        <div className="disc-state" role="status">
          {s.store ? (
            <>
              <h2 className="t-h">{t('discover.on_steam')}</h2>
              <div className="disc-state-acts">
                <Button onClick={() => openLink('store')}>{t('discover.open_store')}</Button>
              </div>
            </>
          ) : (
            <p className="disc-note">{t('discover.steam_only')}</p>
          )}
        </div>
      )}
    </main>
  );
}

// Opens the Editor, where a wallpaper is made; on the Discover page in both editions.
export function CreateWallpaper() {
  return <Button size="sm" variant="primary" className="disc-create" onClick={() => openEditor()}>{t('discover.create')}</Button>;
}
