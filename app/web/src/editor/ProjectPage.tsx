// The Editor with a project open, in three columns: everything that is drawn (LayerList.tsx), the stage under
// the tools that work on it, and what is selected. Changes save themselves; undo and redo go through the
// project's own steps. Building it puts its theme in the library, in place of the one built before.
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { ArrowLeft16Regular, Cursor16Regular, MoreHorizontal16Regular } from '@fluentui/react-icons';
import { useEffect } from 'react';
import { t as tr } from '../i18n';
import { buildProject, closeProject, goBack, renameProject, useStore, writeProject } from '../store';
import { Button, Crumbs, cx, IconButton } from '../ui/controls';
import { AddPanel } from './AddPanel';
import { Canvas } from './Canvas';
import { Edge, FoldButton, useColumns } from './columns';
import { Inspector } from './Inspector';
import { useKeys } from './keys';
import { LayerList } from './LayerList';
import { LockPreviewButton, UndoRedo } from './tools';

export function ProjectPage() {
  const s = useStore();
  const p = s.project!, busy = !!s.busy;
  const columns = useColumns();
  useKeys();
  // What is to be added is listed in the right column: folded, it comes back.
  useEffect(() => {
    if (s.adding && columns.columns.right.folded) columns.fold('right', false);
  }, [s.adding]);
  return (
    <div className="themepage">
      <header className="subhead" data-own-keys>
        <IconButton size="sm" label={tr('nav.back')} tip={tr('nav.back.tip')} icon={<ArrowLeft16Regular />} onClick={goBack} />
        <Crumbs label={tr('project.page')} items={[{ label: tr('editor.projects'), go: closeProject }, { label: p.name }]} />
        <div className="tools">
          <UndoRedo of={p} />
          <span className="vsep" />
          <LockPreviewButton theme={p.id} />
          {/* One build, import or export at a time: not offered while the busy bar is up. */}
          <Button size="sm" variant="primary" shield disabled={busy} title={tr(p.built ? 'project.build.again' : 'project.build.first')} onClick={buildProject}>{tr('project.build')}</Button>
          <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" label={tr('common.more')} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu">
              <MenuList>
                <MenuItem disabled={busy} onClick={writeProject}>{tr('project.write')}</MenuItem>
                <MenuItem onClick={renameProject}>{tr('theme.rename')}</MenuItem>
                <MenuItem onClick={closeProject}>{tr('project.close')}</MenuItem>
              </MenuList>
            </MenuPopover>
          </Menu>
        </div>
      </header>
      <div className={cx('project', columns.className)} style={columns.style}>
        <LayerList />
        <div className="middle">
          <Edge side="left" of={columns} />
          {/* What the pointer does on the stage: one tool is chosen at a time, and what it can be set to goes
              after them. */}
          <div className="toolstrip" data-own-keys>
            <FoldButton side="left" of={columns} />
            <div className="tools" role="toolbar" aria-label={tr('tools.label')}>
              <Button size="sm" variant="primary" icon={<Cursor16Regular />} aria-pressed title={tr('tools.select.tip')} aria-label={tr('tools.select')}>
                <span className="word">{tr('tools.select')}</span>
              </Button>
            </div>
            <FoldButton side="right" of={columns} />
          </div>
          <Canvas />
          <Edge side="right" of={columns} />
        </div>
        {s.adding ? <AddPanel /> : <Inspector />}
      </div>
    </div>
  );
}
