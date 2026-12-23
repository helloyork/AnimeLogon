import { Component, useEffect, useState, type ReactNode } from 'react';
import { FluentProvider, Toast, Toaster, ToastFooter, ToastTitle, useId, useToastController } from '@fluentui/react-components';
import { Dialogs } from './dialogs/Dialogs';
import { EditorHome } from './editor/EditorHome';
import { ProjectPage } from './editor/ProjectPage';
import { ThemePage } from './editor/ThemePage';
import { WindowButtons, WindowTitle } from './frame';
import { LibraryPage } from './library/LibraryPage';
import { RotationPage } from './library/RotationPage';
import { LockPreview } from './lock/LockPreview';
import { SettingsPage } from './settings/SettingsPage';
import { DiscoverElsewhere } from './steam/DiscoverElsewhere';
import { DiscoverPage } from './steam/DiscoverPage';
import { inLanguage } from './steam/language';
import { FeedPage } from './feed/FeedPage';
import { ComponentsPage } from './components/ComponentsPage';
import { SetupPage } from './setup/SetupPage';
import { EDITOR, send } from './native';
import { askPresets, takeDroppedPresets } from './editor/ownpresets';
import { currentLang, t, type Key } from './i18n';
import { closeNotice, goBack, onToast, openLink, setTab, useStore, type Tab } from './store';
import { darkTheme, lightTheme, useDark } from './theme';
import { Button, cx, IconButton, Progress } from './ui/controls';
import { Dismiss12Regular, Settings20Regular } from '@fluentui/react-icons';
import { UacShield } from './icons';

// Something on the page failed to draw: say so and offer to start the page again, rather than
// leave the window empty.
class Fallback extends Component<{ children: ReactNode }, { failed: string | null }> {
  state = { failed: null as string | null };
  static getDerivedStateFromError(e: unknown) {
    return { failed: String((e as Error)?.message ?? e) };
  }
  render() {
    if (!this.state.failed) return this.props.children;
    return (
      <div className="fallback">
        <h1 className="t-h">{t('app.error.title')}</h1>
        <p className="t-cap selectable">{this.state.failed}</p>
        <Button variant="primary" onClick={() => location.reload()}>{t('app.error.reload')}</Button>
      </div>
    );
  }
}

export function App() {
  const dark = useDark();
  const s = useStore();
  useBack();
  useEffect(() => {
    if (!EDITOR) return;
    askPresets();
    return takeDroppedPresets();
  }, []);
  return (
    <FluentProvider theme={dark ? darkTheme : lightTheme}>
      <div className="app">
        <AppBar />
        <Fallback>{s.setup ? <SetupPage /> : !s.lib ? null : <Page />}</Fallback>
      </div>
      <Toasts />
      <Dialogs />
      {s.lock && <LockPreview key={s.lock.theme + '/' + (s.lock.ratio || 0)} theme={s.lock.theme} ratio={s.lock.ratio} />}
    </FluentProvider>
  );
}

// What is on this computer, from the left: the library, the Feed page, where the components' data is
// filled in, and the component library.
const PAGES: [Tab, Key][] = [['mine', 'nav.library'], ['feed', 'nav.feed'], ['components', 'nav.components']];

function PageButton({ tab, name }: { tab: Tab; name: Key }) {
  const s = useStore();
  return (
    <button type="button" className={cx(s.tab === tab && 'on')} aria-current={s.tab === tab ? 'page' : undefined} onClick={() => setTab(tab)}>
      {/* Locked by an administrator, the Feed page opens only once an administrator approves. */}
      {tab === 'feed' && s.env.feedLocked && !s.env.elevated && <UacShield />}
      {t(name)}
    </button>
  );
}

// The app bar stays over every page. It is also the window's title bar, so it is there from the start
// and stays when a page fails to draw. At its end: what is being done in the background, then 发现 (the
// Steam Workshop in the Steam edition), the settings and the window's buttons. The setup wizard has no
// pages to go to, and the Editor has only its own.
function AppBar() {
  const s = useStore();
  if (EDITOR) {
    return (
      <header className="topbar">
        <WindowTitle />
        <BusyBar />
        <WindowButtons overLock={!!s.lock} />
      </header>
    );
  }
  return (
    <header className="topbar">
      <WindowTitle />
      {!s.setup && (
        <nav className="nav" aria-label={t('nav.label')}>
          {PAGES.map(([tab, name]) => <PageButton key={tab} tab={tab} name={name} />)}
        </nav>
      )}
      <div className="bar-end">
        <BusyBar />
        {/* A newer version is out: its setup program, downloaded in the browser from where the check
            found it answering just now; with no such place, the settings' About, which says so. */}
        {!s.setup && s.env.update.state === 'newer' && (
          <Button size="sm" variant="primary" className="update"
            onClick={() => (s.env.update.link ? openLink('update') : setTab('settings'))}>
            {t('update.available', { version: s.env.update.version })}
          </Button>
        )}
        {/* What discover.json has the title bar say, such as that the Steam edition is out: the native side
            decides when it shows (app/src/updates.h). */}
        {!s.setup && s.env.notice && (
          <div className="bar-notice">
            <Button size="sm" variant={s.env.notice.primary ? 'primary' : 'secondary'} onClick={() => openLink('notice')}>
              <span className="ellipsis">{inLanguage(s.env.notice.text, currentLang())}</span>
            </Button>
            {s.env.notice.closeDays > 0 && (
              <IconButton size="sm" label={t(s.env.notice.closeDays === 1 ? 'notice.close_today' : 'notice.close')} icon={<Dismiss12Regular />} onClick={closeNotice} />
            )}
          </div>
        )}
        {!s.setup && (
          <nav className="nav" aria-label={t('nav.discover')}><PageButton tab="discover" name="nav.discover" /></nav>
        )}
        {!s.setup && (
          <IconButton className={cx('gear', s.tab === 'settings' && 'on')} label={t('nav.settings')} icon={<Settings20Regular />}
            aria-current={s.tab === 'settings' ? 'page' : undefined} onClick={() => setTab('settings')} />
        )}
      </div>
      <WindowButtons overLock={!!s.lock} />
    </header>
  );
}

