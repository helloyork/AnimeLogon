// The theme library: the theme in use, large, then every theme. A click on a theme puts it in use.
// The rotation's bar stays at the foot of the window, under the page that scrolls.
// What is done with an installed theme is here, in its menu, and on its own page (editor/ThemePage.tsx); an
// author's projects are the Editor's (editor/EditorHome.tsx).
// The favourites come first, as they were when the page was entered: marking a theme there does not
// move its card from under the pointer, until a card is dragged. Within the favourites and within the rest, the
// cards are dragged into the order the person wants (arranging.tsx).
import { Fragment, useEffect, useState, type CSSProperties, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuItemCheckbox, MenuList, MenuPopover, MenuTrigger, useRestoreFocusTarget } from '@fluentui/react-components';
import { Edit16Regular, Heart16Filled, Heart16Regular, MoreHorizontal16Regular, Play16Regular, Warning16Regular } from '@fluentui/react-icons';
import { UacShield } from '../icons';
import { MOST_PIECES, MovingFrames, SceneFrames, ScenePiece, useFetched, usePieceSlots, WallpaperVideo } from '../media';
import { layerUrl, ORIGIN, send, thumbUrl } from '../native';
import type { Covers } from '../covers';
import { LayerPicture } from '../glass';
import { motion, type Levels } from '../preview';
import {
  addToList,
  addToRotation,
  applyFlow,
  byOthers,
  canRotate,
  copyFlow,
  deleteFlow,
  displayName,
  getState,
  importFlow,
  inRotation,
  isFavorite,
  kindName,
  listName,
  openEditor,
  openTheme,
  perMonitor,
  placeOf,
  removeFromList,
  removeFromRotation,
  renameFlow,
  creditFlow,
  resetFlow,
  screenTheme,
  setFavorite,
  setState,
  shapeOf,
  switchOn,
  themeOf,
  usedOn,
  useStore,
} from '../store';
import { list, t as tr } from '../i18n';
import type { ThemeEntry } from '../types';
import { Button, cx, IconButton } from '../ui/controls';
import { useArranging, type Arranging } from './arranging';
import { RotationBar } from './RotationBar';
import { openPublish, setLibraryTab, useSteam } from '../steam/state';
import { WorkshopShelf } from '../steam/WorkshopShelf';

const shapeVars = (id: string) => {
  const s = shapeOf(id);
  return { '--arw': String(s.width), '--arh': String(s.height) } as CSSProperties;
};

const moving = (t: ThemeEntry) => t.wallpaperKind === 'video' || (t.wallpaperKind === 'scene' && !t.sceneStatic);

// Every theme, the favourites as they were when the library was entered first. The page is mounted
// anew each time it is entered (App.tsx), so the favourites are read as it mounts, and again as cards are moved.
function ThemeGrid() {
  const { themes } = useStore().lib!;
  const now = () => getState().lib?.settings.favorites ?? [];
  const [favorites, setFavorites] = useState(now);
  const groups = [themes.filter(t => favorites.includes(t.id)), themes.filter(t => !favorites.includes(t.id))];
  const arranging = useArranging(groups.map(g => g.map(t => t.id)), () => setFavorites(now()));
  return (
    <div ref={arranging.grid} className={cx('grid', arranging.arranging && 'arranging')}>
      {groups.flat().map(t => <ThemeCard key={t.id} theme={t} arranging={arranging} />)}
    </div>
  );
}

