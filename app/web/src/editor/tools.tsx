// What the heading of both pages with a stage has: undo and redo, and the lock-screen preview.
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { ArrowRedo16Regular, ArrowUndo16Regular, ChevronDown12Regular, Play16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { edit } from '../preview';
import { SHAPES } from '../ratio';
import { getState, setState, toast } from '../store';
import { Button, IconButton } from '../ui/controls';
import { withKey } from './shortcuts';

// Undo or redo, by the button or the keys. A project's steps have names (editor/steps.ts): what was taken back or made
// again is said, as a short notice.
export function undoRedo(which: 'undo' | 'redo') {
  const p = getState().project, named = p && getState().open?.id === p.id ? (which === 'undo' ? p.undoStep : p.redoStep) : '';
  const can = p && getState().open?.id === p.id ? (which === 'undo' ? p.canUndo : p.canRedo) : true;
  edit(which);
  if (can && named) toast(tr(which === 'undo' ? 'edit.undone' : 'edit.redone', { step: named }));
}

// `of` is what is undone: the open theme, or the project it is the theme of, whose steps have names.
export function UndoRedo({ of }: { of: { canUndo: boolean; canRedo: boolean; undoStep?: string; redoStep?: string } }) {
  return (
    <>
      <IconButton size="sm" label={tr('edit.undo')} tip={of.canUndo && of.undoStep ? tr('edit.undo.named', { step: of.undoStep }) : tr('edit.undo.tip')} icon={<ArrowUndo16Regular />} disabled={!of.canUndo} onClick={() => undoRedo('undo')} />
      <IconButton size="sm" label={tr('edit.redo')} tip={of.canRedo && of.redoStep ? tr('edit.redo.named', { step: of.redoStep }) : tr('edit.redo.tip')} icon={<ArrowRedo16Regular />} disabled={!of.canRedo} onClick={() => undoRedo('redo')} />
    </>
  );
}

// The lock screen at this display's shape; the menu shows it at others.
export function LockPreviewButton({ theme }: { theme: string }) {
  const project = getState().project?.id === theme;
  return (
    <div className="split">
      <Button size="sm" icon={<Play16Regular />} aria-label={tr('theme.lock_preview')} tip={project ? withKey(tr('theme.lock_preview'), 'preview') : tr('theme.lock_preview')}
        onClick={() => setState({ lock: { theme } })}><span className="word">{tr('theme.lock_preview')}</span></Button>
      <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
        <MenuTrigger disableButtonEnhancement>
          <IconButton size="sm" variant="secondary" label={tr('theme.preview_ratio.label')} icon={<ChevronDown12Regular />} />
        </MenuTrigger>
        <MenuPopover className="menu">
          <MenuList>
            {SHAPES.map(([a, b]) => (
              <MenuItem key={a + ':' + b} onClick={() => setState({ lock: { theme, ratio: a / b } })}>{tr('theme.preview_ratio', { ratio: `${a}:${b}` })}</MenuItem>
            ))}
          </MenuList>
        </MenuPopover>
      </Menu>
    </div>
  );
}
