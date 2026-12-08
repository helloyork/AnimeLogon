// The Editor's first page: every theme, to open and change, with what can be done with it in its menu,
// and new ones; in the Steam edition, beside them, what the account published to the Workshop. The Editor
// is the app's second window (native.ts EDITOR); using themes is the library's.
import { useRestoreFocusTarget } from '@fluentui/react-components';
import { Add16Regular } from '@fluentui/react-icons';
import { t } from '../i18n';
import { ThemeCard, useThemeOrder } from '../library/LibraryPage';
import { PublishedList } from '../steam/PublishedList';
import { setEditorTab, useSteam } from '../steam/state';
import { importFlow, openDialog, useStore } from '../store';
import { Button, cx } from '../ui/controls';

const TABS = ['themes', 'published'] as const;

export function EditorHome() {
  const s = useStore();
  const { editorTab } = useSteam();
  const restoreFocus = useRestoreFocusTarget();
  const themes = useThemeOrder();
  const tab = s.env.steam ? editorTab : 'themes';
  const grid = (
    <div className="grid">
      {themes.map(theme => <ThemeCard key={theme.id} theme={theme} />)}
    </div>
  );
  return (
    <main className="scroll">
      <div className="page">
        <div className="pagehead">
          {s.env.steam ? (
            <div className="subtabs" role="tablist" aria-label={t('editor.sections')}>
              {TABS.map(name => (
                <button key={name} type="button" role="tab" id={'ed-tab-' + name} aria-selected={tab === name} aria-controls={'ed-panel-' + name}
                  tabIndex={tab === name ? 0 : -1} className={cx(tab === name && 'on')} onClick={() => setEditorTab(name)}
                  onKeyDown={e => {
                    if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return;
                    e.preventDefault();
                    const other = name === 'themes' ? 'published' : 'themes';
                    setEditorTab(other);
                    document.getElementById('ed-tab-' + other)?.focus();
                  }}>
                  {t(`editor.${name}`)}
                </button>
              ))}
            </div>
          ) : <h1 className="t-title">{t('editor.themes')}</h1>}
          <div className="actions">
            <Button {...restoreFocus} disabled={!!s.busy} onClick={() => importFlow()}>{t('library.import')}</Button>
            <Button variant="primary" icon={<Add16Regular />} onClick={() => openDialog({ kind: 'newTheme' })}>{t('library.new')}</Button>
          </div>
        </div>
        {s.env.steam ? (
          <div role="tabpanel" id={'ed-panel-' + tab} aria-labelledby={'ed-tab-' + tab}>
            {tab === 'published' ? <PublishedList /> : grid}
          </div>
        ) : grid}
      </div>
    </main>
  );
}
