// What the heading of both pages with a stage has: undo and redo, and the lock-screen preview.
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { ArrowRedo16Regular, ArrowUndo16Regular, ChevronDown12Regular, Play16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { edit } from '../preview';
import { setState } from '../store';
import { Button, IconButton } from '../ui/controls';

const RATIOS = [[16, 9], [16, 10], [21, 9], [32, 9], [4, 3]];

// `of` is what is undone: the open theme, or the project it is the theme of.
export function UndoRedo({ of }: { of: { canUndo: boolean; canRedo: boolean } }) {
  return (
    <>
      <IconButton size="sm" label={tr('edit.undo')} tip={tr('edit.undo.tip')} icon={<ArrowUndo16Regular />} disabled={!of.canUndo} onClick={() => edit('undo')} />
      <IconButton size="sm" label={tr('edit.redo')} tip={tr('edit.redo.tip')} icon={<ArrowRedo16Regular />} disabled={!of.canRedo} onClick={() => edit('redo')} />
    </>
  );
}

// The lock screen at this display's shape; the menu shows it at others.
export function LockPreviewButton({ theme }: { theme: string }) {
  return (
    <div className="split">
      <Button size="sm" icon={<Play16Regular />} aria-label={tr('theme.lock_preview')} title={tr('theme.lock_preview')}
        onClick={() => setState({ lock: { theme } })}><span className="word">{tr('theme.lock_preview')}</span></Button>
      <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
        <MenuTrigger disableButtonEnhancement>
          <IconButton size="sm" variant="secondary" label={tr('theme.preview_ratio.label')} icon={<ChevronDown12Regular />} />
        </MenuTrigger>
        <MenuPopover className="menu">
          <MenuList>
            {RATIOS.map(([a, b]) => (
              <MenuItem key={a + ':' + b} onClick={() => setState({ lock: { theme, ratio: a / b } })}>{tr('theme.preview_ratio', { ratio: `${a}:${b}` })}</MenuItem>
            ))}
          </MenuList>
        </MenuPopover>
      </Menu>
    </div>
  );
}
