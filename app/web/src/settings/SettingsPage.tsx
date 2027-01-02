// Settings: what every theme shares. Settings come in groups, each group one card whose rows are its
// settings: the name and a line about it on the left, the control on the right. A setting's
// sub-settings follow it in the same card, indented. Down the left are the groups by name: one chosen
// there comes to the top of the page, and the one being read is marked.
import { useEffect, useId, useState, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, Delete16Regular, Globe16Regular, MoreHorizontal16Regular } from '@fluentui/react-icons';
import { UacShield } from '../icons';
import { LANGUAGES, list, t, tn, type Key } from '../i18n';
import { calm } from '../motion';
import { send } from '../native';
import { DisplaySketch } from '../displays';
import { fontStack, useFileFaces } from '../editor/fields';
import { size } from '../steam/format';
import { displayName, favoritesFirst, global, openLink, perMonitor, placeOf, removeFontFlow, removePluginFlow, setCheckUpdates, setLanguage, setState, switchOn, themeOf, useStore } from '../store';
import type { Environment, Library, PluginEntry } from '../types';
import { Button, cx, IconButton, Select, Slider, Switch, type Choice } from '../ui/controls';
import { SECTIONS, useSections, type Section } from './sections';

// The control in a row is named by the row's title. `anchor` is what the icon in the system tray
// may ask to have pointed out (store.ts `reveal`).
// `lead` goes before the title: the sketch of which display a row is about. `mark` follows the title,
// outside the name its control is labelled by.
function Row({ title, description, children, sub, dim, anchor, lead, mark, className }: { title: string; description?: string; children?: (labelId: string) => ReactNode; sub?: boolean; dim?: boolean; anchor?: string; lead?: ReactNode; mark?: ReactNode; className?: string }) {
  const id = useId();
  return (
    <div className={cx('row', sub && 'sub', dim && 'dim', className)} data-anchor={anchor}>
      {lead}
      <div className="lbl">
        {mark ? <div><span id={id}>{title}</span>{mark}</div> : <div id={id}>{title}</div>}
        {description && <div className="t-cap">{description}</div>}
      </div>
      {children && <div className="ctl">{children(id)}</div>}
    </div>
  );
}

const sectionName = (section: Section) => t(`settings.${section}`);

// The title takes the focus when the group is chosen in the list at the left.
function Group({ section, children }: { section?: Section; children: ReactNode }) {
  return (
    <section className="group" data-section={section}>
      {section && <h2 className="t-group" tabIndex={-1}>{sectionName(section)}</h2>}
      <div className="card">{children}</div>
    </section>
  );
}

const choices = (pairs: [string, Key][]): Choice[] => pairs.map(([value, key]) => ({ value, label: t(key) }));
// 1 to 10 themes in the icon's menu, in the language shown.
// How long the password screen stays up without input before the lock screen covers it again. A
// value settings.ini holds that is not one of these is offered as well, so it shows as it is.
const PASSWORD_RETURNS = [0, 15, 30, 60, 120, 300];
const returnLabel = (s: number): string =>
  s === 0 ? t('settings.password_return.never')
    : s % 60 === 0 ? tn('settings.password_return.minutes_n', s / 60) : tn('settings.password_return.seconds_n', s);
const passwordReturns = (now: number): Choice[] =>
  [...new Set([...PASSWORD_RETURNS, now])].sort((a, b) => a - b).map(s => ({ value: String(s), label: returnLabel(s) }));
const trayCounts = (): Choice[] => Array.from({ length: 10 }, (_, i) => ({ value: String(i + 1), label: tn('settings.tray.count_n', i + 1) }));

// Scrolls to the row, puts the focus on its control and marks the row for a moment: an outline
// in the accent colour that fades, or that stays and goes at once when animations are off.
// Element.animate leaves the row's classes to React and takes no CSS variables. Returns the group the
// row is in, if that has a name.
function pointOut(what: string): Section | undefined {
  const row = document.querySelector<HTMLElement>(`[data-anchor="${what}"]`);
  if (!row) return;
  row.scrollIntoView({ block: 'center', behavior: calm() ? 'auto' : 'smooth' });
  row.querySelector<HTMLElement>('input, button, select')?.focus({ preventScroll: true });
  const accent = getComputedStyle(document.documentElement).getPropertyValue('--accent').trim() || '#2f6fe4';
  row.animate(
    [
      { boxShadow: `inset 0 0 0 2px ${accent}`, backgroundColor: `color-mix(in srgb, ${accent} 12%, transparent)` },
      { boxShadow: 'inset 0 0 0 2px transparent', backgroundColor: 'transparent' },
    ],
    { duration: 2000, easing: calm() ? 'step-end' : 'cubic-bezier(.33, 0, .67, 1)' },
  );
  return row.closest<HTMLElement>('[data-section]')?.dataset.section as Section | undefined;
}