export function LibraryPage() {
  const s = useStore();
  const restoreFocus = useRestoreFocusTarget();
  const others = list(s.env.others.filter(o => o.on).map(o => o.name));
  return (
    <>
      <main className="scroll">
        <div className="page">
          <div className="pagehead">
            <h1 className="t-title">{tr('library.title')}</h1>
            <div className="actions">
              <Button variant="ghost" onClick={() => openEditor()}>{tr('editor.create')}</Button>
              {/* Asks what to import first; the administrator's approval comes after that choice. The
                  focus comes back here when the question is closed. One import runs at a time: not
                  offered while one does (the busy bar is up). */}
              <Button {...restoreFocus} disabled={!!s.busy} onClick={() => importFlow()}>{tr('library.import')}</Button>
            </div>
          </div>
          {!s.env.installed && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{tr('library.not_installed')}</span>
            </div>
          )}
          {s.env.installed && !s.env.on && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{others ? tr('library.off_others', { names: others }) : tr('library.off')}</span>
              <Button size="sm" shield onClick={switchOn}>{tr('library.turn_on')}</Button>
            </div>
          )}
          {s.env.installed && s.env.on && others && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{tr('library.both_on', { names: others })}</span>
              <Button size="sm" shield onClick={() => send('switch', { on: true })}>{tr('library.turn_off_others', { names: others })}</Button>
            </div>
          )}
          {s.env.installed && s.env.library.away && (
            <div className="notice" role="status">
              <Warning16Regular />
              <span>{tr('library.away', { dir: s.env.library.dir })}</span>
            </div>
          )}
          {perMonitor() ? <Screens /> : <Current />}
          {s.env.steam ? <WithWorkshop /> : (
            <>
              <div className="sechead">
                <h2 className="t-h">{tr('library.mine')}</h2>
              </div>
              <ThemeGrid />
            </>
          )}
        </div>
      </main>
      <RotationBar />
    </>
  );
}

// In the Steam edition the themes share the section with the Workshop's items subscribed to:
// two tabs, the themes first.
function WithWorkshop() {
  const steam = useSteam();
  const tabs: ['themes' | 'workshop', string][] = [['themes', tr('library.mine')], ['workshop', tr('library.tab.workshop')]];
  return (
    <>
      <div className="sechead">
        <div className="subtabs" role="tablist" aria-label={tr('library.sections')}>
          {tabs.map(([tab, name]) => (
            <button key={tab} type="button" role="tab" id={'lib-tab-' + tab} aria-selected={steam.libraryTab === tab} aria-controls={'lib-panel-' + tab}
              tabIndex={steam.libraryTab === tab ? 0 : -1} className={cx(steam.libraryTab === tab && 'on')} onClick={() => setLibraryTab(tab)}
              onKeyDown={e => {
                if (e.key !== 'ArrowLeft' && e.key !== 'ArrowRight') return;
                e.preventDefault();
                const other = tab === 'themes' ? 'workshop' : 'themes';
                setLibraryTab(other);
                document.getElementById('lib-tab-' + other)?.focus();
              }}>
              {name}
            </button>
          ))}
        </div>
      </div>
      <div role="tabpanel" id={'lib-panel-' + steam.libraryTab} aria-labelledby={'lib-tab-' + steam.libraryTab}>
        {steam.libraryTab === 'workshop' ? <WorkshopShelf kind="theme" /> : <ThemeGrid />}
      </div>
    </>
  );
}

// The panels of a theme `asked` names (moving/<theme>.json), once known, and what covers them (covers.tsx):
// `&moving=1` those that move -- a spectrum, or a CSS animation and the like -- and `&blending=1` those that
// blend with the wallpaper (blend.ts); none where it names none. `asked` comes back with them, for the
// pictures that leave them out. Asked again as the theme or the minute changes.
interface MovingPanels { panels: string[]; covers?: Covers; pieces?: number; levels?: Levels; asked: string }
const NO_PANELS: MovingPanels = { panels: [], asked: '' };
function useMovingPanels(id: string, revision: number, tick: number, width: number, asked: string) {
  const [moving, setMoving] = useState(NO_PANELS);
  useEffect(() => {
    if (!asked) return setMoving(NO_PANELS);
    let alive = true;
    const take = (m: MovingPanels) => {
      if (alive) setMoving(old => (JSON.stringify(old) === JSON.stringify(m) ? old : m));
    };
    fetch(`${ORIGIN}moving/${id}.json?w=${width}${asked}&r=${revision}.${tick}`, { cache: 'no-store' })
      .then(r => r.json())
      .then((m: MovingPanels) => take({ ...m, asked }), () => take({ panels: [], asked }));
    return () => { alive = false; };
  }, [id, revision, tick, width, asked]);
  return moving;
}

