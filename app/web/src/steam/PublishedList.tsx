// The Editor's 已发布 tab, in the Steam edition: the themes and components the account published to the Workshop, the
// last updated first, as Steam describes them now. From here a component is published (a theme is from its
// menu in the library, a project from its own page), an item is updated from what it was made from, what Steam says about it is changed without
// uploading it again, and it is deleted.
import { useEffect, useState } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Image24Regular, MoreHorizontal16Regular } from '@fluentui/react-icons';
import { t, tn, type Key } from '../i18n';
import { openDialog, openProject, openTheme, showLibrary, themeOf, useStore } from '../store';
import { Button, IconButton, Progress } from '../ui/controls';
import { date, exact } from './format';
import { OwnProblem } from './OwnProblem';
import type { OwnItem } from './publish';
import { askOwn, deleteFlow, openDetails, openInSteam, openPublish, useSteam } from './state';
import { tagLabel } from './tags';

export function PublishedList() {
  const { own } = useSteam();
  const { busy } = useStore();
  useEffect(() => askOwn(), []);
  if (own.error) return <OwnProblem />;
  if (!own.items) {
    return <div className="pub-wait" role="status"><Progress value={null} label={t('publish.connecting')} /><span className="t-cap">{t('publish.connecting')}</span></div>;
  }
  const component = <Button size={own.items.length ? 'sm' : 'md'} disabled={!!busy} onClick={() => openDialog({ kind: 'publishComponent' })}>{t('published.component')}</Button>;
  if (!own.items.length) {
    return (
      <div className="shelf-empty">
        <p>{t('published.empty')}</p>
        <div className="actions">
          <Button onClick={showLibrary}>{t('published.empty.themes')}</Button>
          {component}
        </div>
      </div>
    );
  }
  return (
    <>
      <div className="shelf-bar">
        <span className="t-cap num">{tn('published.count', own.items.length)}</span>
        <div className="actions">{component}</div>
      </div>
      <ul className="own-list" aria-label={t('editor.published')}>
        {own.items.map(i => <Row key={i.id} item={i} />)}
      </ul>
    </>
  );
}

function Row({ item: i }: { item: OwnItem }) {
  const { busy, lib } = useStore();
  const { deleting } = useSteam();
  const [failed, setFailed] = useState('');
  const theme = i.kind === 'theme' && i.source ? themeOf(i.source) : undefined;
  const source = theme ?? (i.kind === 'component' ? lib?.components.find(c => c.id === i.source) : undefined);
  // One upload, import or export at a time, and none of an item that is going.
  const off = !!busy || !!deleting[i.id];
  const title = i.title || source?.name || i.id;
  const facts = [
    i.kind === 'component' && tagLabel('Component'),
    t(i.visibility === 'unlisted' ? 'published.unlisted' : `publish.visibility.${i.visibility}` as Key),
    i.rating && tagLabel(i.rating),
    i.timeUpdated > 0 && t('published.updated', { date: date(i.timeUpdated) }),
  ].filter(Boolean).join(' · ');
  return (
    <li className="own-row" data-item={i.id} aria-busy={deleting[i.id] || undefined}>
      <span className="own-pic">
        {i.preview && failed !== i.preview
          ? <img src={i.preview} alt="" loading="lazy" decoding="async" draggable={false} referrerPolicy="no-referrer" onError={() => setFailed(i.preview)} />
          : <span className="dpic-none" aria-hidden="true"><Image24Regular /></span>}
      </span>
      <div className="own-text">
        <div className="own-name ellipsis" title={title}>{title}</div>
        <div className="t-cap ellipsis num">{facts}</div>
        <div className="t-cap3 ellipsis num">
          {tn('published.subscribers', i.subscriptions, { count: exact(i.subscriptions) }) + ' · ' + tn('published.liked', i.votesUp, { count: exact(i.votesUp) })}
        </div>
      </div>
      <div className="own-acts">
        {source
          ? <Button size="sm" disabled={off} onClick={() => openPublish(i.kind, source.id, i.id)}>{t('published.update')}</Button>
          : i.project ? <Button size="sm" disabled={off} onClick={() => openProject(i.project)}>{t('published.open_project')}</Button>
          : <span className="t-cap3 own-away">{t(i.kind === 'component' ? 'published.away_component' : 'published.away')}</span>}
        <Button size="sm" disabled={off} onClick={() => openDetails(i.id)}>{t('published.details')}</Button>
        <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
          <MenuTrigger disableButtonEnhancement>
            <IconButton size="sm" label={t('theme.more_named', { name: title })} tip={t('common.more')} icon={<MoreHorizontal16Regular />} />
          </MenuTrigger>
          <MenuPopover className="menu">
            <MenuList>
              {theme && <MenuItem onClick={() => openTheme(theme.id)}>{t('published.open_theme')}</MenuItem>}
              {theme && i.project && <MenuItem disabled={off} onClick={() => openProject(i.project)}>{t('published.open_project')}</MenuItem>}
              <MenuItem onClick={() => openInSteam('item', i.id)}>{t('discover.view_in_steam')}</MenuItem>
              <MenuDivider />
              <MenuItem disabled={off} onClick={() => deleteFlow(i)}>{t('published.delete')}</MenuItem>
            </MenuList>
          </MenuPopover>
        </Menu>
      </div>
    </li>
  );
}