// A volume or another percentage: moves freely, saved when let go.
function Volume({ value, onDone, labelledBy, min = 0 }: { value: number; onDone: (v: number) => void; labelledBy: string; min?: number }) {
  const [shown, setShown] = useState<number | null>(null);
  const done = () => {
    if (shown != null && shown !== value) onDone(shown);
    setShown(null);
  };
  return (
    <div className="range" aria-labelledby={labelledBy} role="group">
      <Slider min={min} max={100} step={1} value={shown ?? value} onChange={setShown} onDone={done} />
      <span className="value num">{shown ?? value}</span>
    </div>
  );
}

// Frame rate caps the list offers, and the one in use when settings.ini says another. `still` is
// offered as `pause` names it -- pausing the wallpaper, or the components' animation -- and not at
// all without it: the components may pause only in energy saver.
const RATES = ['still', '15', '24', '30', '45', '60', '90', '120', '144', '165', '240', 'display'];
const rates = (current: string, pause: 'wallpaper' | 'animation' | null): Choice[] =>
  (RATES.includes(current) ? RATES : [...RATES.slice(0, -1), current, 'display'].sort((a, b) => order(a) - order(b)))
    .filter(v => v !== 'still' || pause)
    .map(v => ({
      value: v,
      label: v === 'still' ? t(pause === 'animation' ? 'settings.render.fps.pause' : 'settings.render.fps.still')
        : v === 'display' ? t('settings.render.fps.display') : t('settings.render.fps.n', { n: v }),
    }));
const order = (v: string) => (v === 'still' ? -1 : v === 'display' ? 1e9 : Number(v));
const MEMORY = [0, 256, 512, 1024, 2048, 4096, 8192];
const memories = (current: number): Choice[] =>
  (MEMORY.includes(current) ? MEMORY : [...MEMORY, current].sort((a, b) => a - b)).map(v => ({
    value: v ? String(v) : 'auto',
    label: v ? t('settings.render.video_memory.n', { n: v }) : t('settings.render.video_memory.auto'),
  }));

// The frame rate rows, one for each power state, each with the wallpaper's cap and the components'.
type RenderKey = keyof Library['settings']['render'];
const POWER_ROWS: { power: Environment['power']; title: Key; detail?: Key; wallpaper: RenderKey; components: RenderKey }[] = [
  { power: 'mains', title: 'settings.render.power.mains', wallpaper: 'fps', components: 'componentFps' },
  { power: 'battery', title: 'settings.render.power.battery', wallpaper: 'fpsBattery', components: 'componentFpsBattery' },
  { power: 'saver', title: 'settings.render.power.saver', detail: 'settings.render.power.saver.detail', wallpaper: 'fpsSaver', components: 'componentFpsSaver' },
];

// The graphics card the lock screen, the sign-in screen at startup and the previews here draw on
// (`render_gpu`): automatic, following Windows' graphics settings for AnimeLogon and, with nothing
// chosen there, the card the main display is connected to; or one of the cards here. A card chosen before that this computer does not have just now stays chosen and is
// said to be missing; meanwhile the card is chosen as automatic chooses it.
function GraphicsCard() {
  const { lib, env } = useStore();
  const chosen = lib!.settings.render.gpu;
  const here = env.gpus.some(g => g.id === chosen);
  const gone = chosen !== 'auto' && !here;
  const options: Choice[] = [
    { value: 'auto', label: t('settings.render.gpu.auto') },
    ...env.gpus.map(g => ({ value: g.id, label: g.name })),
    ...(gone ? [{ value: chosen, label: t('settings.render.gpu.gone') }] : []),
  ];
  const detail = chosen === 'auto'
    ? env.gpuWindows === 'none'
      ? t('settings.render.gpu.detail.auto', { name: env.gpuAuto })
      : t('settings.render.gpu.detail.windows', { name: env.gpuAuto, choice: t(`settings.render.gpu.${env.gpuWindows}` as Key) })
    : gone ? t('settings.render.gpu.detail.gone', { name: env.gpuAuto }) : t('settings.render.gpu.detail.card');
  return (
    <>
      <Row title={t('settings.render.gpu')} description={detail} anchor="gpu">
        {() => <Select label={t('settings.render.gpu')} value={chosen} onChange={v => global('render.gpu', v)} options={options} />}
      </Row>
      {chosen === 'auto' && (
        <Row sub title={t('settings.render.gpu.windows')}>
          {() => <Button size="sm" onClick={() => openLink('graphics')}>{t('settings.render.gpu.windows.open')}</Button>}
        </Row>
      )}
    </>
  );
}