// What the shown picture is made of: the still, then over it the wallpaper playing and the
// components drawn alone, when the wallpaper moves and motion is wanted. `framed` (the theme in use,
// large): where motion is wanted, the panels that move are left out of those pictures and drawn from
// frames over them, as the theme page and the lock screen draw them; and over a wallpaper playing, large
// or not, those that blend with it. Where the wallpaper is in pieces for components to lie between, those on each
// level are under the piece that comes next (media.tsx ScenePiece), and the still stays until the pieces are there.
export function ThemePicture({ t, width, playing, framed = false }: { t: ThemeEntry; width: number; playing: boolean; framed?: boolean }) {
  const s = useStore();
  const play = playing && motion() && moving(t);
  const wanted = playing && motion() && s.lib!.settings.components ? (framed ? '&moving=1' : '') + (play ? '&blending=1' : '') : '';
  const { panels, covers, asked, pieces = 0, levels = {} } = useMovingPanels(t.id, t.revision, s.tick, width, wanted);
  const without = panels.length ? asked : '';
  const slots = usePieceSlots();
  const split = pieces > 0 && (play || panels.length > 0);
  // The still under it all, through shared memory where it is large (media.tsx): the theme in use is shown 1280
  // wide, a picture of several megabytes.
  const still = useFetched(thumbUrl(t.id, t.revision, width, s.tick) + (split ? '' : without));
  const [up, setUp] = useState(false);
  useEffect(() => () => setUp(false), [t.id, split]);
  // Not drawn while the lock-screen preview covers the page.
  const shown = panels.length > 0 && !s.lock;
  const levelOf = (panel: string) => levels[panel.slice(0, panel.lastIndexOf('.'))] ?? 0;
  const frames = (p: string) => <MovingFrames key={p} theme={t.id} part={p} query={`w=${width}&library=1`} cover={covers?.[p.slice(0, p.lastIndexOf('.'))]} />;
  if (split)
    return (
      <>
        <img src={still} alt="" draggable={false} />
        {/* A plugin's still: its program is not started for a picture here. */}
        <SceneFrames theme={t.id} width={width} moving={play} still={false} slots={slots} onFrame={() => setUp(true)} refresh={t.revision} paused={!!s.lock}
          query={t.wallpaperKind === 'plugin' ? () => '&still=1' : undefined} />
        {Array.from({ length: MOST_PIECES + 1 }, (_, level) => (
          <Fragment key={level}>
            <div className="live-panels" aria-hidden="true" style={up ? undefined : { visibility: 'hidden' }}>
              {Object.values(levels).includes(level) && <LayerPicture url={`${layerUrl(t.id, t.revision, width, s.tick)}${without}&level=${level}`} />}
              {shown && panels.filter(p => levelOf(p) === level).map(frames)}
            </div>
            {level < MOST_PIECES && <ScenePiece slots={slots} n={level} />}
          </Fragment>
        ))}
      </>
    );
  return (
    <>
      <img src={still} alt="" draggable={false} />
      {play && t.wallpaperKind === 'video' && <WallpaperVideo key={t.wallpaperRef} wallpaper={t.wallpaperRef} fit={t.fit} focus={t.focus} brightness={t.brightness} blur={t.blur} crossfade={t.crossfade} />}
      {play && t.wallpaperKind === 'scene' && (!wanted || asked) && <SceneFrames theme={t.id} width={width} moving />}
      {/* The components alone, with their glass under them over the wallpaper playing (glass.tsx). */}
      {play && s.lib!.settings.components && asked.includes('blending') && <LayerPicture url={layerUrl(t.id, t.revision, width, s.tick) + without} />}
      {shown && (
        <div className="live-panels" aria-hidden="true">
          {panels.map(frames)}
        </div>
      )}
    </>
  );
}

