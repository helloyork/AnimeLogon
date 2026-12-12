// The wallpaper's fields in the panel beside the stage: how it fills the display, how bright and sharp it
// is, and what a scene, a plugin or a web page lets the person set of it.
import type { ReactNode } from 'react';
import { ArrowClockwise16Regular, Checkmark12Filled, ChevronRight12Regular, Image16Regular, Warning16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { ORIGIN, send } from '../native';
import { clearValues, edit } from '../preview';
import { openDialog, select, useStore } from '../store';
import type { Setting, WallpaperHealth } from '../types';
import { Button, cx, ResetButton } from '../ui/controls';
import { ChoiceField, NumberField, Prop, SettingField, ToggleField, writer } from './fields';
import { FocusField, hasFocus } from './FocusMark';
import { settingView } from './scenewords';
import { OpenRow, Says } from './sections';
import { PluginSoundOff } from './sound';

// Another wallpaper in its place, and the theme's own again.
export function ChangeWallpaper() {
  const t = useStore().open!;
  // A plugin's theme keeps its plugin (app/src/library.h PluginOf).
  if (t.plugin) return null;
  return (
    <span className="wpchange">
      {t.wallpaper.modified && <ResetButton label={tr('inspector.wallpaper.reset')} onClick={() => edit('wallpaper', { ref: t.ownWallpaper })} />}
      <Button size="sm" onClick={() => openDialog({ kind: 'wallpaper' })}>{tr('inspector.wallpaper.change')}</Button>
    </span>
  );
}

export function WallpaperFields() {
  const t = useStore().open!, wp = t.wallpaper, scene = wp.scene;
  return (
    <>
      {wp.health && <HealthNote id={wp.ref} health={wp.health} />}
      {scene?.plugin && <PluginSoundOff settings={scene.settings} />}
      {wp.kind !== 'none' && (
        <div className="props">
          {(wp.kind === 'video' || wp.kind === 'image') && (
            <ChoiceField id="wp-fit" label={tr('inspector.fit')} detail={tr('inspector.fit.detail')} value={t.fit} modified={t.fitModified}
              options={[{ value: 'fill', label: tr('inspector.fit.fill') }, { value: 'fit', label: tr('inspector.fit.fit') }, { value: 'stretch', label: tr('inspector.fit.stretch') }]}
              write={v => edit('fit', { value: v })} onReset={() => edit('fit', { value: t.ownFit })} />
          )}
          {hasFocus(t) && <FocusField />}
          <NumberField id="wp-brightness" label={tr('inspector.brightness')} detail={tr('inspector.brightness.detail')} min={0.1} max={1} step={0.01}
            value={String(t.brightness)} modified={t.brightnessModified} view={{ factor: 100, digits: 0, unit: () => '%' }}
            write={(v, gesture) => edit('brightness', { value: v, ...(gesture ? { gesture } : {}) })}
            onReset={() => edit('brightness', { value: t.ownBrightness })} />
          <NumberField id="wp-blur" label={tr('inspector.blur')} detail={tr('inspector.blur.detail')} min={0} max={5} step={0.1}
            value={String(t.blur)} modified={t.blurModified} view={{ factor: 1, digits: 1, unit: () => tr('unit.screen_height') }}
            write={(v, gesture) => edit('blur', { value: v, ...(gesture ? { gesture } : {}) })}
            onReset={() => edit('blur', { value: t.ownBlur })} />
          {wp.kind === 'video' && (
            <NumberField id="wp-crossfade" label={tr('inspector.crossfade')} detail={tr('inspector.crossfade.detail')} min={0} max={5} step={0.1}
              value={String(t.crossfade)} modified={t.crossfadeModified} view={{ factor: 1, digits: 1, unit: () => tr('unit.seconds') }}
              write={(v, gesture) => edit('crossfade', { value: v, ...(gesture ? { gesture } : {}) })}
              onReset={() => edit('crossfade', { value: t.ownCrossfade })} />
          )}
          {scene?.web && <InteractiveField on={!!scene.interactive} />}
          {scene?.web && <StillField chosen={!!scene.chosenStill} />}
          {scene && !authored(wp) && sceneFields(scene.settings)}
        </div>
      )}
      {scene && <SceneMenus settings={scene.settings} />}
      {scene && scene.static && <p className="inote">{tr('inspector.scene_static')}</p>}
      {scene && scene.parts.some(p => !p.page) && (
        <div className="list">
          {scene.parts.filter(p => !p.page).map(p => (
            <div key={p.key} className="item">
              <button type="button" className="go" onClick={() => select('wallpaper', p.key)}>
                <span className="ic"><Image16Regular /></span>
                <span className="tx">
                  <span className="ellipsis">{p.label}</span>
                </span>
                <ChevronRight12Regular className="chev" />
              </button>
            </div>
          ))}
        </div>
      )}
    </>
  );
}

// A scene made of layers has nothing but what its author leaves to the person: a section of its own.
export const authored = (wp: { kind: string; scene?: { settings: Setting[] } | null }) => wp.kind === 'scene' && !!wp.scene?.settings.length;
export function AuthorSettings() {
  return <div className="props">{sceneFields(useStore().open!.wallpaper.scene!.settings)}</div>;
}

// A scene's settings under the headings of its own groups, leaving out those of a group that is a
// page of its own (sceneMenus).
const sceneFields = (settings: Setting[]) => wallpaperFields(settings.filter(st => !st.menu), true);

// A scene's or a plugin's settings in their order, leaving out those another setting hides. A web
// wallpaper's notes are words among them, with nothing to set. Switches with a picture (a plugin's
// rooms) next to each other are one grid of tiles, ticked while on, as pictures are chosen elsewhere
// (dialogs.css .pick), on the theme page and on a page of its own alike. With `headings` each group's name stands above its
// settings; a page of its own is one group, named in its crumbs, so it has none. With `own`, values go there instead
// of to the theme, and are put back there (the Editor's preview of a theme page).
export interface OwnValues { write(id: string): (v: string | number, gesture?: number) => void; reset(id: string): void }
export function wallpaperFields(settings: Setting[], headings: boolean, own?: OwnValues) {
  const out: ReactNode[] = [];
  let group = '';
  let tiles: Setting[] = [];
  const flush = () => {
    if (!tiles.length) return;
    out.push(<SettingTiles key={'tiles:' + tiles[0].id} settings={tiles} label={group} />);
    tiles = [];
  };
  for (const st of settings) {
    if (st.shown === false) continue;
    if ((st.group ?? '') !== group) {
      flush();
      group = st.group ?? '';
      if (group && headings) out.push(<div key={'group:' + st.id} className="pgroup t-group">{group}</div>);
    }
    if (st.kind === 'toggle' && st.image) {
      tiles.push(st);
      continue;
    }
    flush();
    if (st.kind === 'note') {
      out.push(<p key={st.id} className="inote pnote selectable">{st.label}</p>);
      continue;
    }
    if (st.uses) {
      const view = settingView(st);
      out.push(<NumberField key={st.id} id={'set-wallpaper-' + st.id} label={st.label} detail={st.detail || undefined} min={st.min} max={st.max} step={view.step} value={st.value} modified={st.modified}
        view={view} write={own?.write(st.id) ?? writer('wallpaper', st.id)} onReset={() => (own ? own.reset(st.id) : clearValues('wallpaper', [st.id]))} />);
      continue;
    }
    out.push(<SettingField key={st.id} instId="wallpaper" setting={st} write={own?.write(st.id)} onReset={() => (own ? own.reset(st.id) : clearValues('wallpaper', [st.id]))} />);
  }
  flush();
  return out;
}

// A plugin's groups that are pages of their own (plugin.h <group menu="yes">): each a row that opens
// it, named by its first setting, while any setting in it is offered.
export function sceneMenus(settings: Setting[]) {
  const out: { first: string; label: string; settings: Setting[] }[] = [];
  for (const st of settings) {
    if (!st.menu) continue;
    const last = out[out.length - 1];
    if (last && last.label === (st.group ?? '')) last.settings.push(st);
    else out.push({ first: st.id, label: st.group ?? '', settings: [st] });
  }
  return out.filter(m => m.settings.some(st => st.shown !== false));
}

function SceneMenus({ settings }: { settings: Setting[] }) {
  const menus = sceneMenus(settings);
  if (!menus.length) return null;
  return (
    <div className="list">
      {menus.map(m => <OpenRow key={m.first} title={m.label} onOpen={() => select('wallpaper', 'm:' + m.first)} />)}
    </div>
  );
}

function SettingTiles({ settings, label }: { settings: Setting[]; label: string }) {
  return (
    <div className="pictures ptiles" role="group" aria-label={label || undefined}>
      {settings.map(st => {
        const on = st.value === 'on';
        return (
          <button key={st.id} type="button" className={cx('pick', on && 'on')} role="switch" aria-checked={on}
            title={st.detail || undefined} onClick={() => writer('wallpaper', st.id)(on ? 'off' : 'on')}>
            {/* Named on its section's heading while it is on, as a switch is. */}
            <Says text={on ? st.label : null} />
            <span className="picbox">
              <img className="pic" src={ORIGIN + st.image} alt="" draggable={false} />
              <span className="tick" aria-hidden="true">{on && <Checkmark12Filled />}</span>
            </span>
            <span className="ellipsis">{st.label}</span>
          </button>
        );
      })}
    </div>
  );
}

// Whether the theme's web wallpaper takes clicks on the logon screen: what a click does then, or that
// the lock screen's content takes no input at all while that setting is off.
function InteractiveField({ on }: { on: boolean }) {
  const s = useStore();
  const blocked = !s.lib?.settings.componentInput;
  return (
    <ToggleField id="wp-interactive" label={tr('web.interactive')} value={on} modified={on}
      detail={tr(blocked ? 'web.interactive.blocked' : on ? 'web.interactive.on' : 'web.interactive.off')}
      write={v => edit('interactive', { on: v })} onReset={() => edit('interactive', { on: false })} />
  );
}

// What the theme's web wallpaper shows where its page does not run -- before the lock screen starts it,
// behind the sign-in box, on the theme's card: the page's first frame once it has loaded, or a frame of
// the preview the person chose (theme.<id>.still), which the window keeps as a library picture.
function StillField({ chosen }: { chosen: boolean }) {
  return (
    <Prop label={tr('web.still')} detail={tr(chosen ? 'web.still.chosen' : 'web.still.first')} modified={chosen}
      onReset={() => edit('stillReset')}>
      <Button size="sm" variant="ghost" icon={<Image16Regular />} onClick={() => send('stillTake')}>{tr('web.still.take')}</Button>
    </Prop>
  );
}

// A scene, web wallpaper or plugin the logon screen stopped after it failed there: whether that was the last
// lock or three in a row, when and why; once it shows only its still picture, a way to have the next
// lock try it again (the administrator's prompt, --retry-wallpaper).
function HealthNote({ id, health }: { id: string; health: WallpaperHealth }) {
  const when = health.when.replace('T', ' ').slice(0, 16);
  const detail = [when, health.why].filter(Boolean).join(' · ');
  return (
    <div className="ihealth">
      <p className="warn"><Warning16Regular />{health.stopped ? tr('inspector.health.stopped') : tr('inspector.health.failed', { n: health.failures })}</p>
      {detail && <p className="t-cap selectable">{detail}</p>}
      {health.stopped && (
        <div className="adds">
          <Button size="sm" variant="ghost" icon={<ArrowClockwise16Regular />} onClick={() => send('retryWallpaper', { id })}>{tr('inspector.health.retry')}</Button>
        </div>
      )}
    </div>
  );
}
