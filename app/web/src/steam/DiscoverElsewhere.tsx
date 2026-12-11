// 发现 in a version without Steam, which has no Workshop to show: Create a wallpaper, and in the
// middle of the page one line with an optional button, both read from discover.json in the repository
// the first time the page is shown (app/src/updates.h DiscoverCheck) and sent as discoverState, each
// in every language it is written in; the page shows the one in its own. The link itself stays on
// the native side, which opens only what it checked itself.
import { useEffect, useSyncExternalStore } from 'react';
import { currentLang, t } from '../i18n';
import { listen, send } from '../native';
import { openEditor, openLink } from '../store';
import { Button } from '../ui/controls';
import { inLanguage } from './language';

// What discover.json said this run, once it has been read (or could not be).
interface Said {
  read: boolean;
  text: Record<string, string>;    // the line by language tag; "" is one written for every language
  button: Record<string, string>;  // the button's label, the same way
  link: boolean;                   // whether there is a button
  steam: boolean;                  // whether it opens Steam's store
}

let said: Said = { read: false, text: {}, button: {}, link: false, steam: false };
const watchers = new Set<() => void>();
const subscribe = (watch: () => void) => {
  watchers.add(watch);
  return () => watchers.delete(watch);
};

const lines = (v: unknown): Record<string, string> => {
  const out: Record<string, string> = {};
  if (v && typeof v === 'object') for (const [k, s] of Object.entries(v)) if (typeof s === 'string' && s) out[k] = s;
  return out;
};

listen(m => {
  const message = m as unknown as { type: string; text?: unknown; button?: unknown; link?: boolean; steam?: boolean };
  if (message.type !== 'discoverState') return;
  said = { read: true, text: lines(message.text), button: lines(message.button), link: !!message.link, steam: !!message.link && !!message.steam };
  watchers.forEach(watch => watch());
});

export function DiscoverElsewhere() {
  const s = useSyncExternalStore(subscribe, () => said);
  // Asked once a run: the native side keeps its answer and says it again.
  useEffect(() => send('discover'), []);
  // Without a line of its own, what the page said before discover.json could say anything.
  const line = inLanguage(s.text, currentLang()) ?? t(s.steam ? 'discover.on_steam' : 'discover.steam_only');
  const label = inLanguage(s.button, currentLang()) ?? t(s.steam ? 'discover.open_store' : 'discover.open_link');
  return (
    <main className="discover">
      <div className="disc-head alone">
        <CreateWallpaper />
      </div>
      {/* Nothing while it is read: a line that would change a moment later says nothing. */}
      {s.read && (
        <div className="disc-else" role="status">
          <div className="disc-words">
            <div className="disc-say">
              <p className="disc-line">{line}</p>
              {s.steam && <p className="disc-by">{t('discover.by_steam')}</p>}
            </div>
            {s.link && <Button onClick={() => openLink('discover')}>{label}</Button>}
          </div>
        </div>
      )}
    </main>
  );
}

// Opens the Editor, where a wallpaper is made; on the Discover page in both editions.
export function CreateWallpaper() {
  return <Button size="sm" variant="primary" className="disc-create" onClick={() => openEditor()}>{t('editor.create')}</Button>;
}
