// The Editor before a project is open: what a new one can be made of, those opened before, the last first, and
// the examples installed with the program. In the Steam edition, beside them, what the account published to the
// Workshop. Themes are the first window's (library/LibraryPage.tsx), from where a project is made of one.
import { useEffect, useId, useMemo, useState, type CSSProperties, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { BookOpen16Regular, Document20Regular, FolderOpen16Regular, Image20Regular, Image24Regular, MoreHorizontal16Regular, Video20Regular } from '@fluentui/react-icons';
import { t } from '../i18n';
import { ORIGIN } from '../native';
import { PublishedList } from '../steam/PublishedList';
import { setEditorTab, useSteam } from '../steam/state';
import { askRecent, choosesFolder, copyText, mainMonitor, newFromExample, newProject, openLink, openProject, removeRecent, renameRecent, setChoosesFolder, showRecent, useStore } from '../store';
import type { Example, RecentProject } from '../types';
import { Button, cx, IconButton, Select } from '../ui/controls';

const TABS = ['projects', 'published'] as const;

export function EditorHome() {
  const s = useStore();
  const { editorTab } = useSteam();
  const tab = s.env.steam ? editorTab : 'projects';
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
                    const other = name === 'projects' ? 'published' : 'projects';
                    setEditorTab(other);
                    document.getElementById('ed-tab-' + other)?.focus();
                  }}>
                  {t(`editor.${name}`)}
                </button>
              ))}
            </div>
          ) : <h1 className="t-title">{t('editor.projects')}</h1>}
          {tab === 'projects' && (
            <div className="actions">
              <Button icon={<BookOpen16Regular />} onClick={() => openLink('tutorials')}>{t('editor.tutorials')}</Button>
              <Button icon={<FolderOpen16Regular />} disabled={!!s.busy} onClick={() => openProject()}>{t('projects.open')}</Button>
            </div>
          )}
        </div>
        {s.env.steam ? (
          <div role="tabpanel" id={'ed-panel-' + tab} aria-labelledby={'ed-tab-' + tab}>
            {tab === 'published' ? <PublishedList /> : <Projects />}
          </div>
        ) : <Projects />}
      </div>
    </main>
  );
}

function Projects() {
  const { recent, busy, env } = useStore();
  const [choose, setChoose] = useState(choosesFolder);
  // Again when the person comes back to the window: a folder may have been moved or deleted meanwhile.
  useEffect(() => {
    askRecent();
    window.addEventListener('focus', askRecent);
    return () => window.removeEventListener('focus', askRecent);
  }, []);
  const off = !!busy;
  return (
    <>
      <div className="sechead first">
        <h2 className="t-h">{t('projects.new')}</h2>
        <div className="new-where">
          <label className="t-cap" htmlFor="new-where">{t('projects.where')}</label>
          <Select id="new-where" size="sm" label={t('projects.where')} value={choose ? 'choose' : 'documents'}
            options={[{ value: 'documents', label: t('projects.where.documents') }, { value: 'choose', label: t('projects.where.choose') }]}
            onChange={v => { setChoosesFolder(v === 'choose'); setChoose(v === 'choose'); }} />
        </div>
      </div>
      <div className="new-tiles">
        <New icon={<Image20Regular />} name={t('projects.new.picture')} detail={t('projects.new.picture.detail')} off={off} onChoose={() => newProject('picture')} />
        <New icon={<Video20Regular />} name={t('projects.new.video')} detail={t('projects.new.video.detail')} off={off} onChoose={() => newProject('video')} />
        <New icon={<Document20Regular />} name={t('projects.new.empty')} detail={t('projects.new.empty.detail')} off={off} onChoose={() => newProject('empty')} />
      </div>
      {recent && recent.length > 0 && (
        <>
          <div className="sechead"><h2 className="t-h">{t('projects.recent')}</h2></div>
          <div className="grid">{recent.map(p => <ProjectCard key={p.folder} project={p} off={off} />)}</div>
        </>
      )}
      {env.examples.length > 0 && (
        <>
          <div className="sechead"><h2 className="t-h">{t('projects.examples')}</h2></div>
          <div className="grid">{env.examples.map(e => <ExampleCard key={e.id} example={e} off={off} />)}</div>
        </>
      )}
    </>
  );
}