function Current() {
  const s = useStore();
  const t = themeOf(s.lib!.current);
  if (!t) return null;
  const meta = s.lib!.wallpapers.find(w => w.id === t.wallpaperRef)?.meta;
  const showComponents = s.lib!.settings.components;
  const rotating = s.lib!.settings.rotation.on;
  return (
    <section className="hero" aria-label={tr('library.current')}>
      <div className="shot" style={shapeVars(t.id)}>
        <ThemePicture t={t} width={1280} playing framed />
      </div>
      <div className="info">
        <span className="t-cap3">{tr(rotating ? 'library.current_rotating' : 'library.current')}</span>
        <h2 className="name ellipsis">{t.name}</h2>
        <dl className="facts">
          <dt>{tr('library.fact.wallpaper')}</dt>
          <dd>
            <div className="ellipsis">{t.wallpaper}</div>
            {meta && <div className="t-cap ellipsis num">{meta}</div>}
          </dd>
          <dt>{tr('library.fact.components')}</dt>
          <dd className="ellipsis">{showComponents ? t.summary : tr('library.fact.components_off')}</dd>
          {t.author && !t.builtIn && (
            <>
              <dt>{tr('library.fact.author')}</dt>
              <dd className="ellipsis">{t.author}</dd>
            </>
          )}
          {(t.credit.name || t.credit.workshop) && !t.builtIn && (
            <>
              <dt>{tr('library.fact.credit')}</dt>
              <dd>
                {t.credit.name && <div className="ellipsis" title={t.credit.name}>{t.credit.name}</div>}
                {t.credit.workshop && (
                  <button type="button" className="link t-cap num" onClick={() => send('link', { to: 'workshop', item: t.credit.workshop })}>
                    {tr('library.credit.workshop', { id: t.credit.workshop })}
                  </button>
                )}
              </dd>
            </>
          )}
        </dl>
        <div className="acts">
          <Button variant="primary" icon={<Edit16Regular />} onClick={() => openTheme(t.id)}>{tr('theme.customize')}</Button>
          <Button icon={<Play16Regular />} onClick={() => setState({ lock: { theme: t.id } })}>{tr('theme.lock_preview')}</Button>
          <FavoriteButton theme={t} />
        </div>
      </div>
    </section>
  );
}

// Marks the theme as a favourite or unmarks it; filled while it is one.
function FavoriteButton({ theme: t }: { theme: ThemeEntry }) {
  useStore();
  const on = isFavorite(t.id);
  const label = tr(on ? 'theme.unfavorite' : 'theme.favorite');
  return <IconButton variant="secondary" className={cx('favbtn', on && 'on')} label={label} icon={on ? <Heart16Filled /> : <Heart16Regular />} onClick={() => setFavorite(t.id, !on)} />;
}

// A picture fetched as useFetched fetches it: a display's, which may be a tall one, is large.
function FetchedPicture({ url }: { url: string }) {
  return <img src={useFetched(url)} alt="" draggable={false} />;
}

// A theme for each display: each display's picture, with the theme it shows.
function Screens() {
  const s = useStore();
  const showOn = (primary: boolean) => s.lib!.settings.componentDisplays === 'all' || primary;
  return (
    <section aria-label={tr('library.current')}>
      <div className="sechead first">
        <h2 className="t-h">{tr('library.current')}</h2>
      </div>
      <div className="screens">
        {s.env.monitors.map(m => {
          const t = themeOf(screenTheme(m.key));
          if (!t) return null;
          return (
            <figure key={m.key} className="screen">
              <button type="button" className="shot" style={{ '--arw': String(m.width), '--arh': String(m.height) } as CSSProperties}
                aria-label={tr('theme.customize_named', { name: t.name })} onClick={() => openTheme(t.id)}>
                <FetchedPicture url={thumbUrl(t.id, t.revision, 640, s.tick)} />
              </button>
              <figcaption>
                <span className="ellipsis">{t.name}</span>
                <span className="t-cap3 ellipsis">{displayName(m) + ' · ' + placeOf(m) + (showOn(m.primary) ? '' : ' · ' + tr('library.no_components'))}</span>
              </figcaption>
            </figure>
          );
        })}
      </div>
    </section>
  );
}

