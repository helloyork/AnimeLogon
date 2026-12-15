// The Editor with a project open: the tools that work on the stage across the top; under them everything that
// is drawn (LayerList.tsx) on the left, the stage in the middle, and what is selected on the right, all the way
// down; and under the list and the stage, the timeline (Timeline.tsx). Changes save themselves;
// undo and redo go through the project's own steps. Building it puts its theme in the library, in place of the
// one built before; in the Steam edition it is published from here, without that.
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger, Tooltip } from '@fluentui/react-components';
import { ArrowLeft16Regular, MoreHorizontal16Regular } from '@fluentui/react-icons';
import { useEffect } from 'react';
import { t as tr } from '../i18n';
import { buildProject, closeProject, goBack, openDialog, openLink, publishProject, renameProject, useStore, writeProject } from '../store';
import { Button, Crumbs, cx, IconButton } from '../ui/controls';
import { AddPanel } from './AddPanel';
import { StageTools } from './BoneView';
import { Canvas } from './Canvas';
import { Edge, PanelButtons, useColumns, useDock } from './columns';
import { setPanels } from './commands';
import { EffectBrowser } from './EffectBrowser';
import { openExposed, useExposed } from './exposed';
import { ExposedList } from './ExposedList';
import { ExposedPreview } from './ExposedPreview';
import { ExposedView } from './ExposedView';
import { Inspector } from './Inspector';
import { useKeys } from './keys';
import { LayerList } from './LayerList';
import { keyOf } from './shortcuts';
import { Timeline } from './Timeline';
import { LockPreviewButton, UndoRedo } from './tools';
// What each change is called, for undo and redo to say.
import './steps';

// While nobody could install a scene, a project whose theme has one is not published, and the button says so.
function PublishButton() {
  const { project, env, busy } = useStore();
  const scene = env.scenes ? '' : project!.asScene;
  if (!scene) return <Button size="sm" disabled={!!busy} onClick={publishProject}>{tr('project.publish')}</Button>;
  return (
    <Tooltip content={tr(scene === 'moves' ? 'project.publish.moves' : 'project.publish.scene')} relationship="description" withArrow={false}>
      <Button size="sm" aria-disabled>{tr('project.publish')}</Button>
    </Tooltip>
  );
}

export function ProjectPage() {
  const s = useStore();
  const p = s.project!, busy = !!s.busy;
  const columns = useColumns(), dock = useDock();
  useKeys();
  // What the theme leaves to whoever uses it, open in place of the list of layers, the timeline and the panel beside
  // the stage; closed with another project.
  const exposing = useExposed().open && !!p.scene;
  useEffect(() => () => openExposed(false), [p.id]);
  const timed = !!p.scene && !exposing;
  // The panels' keys fold them as they are now.
  useEffect(() => {
    setPanels({
      left: () => columns.fold('left', !columns.columns.left.folded),
      bottom: () => timed && dock.fold(!dock.dock.folded),
      right: () => columns.fold('right', !columns.columns.right.folded),
    });
    return () => setPanels(null);
  });
  // What is to be added is listed in the right column: folded, it comes back.
  useEffect(() => {
    if ((s.adding || s.browsing) && columns.columns.right.folded) columns.fold('right', false);
  }, [s.adding, s.browsing]);
  return (
    <div className="themepage">
      <header className="subhead" data-own-keys>
        <IconButton size="sm" label={tr('nav.back')} tip={tr('nav.back.tip')} icon={<ArrowLeft16Regular />} onClick={goBack} />
        <Crumbs label={tr('project.page')} items={[{ label: tr('editor.projects'), go: closeProject }, { label: p.name }]} />
        <div className="tools">
          <UndoRedo of={p} />
          <span className="vsep" />
          <LockPreviewButton theme={p.id} />
          {s.env.steam && <PublishButton />}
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
                <MenuItem secondaryContent={keyOf('help')} onClick={() => openDialog({ kind: 'shortcuts' })}>{tr('shortcuts.title')}</MenuItem>
                <MenuItem onClick={() => openLink('tutorials')}>{tr('editor.tutorials')}</MenuItem>
                <MenuItem onClick={closeProject}>{tr('project.close')}</MenuItem>
              </MenuList>
            </MenuPopover>
          </Menu>
        </div>
      </header>
      <div className={cx('project', columns.className, dock.dock.folded && 'time-folded', exposing && 'exposing')} style={{ ...columns.style, ...dock.style }}>
        {/* What the pointer does on the stage: one tool is chosen at a time, and what it can be set to goes
            after them. */}
        <div className="toolstrip" data-own-keys>
          <StageTools />
          <PanelButtons of={columns} dock={dock} timed={timed} />
        </div>
        {exposing ? <ExposedList /> : <LayerList />}
        <div className="middle">
          <Canvas />
        </div>
        <Timeline of={dock} />
        {exposing && <ExposedPreview />}
        {s.adding ? <AddPanel /> : s.browsing ? <EffectBrowser /> : exposing ? <ExposedView /> : <Inspector />}
        <Edge side="left" of={columns} />
        <Edge side="right" of={columns} />
      </div>
    </div>
  );
}
