// The Editor before a project is open: what a new one can be made of, and those opened before, the last
// first. In the Steam edition, beside them, what the account published to the Workshop. Themes are the first
// window's (library/LibraryPage.tsx), from where a project is made of one.
import { useEffect, useId, useState, type ReactNode } from 'react';
import { Document20Regular, FolderOpen16Regular, Image20Regular, Image24Regular, Video20Regular } from '@fluentui/react-icons';
import { t } from '../i18n';
import { ORIGIN } from '../native';
import { PublishedList } from '../steam/PublishedList';
import { setEditorTab, useSteam } from '../steam/state';
import { askRecent, choosesFolder, mainMonitor, newProject, openProject, setChoosesFolder, useStore } from '../store';
import type { RecentProject } from '../types';
import { Button, cx, Select } from '../ui/controls';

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
  const { recent, busy } = useStore();
  const [choose, setChoose] = useState(choosesFolder);
  useEffect(() => askRecent(), []);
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
      <p className="t-cap projects-note">{t('projects.from_theme')}</p>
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

// A project opened before: how it looked when it was left, its name and where it is.
function ProjectCard({ project: p, off }: { project: RecentProject; off: boolean }) {
  useStore();
  const [failed, setFailed] = useState('');
  const m = mainMonitor();
  return (
    <article className="tcard" style={{ '--arw': String(m.width), '--arh': String(m.height) } as React.CSSProperties}>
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
    </article>
  );
}