// How the wallpapers and components are drawn: what the person trades between looks, power
// and memory. The frame rate caps hold for a video wallpaper, a plugin's engine and components that
// move on their own, so they are always shown: a row for each power state, the wallpaper's cap and
// the components' side by side, the row in force now marked; on a machine without a battery its row
// is dimmed and can still be set. The quality, the video memory limit and the particles only change
// how scenes are drawn, so they are shown when this build takes scenes.
function Performance({ scenes }: { scenes: boolean }) {
  const { lib, env } = useStore();
  const r = lib!.settings.render;
  return (
    <Group section="performance">
      <GraphicsCard />
      {scenes && <Row title={t('settings.render.quality')} description={t(`settings.render.quality.${r.quality}.detail` as Key)}>
        {() => (
          <Select label={t('settings.render.quality')} value={r.quality} onChange={v => global('render.quality', v)}
            options={choices([['auto', 'settings.render.quality.auto'], ['highest', 'settings.render.quality.highest'], ['high', 'settings.render.quality.high'],
              ['medium', 'settings.render.quality.medium'], ['low', 'settings.render.quality.low']])} />
        )}
      </Row>}
      <Row title={t('settings.render.fps')} description={t('settings.render.fps.detail')} className="fps-head">
        {() => (
          <>
            <span className="fps-col t-cap">{t('settings.render.wallpaper')}</span>
            <span className="fps-col t-cap">{t('settings.render.components')}</span>
          </>
        )}
      </Row>
      {POWER_ROWS.map(row => {
        const title = t(row.title);
        const noBattery = row.power === 'battery' && !env.battery;
        return (
          <Row key={row.power} title={title} className="fps-row" dim={noBattery}
            description={noBattery ? t('settings.render.power.battery.none') : row.detail && t(row.detail)}
            mark={env.power === row.power && <span className="fps-now">{t('settings.render.now')}</span>}>
            {() => (
              <>
                <Select label={`${title} · ${t('settings.render.wallpaper')}`} value={String(r[row.wallpaper])}
                  onChange={v => global(`render.${row.wallpaper}`, v)} options={rates(String(r[row.wallpaper]), 'wallpaper')} />
                <Select label={`${title} · ${t('settings.render.components')}`} value={String(r[row.components])}
                  onChange={v => global(`render.${row.components}`, v)}
                  options={rates(String(r[row.components]), row.power === 'saver' ? 'animation' : null)} />
              </>
            )}
          </Row>
        );
      })}
      {scenes && (
        <>
          <Row title={t('settings.render.video_memory')} description={t('settings.render.video_memory.detail')}>
            {() => (
              <Select label={t('settings.render.video_memory')} value={r.videoMemory ? String(r.videoMemory) : 'auto'}
                onChange={v => global('render.videoMemory', v)} options={memories(r.videoMemory)} />
            )}
          </Row>
          <Row title={t('settings.render.particles')} description={t('settings.render.particles.detail')}>
            {id => <Volume labelledBy={id} min={10} value={r.particles} onDone={v => global('render.particles', v)} />}
          </Row>
        </>
      )}
    </Group>
  );
}