// Alt+Left and the mouse's back button go back (store.ts goBack), as in Windows' own apps.
function useBack() {
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if ((e.altKey && e.key === 'ArrowLeft') || e.key === 'BrowserBack') {
        e.preventDefault();
        goBack();
      }
    };
    // The back button is button 3; taken on its press too, so that nothing else acts on it.
    const press = (e: MouseEvent) => { if (e.button === 3) e.preventDefault(); };
    const release = (e: MouseEvent) => {
      if (e.button !== 3) return;
      e.preventDefault();
      goBack();
    };
    document.addEventListener('keydown', key);
    document.addEventListener('mousedown', press);
    document.addEventListener('mouseup', release);
    return () => {
      document.removeEventListener('keydown', key);
      document.removeEventListener('mousedown', press);
      document.removeEventListener('mouseup', release);
    };
  }, []);
}

// The page under the app bar.
function pageOf(s: ReturnType<typeof useStore>) {
  if (s.tab === 'discover') return s.env.steam ? 'discover' : 'elsewhere';
  if (s.tab === 'settings') return 'settings';
  if (s.tab === 'feed') return 'feed';
  if (s.tab === 'components') return 'components';
  if (s.tab === 'mine' && s.view === 'rotation') return 'rotation';
  return s.tab === 'mine' && s.view === 'theme' && !!s.open ? 'theme' : 'library';
}

// The Editor has two: a project's, afresh for each, and before one is open its list of them.
function Page() {
  const s = useStore();
  const page = pageOf(s);
  if (EDITOR) return s.project && s.open?.id === s.project.id ? <ProjectPage key={s.project.id} /> : <EditorHome />;
  return page === 'discover' ? <DiscoverPage /> : page === 'elsewhere' ? <DiscoverElsewhere /> : page === 'settings' ? <SettingsPage /> : page === 'feed' ? <FeedPage /> : page === 'components' ? <ComponentsPage /> : page === 'theme' ? <ThemePage />
    : page === 'rotation' ? <RotationPage /> : <LibraryPage />;
}

// An import, an export or an upload to the Workshop under way, with Cancel where it can be. An export does not say how far it is, so its bar
// only moves (a percent below 0).
function BusyBar() {
  const { busy } = useStore();
  if (!busy) return null;
  const known = busy.percent >= 0;
  return (
    <div className="busy" role="status">
      <span className="t-cap ellipsis">{busy.label}</span>
      <Progress value={known ? busy.percent : null} label={busy.label} />
      {known && <span className="t-cap num">{busy.percent}%</span>}
      {busy.cancellable && <Button size="sm" onClick={() => send('cancelImport')}>{t('button.cancel')}</Button>}
    </div>
  );
}

// Over the library, above the rotation's bar at the window's foot (56 px); in the Editor above the timeline, whose keys
// and curves what they say is often about. How high that is is measured as one is shown.
let toastSeq = 0;
function Toasts() {
  const s = useStore();
  const docked = !EDITOR && !s.setup && !!s.lib && pageOf(s) === 'library';
  const [timeline, setTimeline] = useState(0);
  const toasterId = useId('toaster');
  const { dispatchToast, dismissToast } = useToastController(toasterId);
  useEffect(
    () =>
      // One with a button, under its text, stays longer and while the pointer is over it; the
      // button closes it.
      onToast((text, action) => {
        const toastId = action ? `toast-${++toastSeq}` : undefined;
        setTimeline(document.querySelector('.timeline')?.getBoundingClientRect().height ?? 0);
        dispatchToast(
          <Toast className="toast">
            <ToastTitle>{text}</ToastTitle>
            {action && (
              <ToastFooter>
                <button type="button" className="link" onClick={() => { send(action.op, action.args); if (toastId) dismissToast(toastId); }}>{action.label}</button>
              </ToastFooter>
            )}
          </Toast>,
          { timeout: action ? 8000 : 3000, pauseOnHover: !!action, toastId },
        );
      }),
    [dispatchToast, dismissToast],
  );
  return <Toaster toasterId={toasterId} position="bottom" offset={{ vertical: docked ? 80 : timeline + 24 }} />;
}
