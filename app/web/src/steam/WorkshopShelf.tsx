// The theme library's 创意工坊 tab, and the component library's list of the same name: the Workshop's
// themes or components the person subscribes to, each as it is on this computer. Not installed yet, an item is chosen with its box and installed with any others chosen
// on one administrator's approval; installed, it is a theme like any other, which a click puts on
// the logon screen. An update, once Steam has downloaded it, is installed the same way and takes
// the old version's place; an item no longer subscribed to stays a theme until it is deleted. An installed
// component opens its details instead, like the others in its library.
import { useEffect, useState, type CSSProperties } from 'react';
import { Menu, MenuDivider, MenuItem, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { ArrowClockwise16Regular, Checkmark12Filled, Image24Regular, MoreHorizontal16Regular, Warning16Regular } from '@fluentui/react-icons';
import { ComponentPicture } from '../components/shared';
import { t, tn, type Key } from '../i18n';
import { ThemeMenuItems, ThemePicture } from '../library/LibraryPage';
import { applyFlow, openTheme, perMonitor, shapeOf, themeOf, usedOn, useStore } from '../store';
import { Button, cx, IconButton } from '../ui/controls';
import { percent } from './format';
import type { Kind } from './publish';
import { askShelf, browse, installFlow, openInSteam, setPicked, togglePick, useSteam, type ShelfItem } from './state';
import { ratingBadge } from './tags';

const installable = (i: ShelfItem) => i.state === 'notInstalled' || i.state === 'update';

// `open` and `onOpen` are the component library's: the component whose details are shown.
export function WorkshopShelf({ kind, query = '', open, onOpen }: { kind: Kind; query?: string; open?: string | null; onOpen?: (component: string | null) => void }) {
  const s = useSteam();
  useEffect(() => askShelf(), []);
  const shelf = s.shelf;
  if (!shelf) return <p className="t-cap shelf-note" role="status">{t('shelf.loading')}</p>;
  const items = shelf.items.filter(i => i.kind === kind);
  const words = query.trim().toLocaleLowerCase();
  const shown = words ? items.filter(i => i.title.toLocaleLowerCase().includes(words)) : items;
  const can = shown.filter(installable);
  const picked = s.picked.filter(id => can.some(i => i.id === id));
  const allPicked = can.length > 0 && can.every(i => picked.includes(i.id));
  const confirm = () => installFlow(shown.filter(i => picked.includes(i.id)));

  return (
    <section className="shelf" aria-label={t('library.tab.workshop')}>
      {shelf.source === 'folders' && (
        <div className="notice" role="status">
          <Warning16Regular />
          <span>{t('shelf.offline')}</span>
          <Button size="sm" icon={<ArrowClockwise16Regular />} onClick={askShelf}>{t('discover.retry')}</Button>
        </div>
      )}
      {items.length === 0 ? (
        <div className="shelf-empty">
          <p>{t(kind === 'component' ? 'shelf.empty_components' : 'shelf.empty')}</p>
          <Button onClick={() => browse(kind)}>{t('shelf.browse')}</Button>
        </div>
      ) : (
        <>
          <div className="shelf-bar">
            <span className="t-cap num">{tn('shelf.count', items.filter(i => i.subscribed).length) + (can.length ? ' · ' + tn('shelf.ready', can.length) : '')}</span>
            <div className="actions">
              {can.length > 0 && (
                <Button size="sm" onClick={() => setPicked(allPicked ? [] : can.map(i => i.id))}>{t(allPicked ? 'shelf.pick_none' : 'shelf.pick_all')}</Button>
              )}
              <Button size="sm" variant="primary" shield disabled={!picked.length} onClick={confirm}>
                {picked.length > 1 ? t('shelf.install_n', { n: picked.length }) : t('shelf.install')}
              </Button>
            </div>
          </div>
          {!shown.length ? <p className="complib-empty">{t('complib.none_found', { q: query.trim() })}</p>
            : kind === 'component' ? (
              <div className="cgrid">
                {shown.map(i => (
                  <ComponentCard key={i.id} item={i} picked={picked.includes(i.id)} on={!!i.component && open === i.component}
                    show={() => onOpen?.(open === i.component ? null : i.component)} />
                ))}
              </div>
            ) : (
              <div className="grid">
                {shown.map(i => <ShelfCard key={i.id} item={i} picked={picked.includes(i.id)} />)}
              </div>
            )}
        </>
      )}
    </section>
  );
}

// The words under an item's name: what it is on this computer.
function stateText(i: ShelfItem, progress?: { done: number; total: number }) {
  if (i.state === 'downloading') return progress && progress.total ? t('shelf.state.downloading_percent', { percent: percent(progress.done, progress.total) }) : t('shelf.state.downloading');
  return t(`shelf.state.${i.state}` as Key);
}

// A component's: its picture from Steam until it is installed, then as its library shows it.
function ComponentCard({ item: i, picked, on, show }: { item: ShelfItem; picked: boolean; on: boolean; show: () => void }) {
  const { lib } = useStore();
  const steam = useSteam();
  const component = i.component ? lib?.components.find(c => c.id === i.component) : undefined;
  const words = stateText(i, steam.progress[i.id] ?? i.progress);
  const title = i.title || component?.name || i.id;
  const badge = ratingBadge(i.rating);
  const body = (
    <>
      {component ? <ComponentPicture c={component} /> : (
        <span className="cpic">
          {i.preview ? <img className="cover" src={i.preview} alt="" loading="lazy" decoding="async" draggable={false} referrerPolicy="no-referrer" />
            : <span className="dpic-none" aria-hidden="true"><Image24Regular /></span>}
          {badge && <span className="dbadge">{badge}</span>}
        </span>
      )}
      <span className="nm ellipsis">{title}</span>
      <span className={cx('by', i.problem ? 'shelf-problem' : 'ellipsis')}>{i.problem ? `${words} · ${i.problem}` : words}</span>
    </>
  );
  return (
    <div className="ccell" data-item={i.id}>
      {component ? <button type="button" className={cx('ctile', on && 'on')} aria-pressed={on} onClick={show}>{body}</button>
        : installable(i) ? <button type="button" className={cx('ctile', picked && 'on')} role="checkbox" aria-checked={picked} onClick={() => togglePick(i.id)}>{body}</button>
        : <div className="ctile still">{body}</div>}
      {installable(i) && (component ? (
        <button type="button" className={cx('shelf-pick', picked && 'on')} role="checkbox" aria-checked={picked}
          aria-label={t('shelf.pick_update', { name: title })} onClick={() => togglePick(i.id)}>
          {picked && <Checkmark12Filled />}
        </button>
      ) : <span className={cx('shelf-pick', picked && 'on')} aria-hidden="true">{picked && <Checkmark12Filled />}</span>)}
    </div>
  );
}

function ShelfCard({ item: i, picked }: { item: ShelfItem; picked: boolean }) {
  useStore();  // the library's themes, which installed items are
  const steam = useSteam();
  const [hover, setHover] = useState(false);
  const [menuOpen, setMenuOpen] = useState(false);
  const theme = i.theme ? themeOf(i.theme) : undefined;
  const used = theme ? usedOn(theme.id) : [];
  const progress = steam.progress[i.id] ?? i.progress;
  const shape = (theme ? shapeOf(theme.id) : shapeOf('')) as { width: number; height: number };
  const vars = { '--arw': String(shape.width), '--arh': String(shape.height) } as CSSProperties;
  const words = stateText(i, progress);
  const picture = theme ? (
    <ThemePicture t={theme} width={480} playing={hover} />
  ) : i.preview ? (
    <img src={i.preview} alt="" loading="lazy" decoding="async" draggable={false} referrerPolicy="no-referrer" />
  ) : (
    <span className="dpic-none" aria-hidden="true"><Image24Regular /></span>
  );
  // Not for everyone: said on the picture, as on the discover page.
  const badge = ratingBadge(i.rating) && <span className="dbadge">{ratingBadge(i.rating)}</span>;
  const meta = (
    <div className="meta">
      <div className="nm ellipsis">{i.title || theme?.name || i.id}</div>
      <div className={cx('t-cap3 ellipsis', i.problem && 'shelf-problem')} title={i.problem || undefined}>
        {i.problem ? `${words} · ${i.problem}` : words}
      </div>
    </div>
  );
  return (
    <article className={cx('tcard', used.length > 0 && 'use', picked && 'picked')} data-item={i.id} style={vars}
      onPointerEnter={() => setHover(true)} onPointerLeave={() => setHover(false)}>
      {theme ? (
        // Installed: a theme like the others, put on the logon screen by a click.
        <button type="button" className="hit" aria-pressed={used.length > 0}
          onClick={() => { if (used.length && !perMonitor()) return; applyFlow(theme.id); }}>
          <div className="thumb">{picture}{badge}</div>
          {meta}
        </button>
      ) : installable(i) ? (
        // Not installed: a click chooses it, to install with the others chosen.
        <button type="button" className="hit" role="checkbox" aria-checked={picked} onClick={() => togglePick(i.id)}>
          <div className="thumb">{picture}{badge}</div>
          {meta}
        </button>
      ) : (
        <div className="hit still">
          <div className="thumb">{picture}{badge}</div>
          {meta}
        </div>
      )}
      {installable(i) && (
        <div className="over top">
          {theme ? (
            <button type="button" className={cx('shelf-pick', picked && 'on')} role="checkbox" aria-checked={picked}
              aria-label={t('shelf.pick_update', { name: i.title || theme.name })} onClick={() => togglePick(i.id)}>
              {picked && <Checkmark12Filled />}
            </button>
          ) : (
            <span className={cx('shelf-pick', picked && 'on')} aria-hidden="true">{picked && <Checkmark12Filled />}</span>
          )}
        </div>
      )}
      {theme && (
        <div className="over">
          <div className={cx('hov', menuOpen && 'shown')}>
            <Button size="sm" onClick={() => openTheme(theme.id)}>{t('theme.customize')}</Button>
            <Menu open={menuOpen} onOpenChange={(_, d) => setMenuOpen(d.open)} positioning={{ position: 'below', align: 'end', offset: 4 }}>
              <MenuTrigger disableButtonEnhancement>
                <IconButton size="sm" variant="secondary" label={t('theme.more_named', { name: theme.name })} tip={t('common.more')} icon={<MoreHorizontal16Regular />} />
              </MenuTrigger>
              <MenuPopover className="menu">
                <ThemeMenuItems theme={theme} extra={<>
                  <MenuDivider />
                  <MenuItem onClick={() => openInSteam('item', i.id)}>{t('discover.view_in_steam')}</MenuItem>
                </>} />
              </MenuPopover>
            </Menu>
          </div>
        </div>
      )}
    </article>
  );
}
