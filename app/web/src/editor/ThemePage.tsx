// An installed theme's own page, under the library in the first window: a line saying which theme it is with
// the tools for it, the lock screen on the left and the panel on the right, which starts with the theme's
// outline. Changes save themselves; undo and redo go back and forth through them.
import { Menu, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { ArrowCounterclockwise16Regular, ArrowLeft16Regular, MoreHorizontal16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { ThemeMenuItems } from '../library/LibraryPage';
import { applyFlow, byOthers, goBack, leaveTheme, resetFlow, themeOf, usedOn, useStore } from '../store';
import { Button, Crumbs, IconButton } from '../ui/controls';
import { AddPanel } from './AddPanel';
import { Canvas } from './Canvas';
import { Inspector } from './Inspector';
import { useKeys } from './keys';
import { LockPreviewButton, UndoRedo } from './tools';

export function ThemePage() {
  const s = useStore();
  const t = s.open!;
  const entry = themeOf(t.id);
  const used = usedOn(t.id);
  const others = !!entry && byOthers(entry);
  useKeys();
  return (
    <div className="themepage">
      <header className="subhead" data-own-keys>
        {/* Back up to the library, as Windows' own pages go back; Alt+Left and the mouse's back button do the same. */}
        <IconButton size="sm" label={tr('nav.back')} tip={tr('nav.back.tip')} icon={<ArrowLeft16Regular />} onClick={goBack} />
        <Crumbs label={tr('theme.page')} items={[{ label: tr('nav.library'), go: leaveTheme }, { label: t.name }]} />
        {others && t.author && <span className="by t-cap3 ellipsis">{tr('inspector.by', { author: t.author })}</span>}
        <div className="tools">
          {/* Someone else's theme, changed: back to how they made it. Of any other it is in the menu. */}
          {others && t.modifications > 0 && (
            <>
              <Button size="sm" variant="ghost" className="restore" icon={<ArrowCounterclockwise16Regular />} title={tr('theme.restore.tip')} aria-label={tr('theme.restore')}
                onClick={() => resetFlow(t.id)}><span className="word">{tr('theme.restore')}</span></Button>
              <span className="vsep" />
            </>
          )}
          <UndoRedo of={t} />
          <span className="vsep" />
          {/* In use already: said by the button that would apply it, which then does nothing. */}
          {used.length ? <Button size="sm" disabled>{tr('theme.in_use')}</Button>
            : <Button size="sm" variant="primary" onClick={() => applyFlow(t.id)}>{tr('theme.apply')}</Button>}
          <LockPreviewButton theme={t.id} />
          {entry && (
            <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
              <MenuTrigger disableButtonEnhancement>
                <IconButton size="sm" label={tr('common.more')} icon={<MoreHorizontal16Regular />} />
              </MenuTrigger>
              <MenuPopover className="menu">
                <ThemeMenuItems theme={entry} onPage />
              </MenuPopover>
            </Menu>
          )}
        </div>
      </header>
      <div className="editor">
        <Canvas />
        {s.adding ? <AddPanel /> : <Inspector />}
      </div>
    </div>
  );
}