// Everything done with an installed theme: using it, then the theme itself and its files. `onPage`: on the
// theme's own page, whose toolbar has some of it and which is not about using it.
// What is done to the theme and its files (copying, renaming, credits, exporting, publishing, a project from
// it, resetting) is folded into one Edit submenu, the same in the library and on the theme's page.
// Copy, Rename and Delete carry the shield of an administrator's action; `hasIcons` keeps that
// column on every item, so all the names start at the same place. `extra` comes last.
export function ThemeMenuItems({ theme, onPage, extra }: { theme: ThemeEntry; onPage?: boolean; extra?: ReactNode }) {
  useStore();
  return (
    <MenuList hasIcons>
      {!onPage && <MenuItem onClick={() => openTheme(theme.id)}>{tr('theme.customize')}</MenuItem>}
      {!onPage && <MenuItem onClick={() => setState({ lock: { theme: theme.id } })}>{tr('theme.lock_preview')}</MenuItem>}
      {!onPage && <MenuItem onClick={() => setFavorite(theme.id, !isFavorite(theme.id))}>{tr(isFavorite(theme.id) ? 'theme.unfavorite' : 'theme.favorite')}</MenuItem>}
      {!onPage && <RotationItems theme={theme} />}
      {!onPage && <MenuDivider />}
      <Menu>
        <MenuTrigger disableButtonEnhancement>
          <MenuItem>{tr('theme.edit_menu')}</MenuItem>
        </MenuTrigger>
        <MenuPopover className="menu">
          <MenuList hasIcons>
            <ManageItems theme={theme} onPage={!!onPage} />
          </MenuList>
        </MenuPopover>
      </Menu>
      {!theme.builtIn && <MenuDivider />}
      {!theme.builtIn && <MenuItem icon={<UacShield />} onClick={() => deleteFlow(theme.id)}>{tr('theme.delete')}</MenuItem>}
      {extra}
    </MenuList>
  );
}

function ManageItems({ theme, onPage }: { theme: ThemeEntry; onPage: boolean }) {
  // One export or import at a time: not offered while the busy bar is up.
  const { busy, env, lib } = useStore();
  const others = byOthers(theme);
  // The preview (app/src/themepreview.h) is drawn as the lock screen draws the theme, which it cannot do
  // for a scene or a plugin's engine: offered, but not available, with the reason beside it.
  const noPreview = theme.wallpaperKind === 'scene' ? tr('theme.export_preview_scene')
    : theme.wallpaperKind === 'plugin' ? tr('theme.export_preview_plugin') : '';
  return (
    <>
      {/* A plugin's theme is the plugin's only one: not copied, and a package cannot carry a plugin. */}
      {!theme.plugin && <MenuItem icon={<UacShield />} onClick={() => copyFlow(theme.id)}>{tr('theme.copy')}</MenuItem>}
      {!theme.builtIn && <MenuItem icon={<UacShield />} onClick={() => renameFlow(theme.id)}>{tr('theme.rename')}</MenuItem>}
      {!theme.builtIn && <MenuItem icon={<UacShield />} onClick={() => creditFlow(theme.id)}>{tr('theme.credit')}</MenuItem>}
      {!theme.plugin && <MenuItem disabled={!!busy} onClick={() => send('export', { theme: theme.id })}>{tr('theme.export')}</MenuItem>}
      <MenuItem disabled={!!busy || !!noPreview} secondaryContent={noPreview || undefined}
        onClick={() => send('exportPreview', { theme: theme.id })}>{tr('theme.export_preview')}</MenuItem>
      {/* A theme of the person's own, in the Steam edition; one that came from elsewhere says so when asked. */}
      {env.steam && !theme.builtIn && !theme.plugin && (
        <MenuItem disabled={!!busy} onClick={() => openPublish('theme', theme.id)}>{tr('theme.publish')}</MenuItem>
      )}
      {/* In the Editor, where the project is the author's own copy: the theme stays as it is. */}
      {lib!.forProjects.includes(theme.id) && <MenuItem onClick={() => openEditor(theme.id)}>{tr('theme.to_project')}</MenuItem>}
      {/* On the page of someone else's theme the toolbar has it. */}
      {theme.modifications > 0 && !(onPage && others) && <MenuItem onClick={() => resetFlow(theme.id)}>{tr(others ? 'theme.restore' : 'theme.reset')}</MenuItem>}
    </>
  );
}

