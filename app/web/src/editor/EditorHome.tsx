// The Editor's first page: every theme, to open and change, with what can be done with it in its menu,
// and new ones. The Editor is the app's second window (native.ts EDITOR); using themes is the library's.
import { useRestoreFocusTarget } from '@fluentui/react-components';
import { Add16Regular } from '@fluentui/react-icons';
import { t } from '../i18n';
import { ThemeCard, useThemeOrder } from '../library/LibraryPage';
import { importFlow, openDialog, useStore } from '../store';
import { Button } from '../ui/controls';

export function EditorHome() {
  const s = useStore();
  const restoreFocus = useRestoreFocusTarget();
  const themes = useThemeOrder();
  return (
    <main className="scroll">
      <div className="page">
        <div className="pagehead">
          <h1 className="t-title">{t('editor.themes')}</h1>
          <div className="actions">
            <Button {...restoreFocus} disabled={!!s.busy} onClick={() => importFlow()}>{t('library.import')}</Button>
            <Button variant="primary" icon={<Add16Regular />} onClick={() => openDialog({ kind: 'newTheme' })}>{t('library.new')}</Button>
          </div>
        </div>
        <div className="grid">
          {themes.map(theme => <ThemeCard key={theme.id} theme={theme} />)}
        </div>
      </div>
    </main>
  );
}