function New({ icon, name, detail, off, onChoose }: { icon: ReactNode; name: string; detail: string; off: boolean; onChoose: () => void }) {
  const id = useId();
  return (
    <button type="button" className="kind" disabled={off} aria-labelledby={id + 'n'} aria-describedby={id + 'd'} onClick={onChoose}>
      <span className="kind-icon" aria-hidden="true">{icon}</span>
      <span className="kind-text">
        <span className="kind-name" id={id + 'n'}>{name}</span>
        <span className="t-cap" id={id + 'd'}>{detail}</span>
      </span>
    </button>
  );
}

// An example, and whose photograph it is made of. Pressed, it becomes a new project.
function ExampleCard({ example: e, off }: { example: Example; off: boolean }) {
  const m = mainMonitor(), name = t(`example.${e.id}`);
  return (
    <article className="tcard" style={{ '--arw': String(m.width), '--arh': String(m.height) } as CSSProperties}>
      <button type="button" className="hit" disabled={off} aria-label={t('projects.new_from_example', { name })} onClick={() => newFromExample(e.id)}>
        <div className="thumb"><img src={`${ORIGIN}example/${e.id}.jpg`} alt="" draggable={false} /></div>
        <div className="meta">
          <div className="nm ellipsis">{name}</div>
          <div className="t-cap3 ellipsis">{e.photographer}</div>
        </div>
      </button>
    </article>
  );
}

// A project opened before: how it looked when it was left, its name and where it is. What is done with it is in
// its menu, under the button over its picture or at the pointer, pressed with its right button.
function ProjectCard({ project: p, off }: { project: RecentProject; off: boolean }) {
  useStore();
  const [failed, setFailed] = useState('');
  const [menu, setMenu] = useState(false);
  const [at, setAt] = useState<{ x: number; y: number } | null>(null);  // where the pointer asked for the menu; null for the button
  const target = useMemo(() => (at ? { getBoundingClientRect: () => new DOMRect(at.x, at.y, 0, 0) } : undefined), [at]);
  const m = mainMonitor();
  return (
    <article className={cx('tcard', menu && 'menu')} style={{ '--arw': String(m.width), '--arh': String(m.height) } as CSSProperties}
      onContextMenu={e => { e.preventDefault(); setAt({ x: e.clientX, y: e.clientY }); setMenu(true); }}>
      <button type="button" className="hit" disabled={off} aria-label={t('projects.open_named', { name: p.name })} onClick={() => openProject(p.folder)}>
        <div className="thumb">
          {p.picture && failed !== p.picture ? <img src={ORIGIN + p.picture} alt="" draggable={false} onError={() => setFailed(p.picture)} />
            : <span className="thumb-none" aria-hidden="true"><Image24Regular /></span>}
        </div>
        <div className="meta">
          <div className="nm ellipsis">{p.name}</div>
          <div className="t-cap3 ellipsis" title={p.folder}>{p.folder}</div>
        </div>
      </button>
      <div className="over">
        <div className={cx('hov', menu && 'shown')}>
          <Menu open={menu} onOpenChange={(_, d) => { if (d.open) setAt(null); setMenu(d.open); }}
            positioning={target ? { target, position: 'below', align: 'start', offset: 2 } : { position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" variant="secondary" label={t('theme.more_named', { name: p.name })} tip={t('common.more')} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu">
              <MenuList>
                <MenuItem disabled={off} onClick={() => openProject(p.folder)}>{t('projects.menu.open')}</MenuItem>
                <MenuItem onClick={() => renameRecent(p)}>{t('theme.rename')}</MenuItem>
                <MenuDivider />
                <MenuItem onClick={() => showRecent(p)}>{t('projects.menu.show')}</MenuItem>
                <MenuItem onClick={() => copyText(p.folder)}>{t('projects.menu.copy_path')}</MenuItem>
                <MenuDivider />
                <MenuItem onClick={() => removeRecent(p)}>{t('projects.menu.remove')}</MenuItem>
              </MenuList>
            </MenuPopover>
          </Menu>
        </div>
      </div>
    </article>
  );
}