// The rotation in a theme's menu: added to the main list or taken from it; with time periods in force,
// a submenu of every list, each checked when it holds the theme. With nothing to move through the
// theme in use is the list already (store.ts listShown), so it is not offered there.
function RotationItems({ theme }: { theme: ThemeEntry }) {
  const s = useStore();
  const r = s.lib!.settings.rotation;
  if (r.periodsOn && r.periods.length) {
    const lists = [...r.periods.map((_, i) => i + 1), 0];
    const holds = (n: number) => (n === 0 ? r.themes : r.periods[n - 1].themes).includes(theme.id);
    return (
      <Menu checkedValues={{ lists: lists.filter(holds).map(String) }}
        onCheckedValueChange={(_, d) => {
          for (const n of lists) {
            const want = d.checkedItems.includes(String(n));
            if (want && !holds(n)) addToList(n, [theme.id]);
            else if (!want && holds(n)) removeFromList(n, theme.id);
          }
        }}>
        <MenuTrigger disableButtonEnhancement>
          <MenuItem>{tr('theme.rotation_lists')}</MenuItem>
        </MenuTrigger>
        <MenuPopover className="menu">
          <MenuList hasCheckmarks>
            {lists.map(n => <MenuItemCheckbox key={n} name="lists" value={String(n)}>{listName(n)}</MenuItemCheckbox>)}
          </MenuList>
        </MenuPopover>
      </Menu>
    );
  }
  if (inRotation(theme.id)) return <MenuItem onClick={() => removeFromRotation(theme.id)}>{tr('theme.rotation_remove')}</MenuItem>;
  if (!canRotate(r) && theme.id === s.lib!.current) return null;
  return <MenuItem onClick={() => addToRotation([theme.id])}>{tr('theme.rotation_add')}</MenuItem>;
}

// A theme: its picture and name are one button that puts it in use; Customize and its menu sit over
// the picture's corner, beside that button rather than inside it.
function ThemeCard({ theme: t, arranging }: { theme: ThemeEntry; arranging: Arranging }) {
  const [hover, setHover] = useState(false);
  const [menuOpen, setMenuOpen] = useState(false);
  const used = usedOn(t.id);
  const favorite = isFavorite(t.id);
  const { lifted, transform } = arranging.shift(t.id);
  // What it is, in a few words; that it is in use shows in its outline.
  const facts = [kindName(t.wallpaperKind), t.summary, t.author && !t.builtIn ? t.author : null].filter(Boolean).join(' · ');
  return (
    <article className={cx('tcard', used.length > 0 && 'use', menuOpen && 'menu', lifted && 'lifted')} data-theme={t.id}
      style={transform ? { ...shapeVars(t.id), transform } : shapeVars(t.id)}
      onPointerEnter={() => setHover(true)} onPointerLeave={() => setHover(false)}>
      <button type="button" className="hit" aria-pressed={used.length > 0} aria-keyshortcuts="Alt+ArrowLeft Alt+ArrowRight Alt+ArrowUp Alt+ArrowDown"
        onPointerDown={e => arranging.grab(e, t.id)} onKeyDown={e => arranging.key(e, t.id)}
        onClick={() => {
          if (!arranging.clicked()) return;
          // The theme in use is already applied; with a theme for each display, choosing it
          // again still asks which display to put it on.
          if (used.length && !perMonitor()) return;
          applyFlow(t.id);
        }}>
        <div className="thumb">
          <ThemePicture t={t} width={480} playing={hover} />
          {/* A favourite: a heart in the corner, where Customize and the menu cover it while the
              card is pointed at. */}
          {favorite && <span className="fav" role="img" aria-label={tr('theme.favorited')}><Heart16Filled /></span>}
        </div>
        <div className="meta">
          <div className="nm ellipsis">{t.name}</div>
          <div className="t-cap3 ellipsis">{facts}</div>
        </div>
      </button>
      <div className="over">
        <div className={cx('hov', menuOpen && 'shown')}>
          <Button size="sm" onClick={() => openTheme(t.id)}>{tr('theme.customize')}</Button>
          <Menu open={menuOpen} onOpenChange={(_, d) => setMenuOpen(d.open)} positioning={{ position: 'below', align: 'end', offset: 4 }}>
            <MenuTrigger disableButtonEnhancement>
              <IconButton size="sm" variant="secondary" label={tr('theme.more_named', { name: t.name })} tip={tr('common.more')} icon={<MoreHorizontal16Regular />} />
            </MenuTrigger>
            <MenuPopover className="menu">
              <ThemeMenuItems theme={t} />
            </MenuPopover>
          </Menu>
        </div>
      </div>
    </article>
  );
}