// The font files the library keeps, which every theme's font settings offer: imported here or from a
// font setting's list, or brought by a theme package. Each with a sample in its own face, the file it
// came as and its size, and the themes that show it; removing one that themes show asks first.
function Fonts() {
  const fonts = useStore().lib!.fontFiles;
  useFileFaces(fonts);
  const sorted = [...fonts].sort((a, b) => a.family.localeCompare(b.family) || a.name.localeCompare(b.name));
  return (
    <Group section="fonts">
      <Row title={t('settings.fonts.imported')} description={t('settings.fonts.detail')}>
        {() => <Button size="sm" icon={<Add16Regular />} onClick={() => send('importFont', { instance: '', key: '' })}>{t('font.import')}</Button>}
      </Row>
      {!sorted.length && <Row sub title={t('settings.fonts.none')} />}
      {sorted.map(f => {
        const users = f.users.map(u => themeOf(u)?.name).filter((n): n is string => !!n);
        const names = list(users.slice(0, 3));
        return (
          <div key={f.id} className="row font-file">
            <span className="sample" style={{ fontFamily: fontStack(f.id) }} aria-hidden="true">Aa</span>
            <div className="lbl">
              <div className="selectable">{f.family}</div>
              <div className="t-cap selectable">{[f.name, f.format.toUpperCase(), size(f.bytes)].filter(Boolean).join(' · ')}</div>
              <div className="t-cap">
                {!users.length ? t('settings.fonts.unused')
                  : users.length > 3 ? t('settings.fonts.used_more', { n: users.length, names })
                  : t('settings.fonts.used', { names })}
              </div>
            </div>
            <div className="ctl">
              <IconButton label={t('settings.fonts.remove', { name: f.family })} icon={<Delete16Regular />} onClick={() => removeFontFlow(f.id)} />
            </div>
          </div>
        );
      })}
    </Group>
  );
}

// A time the native side gives as 2026-11-28T09:30:00, to the minute.
const when = (iso: string) => iso.replace('T', ' ').slice(0, 16);

// What the list says of how a plugin's program last ran on the logon screen, and the detail the log
// gave when it did not end as it should. Turned off, it says that instead: nothing of it runs then.
// `stopped` once it failed three times in a row: it is not started again until it is tried again.
function runLine(p: PluginEntry): { text: string; bad: boolean; detail?: string; stopped?: boolean } {
  if (p.disabled) return { text: t('settings.plugins.disabled'), bad: false };
  const r = p.run;
  if (!r) return { text: t('settings.plugins.run.none'), bad: false };
  if (r.failures >= 3) return { text: t('settings.plugins.suspended', { when: when(r.when) }), bad: true, detail: r.what || undefined, stopped: true };
  const bad = r.how !== 'ended';
  return { text: t(`settings.plugins.run.${r.how}` as Key, { when: when(r.when) }), bad, detail: bad && r.what ? r.what : undefined };
}

// The installed plugins: what each says of itself -- its name, version and author, none of it
// verified --, its size, when it was installed, the theme bound to it and how its program last ran
// on the logon screen, with a way to have it tried again once that stopped it (--retry-wallpaper). Its
// switch keeps its program from running; its menu opens its log, updates it
// from a newer file (with the warning again) and uninstalls it. Installing one is the row after them.
function Plugins() {
  const s = useStore();
  const plugins = s.lib!.plugins;
  return (
    <Group section="plugins">
      {plugins.map(p => {
        const theme = p.themes.map(id => themeOf(id)?.name).find(Boolean);
        const run = runLine(p);
        return (
          <div key={p.id} className="row plugin" data-plugin={p.id}>
            <div className="lbl">
              <div className="selectable">{p.name}</div>
              <div className="t-cap selectable">{t('settings.plugins.meta', { version: p.version, size: size(p.bytes), date: when(p.installed) })}</div>
              <div className="t-cap selectable">{p.author ? t('settings.plugins.author', { author: p.author }) : t('settings.plugins.author_none')}</div>
              <div className="t-cap">{theme ? t('settings.plugins.theme', { name: theme }) : t('settings.plugins.no_theme')}</div>
              <div className={cx('t-cap', run.bad && 'warn')}>{run.text}</div>
              {run.detail && <div className="t-cap detail selectable">{run.detail}</div>}
            </div>
            <div className="ctl">
              {run.stopped && <Button size="sm" shield disabled={!!s.busy} onClick={() => send('retryWallpaper', { id: p.id })}>{t('inspector.health.retry')}</Button>}
              <Switch label={t('settings.plugins.enabled', { name: p.name })} checked={!p.disabled} onChange={v => global('plugin.' + p.id, v)} />
              <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
                <MenuTrigger disableButtonEnhancement>
                  <IconButton size="sm" variant="secondary" label={t('settings.plugins.more', { name: p.name })} tip={t('common.more')} icon={<MoreHorizontal16Regular />} />
                </MenuTrigger>
                <MenuPopover className="menu">
                  <MenuList hasIcons>
                    <MenuItem onClick={() => send('pluginLog', { id: p.id })}>{t('settings.plugins.log')}</MenuItem>
                    <MenuItem icon={<UacShield />} disabled={!!s.busy} onClick={() => send('updatePlugin', { id: p.id })}>{t('settings.plugins.update')}</MenuItem>
                    <MenuDivider />
                    <MenuItem icon={<UacShield />} onClick={() => removePluginFlow(p.id)}>{t('settings.plugins.remove')}</MenuItem>
                  </MenuList>
                </MenuPopover>
              </Menu>
            </div>
          </div>
        );
      })}
      <Row title={t('settings.plugins.install')} description={t('settings.plugins.install.detail')} anchor="plugins">
        {() => <Button size="sm" shield disabled={!!s.busy} onClick={() => send('installPlugin')}>{t('settings.plugins.install.button')}</Button>}
      </Row>
    </Group>
  );
}

// What the check for a newer version found, said under its switch; turned off, what it would do.
function updateLine(u: Environment['update']): string {
  switch (u.state) {
    case 'off': return t('settings.updates.off');
    case 'checking': return t('settings.updates.checking');
    case 'current': return t('settings.updates.current');
    case 'failed': return t('settings.updates.failed');
    case 'newer': return u.link ? t('settings.updates.newer', { version: u.version, host: u.host }) : t('settings.updates.unreachable', { version: u.version });
  }
}

// The groups by name, down the left.
function Rail({ at, go }: { at: Section; go: (section: Section) => void }) {
  return (
    <nav className="crail" aria-label={t('settings.nav')}>
      {SECTIONS.map(section => (
        <button key={section} type="button" className="crail-item" aria-current={at === section ? 'location' : undefined} onClick={() => go(section)}>
          <span className="ellipsis">{sectionName(section)}</span>
        </button>
      ))}
    </nav>
  );
}

export function SettingsPage() {
  const s = useStore();
  const { ref, at, go, hold } = useSections();
  const u = s.env.update;
  const set = s.lib!.settings, c = set.clock;
  const several = s.env.monitors.length > 1;
  const others = list(s.env.others.filter(o => o.on).map(o => o.name));
  // Pointed out once: coming back to the page later does not do it again.
  const reveal = s.reveal;
  useEffect(() => {
    if (!reveal) return;
    const section = pointOut(reveal.what);
    if (section) hold(section);
    setState({ reveal: null });
  }, [reveal]);
  return (
    <main className="settings">
      <Rail at={at} go={go} />
      <div className="scroll" ref={ref}>
        <div className="page narrow">
          <div className="pagehead">
            <h1 className="t-title">{t('settings.title')}</h1>
          </div>

          {/* The switch for the whole program comes first. */}
          <Group>
            <Row title={t('settings.enable')} description={!s.env.on && others ? t('settings.enable.others', { names: others }) : t('settings.enable.detail')} anchor="switch">
              {() => (
                <>
                  <UacShield />
                  <Switch label={t('settings.enable')} checked={s.env.on} onChange={v => (v ? switchOn() : send('switch', { on: false }))} />
                </>
              )}
            </Row>
            {/* Both on: one of them has to go. */}
            {s.env.on && others && (
              <Row sub title={t('settings.others_on', { names: others })} description={t('settings.others_on.detail')}>
                {() => <Button size="sm" shield onClick={() => send('switch', { on: true })}>{t('library.turn_off_others', { names: others })}</Button>}
              </Row>
            )}
          </Group>

          <Group section="general">
            {/* Each language in its own name, and the setting marked with a globe, so that it can be found
                by someone who reads none of the language shown. */}
            <Row title={t('settings.language')} mark={<Globe16Regular className="globe" />}>
              {() => (
                <Select label={t('settings.language')} value={s.env.langChoice} onChange={setLanguage}
                  options={[{ value: '', label: t('settings.language.system') }, ...LANGUAGES.map(([value, label]) => ({ value, label }))]} />
              )}
            </Row>
            <Row title={t('settings.restart_sign_in')} description={t('settings.restart_sign_in.detail')}>
              {() => <Switch label={t('settings.restart_sign_in')} checked={set.restartSignIn} onChange={v => global('restartSignIn', v)} />}
            </Row>
            <Row title={t('settings.sign_in_background_for_all')} description={t('settings.sign_in_background_for_all.detail')}>
              {() => <Switch label={t('settings.sign_in_background_for_all')} checked={set.signInBackgroundForAll} onChange={v => global('signInBackgroundForAll', v)} />}
            </Row>
          </Group>

          {/* What the lock screen does with the display: held on, or left to Windows' own timeout; and
              whether it comes back over a password screen nobody used. */}
          <Group section="lock_screen">
            <Row title={t('settings.keep_display_on')} description={t('settings.keep_display_on.detail')}>
              {() => (
                <Select label={t('settings.keep_display_on')} value={set.keepDisplayOn} onChange={v => global('keepDisplayOn', v)}
                  options={choices([['off', 'settings.keep_display_on.off'], ['always', 'settings.keep_display_on.always'], ['plugged_in', 'settings.keep_display_on.plugged_in']])} />
              )}
            </Row>
            <Row title={t('settings.password_return')} description={t('settings.password_return.detail')}>
              {() => (
                <Select label={t('settings.password_return')} value={String(set.passwordReturn)} onChange={v => global('passwordReturn', v)}
                  options={passwordReturns(set.passwordReturn)} />
              )}
            </Row>
            <Row title={t('settings.password_return_key')}>
              {() => <Switch label={t('settings.password_return_key')} checked={set.passwordReturnKey === 'esc'} onChange={v => global('passwordReturnKey', v ? 'esc' : 'none')} />}
            </Row>
          </Group>

          <Group section="clock">
            <Row title={t('settings.clock.now')}>{() => <span className="value num selectable">{s.clock}</span>}</Row>
            <Row title={t('settings.clock.hours')} description={t('settings.clock.hours.detail')}>
              {() => (
                <Select label={t('settings.clock.hours')} value={c.hours} onChange={v => global('clock.hours', v)}
                  options={choices([['auto', 'settings.clock.hours.auto'], ['12', 'settings.clock.hours.12'], ['24', 'settings.clock.hours.24']])} />
              )}
            </Row>
            <Row sub dim={c.hours === '24'} title={t('settings.clock.ampm')} description={c.hours === '24' ? t('settings.clock.ampm.only12') : undefined}>
              {() => <Switch label={t('settings.clock.ampm')} checked={c.ampm} disabled={c.hours === '24'} onChange={v => global('clock.ampm', v)} />}
            </Row>
            <Row title={t('settings.clock.date')}>
              {() => (
                <Select label={t('settings.clock.date')} value={c.date} onChange={v => global('clock.date', v)}
                  options={choices([['weekday', 'settings.clock.date.weekday'], ['long', 'settings.clock.date.long'], ['none', 'settings.clock.date.none']])} />
              )}
            </Row>
            <Row title={t('settings.clock.language')} description={t('settings.clock.language.detail')}>
              {() => (
                <Select label={t('settings.clock.language')} value={c.language} onChange={v => global('clock.language', v)}
                  options={[{ value: '', label: t('settings.clock.language.auto') },
                    ...[['zh-CN', '简体中文'], ['zh-TW', '繁體中文'], ['ja-JP', '日本語'], ['ko-KR', '한국어'], ['en-US', 'English']].map(([value, label]) => ({ value, label }))]} />
              )}
            </Row>
          </Group>

          <Group section="components">
            <Row title={t('settings.components.show')} description={t('settings.components.show.detail')}>
              {() => <Switch label={t('settings.components.show')} checked={set.components} onChange={v => global('components', v)} />}
            </Row>
            <Row title={t('settings.media')} description={t('settings.media.detail')}>
              {() => <Switch label={t('settings.media')} checked={set.media} onChange={v => global('media', v)} />}
            </Row>
            <Row title={t('settings.component_input')} description={t('settings.component_input.detail')}>
              {() => <Switch label={t('settings.component_input')} checked={set.componentInput} onChange={v => global('componentInput', v)} />}
            </Row>
            <Row title={t('settings.component_network')} description={t('settings.component_network.detail')}>
              {() => <Switch label={t('settings.component_network')} checked={set.componentNetwork} onChange={v => global('componentNetwork', v)} />}
            </Row>
          </Group>

          <Fonts />

          <Group section="displays">
            <Row title={t('settings.monitors')} dim={!several} description={tn('settings.monitors.count', s.env.monitors.length)}>
              {() => (
                <Select label={t('settings.monitors')} value={set.monitorMode} disabled={!several} onChange={v => global('monitorMode', v)}
                  options={choices([['duplicate', 'settings.monitors.duplicate'], ['span', 'settings.monitors.span'], ['per-monitor', 'settings.monitors.per']])} />
              )}
            </Row>
            {/* Each display by its name, where it is beside the main one and its resolution, with a
                sketch of the arrangement that marks it: what tells two of the same model apart. */}
            {perMonitor() && s.env.monitors.map(m => (
              <Row key={m.key} sub lead={<DisplaySketch highlight={m.key} />} title={m.name} description={`${placeOf(m)} · ${m.width}×${m.height}`}>
                {() => (
                  <Select label={displayName(m)} value={set.screens[m.key] || ''} onChange={v => global('screen.' + m.key, v)}
                    options={[{ value: '', label: t('settings.screen.follow', { name: themeOf(s.lib!.current)?.name ?? '' }) },
                      ...favoritesFirst(s.lib!.themes).map(th => ({ value: th.id, label: th.name }))]} />
                )}
              </Row>
            ))}
            {/* What the displays other than the one with the sign-in screen show on the lock screen: the
                wallpaper alone, or a clone that draws the components there too, laid out for each
                display's own size. Only a choice where there is more than one display. settings.ini
                may still say `primary` (an older choice); it shows here as the wallpaper-only one. */}
            {several && (
              <Row title={t('settings.component_displays')} description={t('settings.component_displays.detail')}>
                {() => (
                  <Select label={t('settings.component_displays')} value={set.componentDisplays === 'all' ? 'all' : 'auto'} onChange={v => global('componentDisplays', v)}
                    options={choices([['auto', 'settings.component_displays.auto'], ['all', 'settings.component_displays.all']])} />
                )}
              </Row>
            )}
            {several && (
              <Row title={t('settings.other_displays')} description={t('settings.other_displays.detail')}>
                {() => (
                  <Select label={t('settings.other_displays')} value={set.otherDisplays} onChange={v => global('otherDisplays', v)}
                    options={choices([['blur', 'settings.other_displays.blur'], ['picture', 'settings.other_displays.picture'], ['black', 'settings.other_displays.black']])} />
                )}
              </Row>
            )}
          </Group>

          <Group section="sound">
            <Row title={t('settings.sound.play')} anchor="sound">
              {() => <Switch label={t('settings.sound.play')} checked={set.audio.enabled} onChange={v => global('audio.enabled', v)} />}
            </Row>
            {set.audio.enabled && (
              <>
                <Row sub title={t('settings.sound.device')}>
                  {() => (
                    <Select label={t('settings.sound.device')} value={set.audio.device} onChange={v => global('audio.device', v)}
                      options={[{ value: '', label: t('settings.sound.device.auto') }, ...s.env.devices.map(d => ({ value: d.id, label: d.name }))]} />
                  )}
                </Row>
                <Row sub title={t('settings.sound.volume')}>{id => <Volume labelledBy={id} value={set.audio.volume} onDone={v => global('audio.volume', v)} />}</Row>
                <Row sub title={t('settings.sound.video')} description={t('settings.sound.video.detail')} anchor="video-sound">
                  {() => <Switch label={t('settings.sound.video')} checked={set.audio.video} onChange={v => global('audio.video', v)} />}
                </Row>
                {set.audio.video && (
                  <>
                    <Row sub title={t('settings.sound.video_volume')}>{id => <Volume labelledBy={id} value={set.audio.videoVolume} onDone={v => global('audio.videoVolume', v)} />}</Row>
                    <Row sub title={t('settings.sound.video_yield')} description={t('settings.sound.video_yield.detail')}>
                      {() => <Switch label={t('settings.sound.video_yield')} checked={set.audio.videoYield} onChange={v => global('audio.videoYield', v)} />}
                    </Row>
                  </>
                )}
                <Row sub title={t('settings.sound.greeting')} description={t('settings.sound.greeting.detail')} anchor="greeting-sound">
                  {() => <Switch label={t('settings.sound.greeting')} checked={set.audio.greeting} onChange={v => global('audio.greeting', v)} />}
                </Row>
                {set.audio.greeting && (
                  <Row sub title={t('settings.sound.greeting_volume')}>{id => <Volume labelledBy={id} value={set.audio.greetingVolume} onDone={v => global('audio.greetingVolume', v)} />}</Row>
                )}
                <Row sub title={t('settings.sound.components')} description={t('settings.sound.components.detail')} anchor="component-sound">
                  {() => <Switch label={t('settings.sound.components')} checked={set.audio.components} onChange={v => global('audio.components', v)} />}
                </Row>
                {set.audio.components && (
                  <Row sub title={t('settings.sound.components_volume')}>{id => <Volume labelledBy={id} value={set.audio.componentsVolume} onDone={v => global('audio.componentsVolume', v)} />}</Row>
                )}
              </>
            )}
          </Group>

          <Performance scenes={s.env.scenes} />

          <Group section="tray">
            <Row title={t('settings.tray.show')} description={t('settings.tray.show.detail')}>
              {() => <Switch label={t('settings.tray.show')} checked={set.tray} onChange={v => global('tray', v)} />}
            </Row>
            {set.tray && (
              <Row sub title={t('settings.tray.count')}>
                {() => <Select label={t('settings.tray.count')} value={String(set.trayRecent)} onChange={v => global('trayRecent', v)} options={trayCounts()} />}
              </Row>
            )}
          </Group>

          {/* Plugins are installed and managed here, or installed by opening an .alplugin file; each then
              shows in the library as a theme of its own. */}
          <Plugins />

          <Group section="system">
            {s.env.library.dir && <Row title={t('settings.library')} description={s.env.library.dir} />}
            <Row title={t('settings.logs')} description={t('settings.logs.detail')}>{() => <Button size="sm" onClick={() => send('logs')}>{t('settings.logs.open')}</Button>}</Row>
            <Row title={t('settings.uninstall')} description={t('settings.uninstall.detail')}>
              {() => <Button size="sm" shield danger onClick={() => send('uninstall')}>{t('settings.uninstall.button')}</Button>}
            </Row>
          </Group>

          <Group section="about">
            {/* With a newer version out and a place that sends it, its setup program and its notes;
                otherwise every release, where the check last found them. */}
            <Row title="AnimeLogon" description={t('settings.about.version', { version: s.env.version })}>
              {() => (u.state === 'newer' && u.link ? (
                <>
                  <Button size="sm" onClick={() => openLink('updatePage')}>{t('settings.about.notes')}</Button>
                  <Button size="sm" variant="primary" onClick={() => openLink('update')}>{t('settings.about.download', { version: u.version })}</Button>
                </>
              ) : <Button size="sm" onClick={() => openLink('releases')}>{t('settings.about.updates')}</Button>)}
            </Row>
            {/* Asked each time this window opens (app/src/updates.h), unless turned off here. */}
            <Row title={t('settings.updates.check')} description={updateLine(u)}>
              {() => <Switch label={t('settings.updates.check')} checked={u.state !== 'off'} onChange={setCheckUpdates} />}
            </Row>
            {/* A .zip to attach to a problem report, saved where the person chooses. */}
            <Row title={t('settings.diagnostics')} description={t('settings.diagnostics.detail')}>
              {() => <Button size="sm" disabled={s.diagnosing} onClick={() => send('exportDiagnostics')}>{t('settings.diagnostics.export')}</Button>}
            </Row>
            {/* Data AnimeLogon carries from others: the cities a component's place is searched among. */}
            <Row title={t('settings.about.data')} description={t('settings.about.data.detail')}>
              {() => <Button size="sm" onClick={() => openLink('geonames')}>GeoNames</Button>}
            </Row>
            {/* Where the project is, where to say what is wrong, and the licences. */}
            <nav className="row links" aria-label={t('settings.about.links')}>
              <button type="button" className="link" onClick={() => openLink('home')}>{t('settings.about.home')}</button>
              <button type="button" className="link" onClick={() => openLink('issues')}>{t('settings.about.issues')}</button>
              <button type="button" className="link" onClick={() => openLink('license')}>{t('settings.about.license')}</button>
              <button type="button" className="link" onClick={() => openLink('notices')}>{t('settings.about.notices')}</button>
            </nav>
          </Group>
        </div>
      </div>
    </main>
  );
}
