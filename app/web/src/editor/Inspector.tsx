// The panel beside the stage, where what is selected is adjusted. It shows one thing at a time: the theme
// (in the first window, its outline and everything that is the whole theme's); a component; one part of it.
// The trail at its top goes back up. In the Editor, whose list of layers is always there (LayerList.tsx), it
// starts at what is selected in that list: a component, a layer, the background, the theme's settings.
// Each is a few sections that fold, their values in a grid of labels and controls; a folded section says
// on its heading what values it holds.
import { useEffect, useLayoutEffect, useReducer, useRef, useState, type ReactNode } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, ChevronRight12Regular, MoreHorizontal16Regular, Person16Regular, Warning16Regular } from '@fluentui/react-icons';
import { ARRIVE, calm } from '../motion';
import { EDITOR } from '../native';
import { clearValues, edit, liveSet, pv, setValue, setValues, subscribePreview } from '../preview';
import { t as tr } from '../i18n';
import { getState, instOf, layerOf, multiPanel, openFeed, partsOn, select, setState, THEME_SETTINGS, useStore } from '../store';
import { lieText } from '../tilt';
import type { Group, Instance, Part, SceneControls, Setting, ThemeLayer } from '../types';
import { Button, Crumbs, cx, IconButton, Switch } from '../ui/controls';
import { useDraft } from './draft';
import { AdjustmentField, ChoiceField, NumberField, SettingField, ToggleField, viewFor, type View } from './fields';
import { adjustment, centreOf, clamp, cornersTo, geometry, isLaid, isReflectionLaid, KEEP_STEP, laidAt, offsetLimits, offsetsTiltedTo, offsetsTurnedTo, pinnedMargin, pinnedTo, placeCentre, planeCorners, planeHeldAt, roundTo, shownOffset, SIZE_STEP, valueOf, wholePlacement, type Geometry } from './geometry';
import { widthKept } from './keepon';
import { ShapePicture, Outline } from './Outline';
import { AreaView } from './AreaView';
import { areaRef, useAreaTool } from './areatool';
import { ChainView } from './BoneView';
import { useBoneTool } from './bonetool';
import { MeshView } from './MeshView';
import { EyesView } from './EyesView';
import { ShapeView } from './ShapeView';
import { CAMERA, canAnimate, chainOf, effectOf, isGround, sceneLayer } from './scene';
import { CameraView, FreeGround, GroundEffects, SceneLayerView } from './SceneView';
import { inLook, presetViewKey, shownIn } from './readymade';
import { OpenRow, Section, useSections, type Sections } from './sections';
import { GreetingView, MusicView, PluginSoundOff } from './sound';
import { OrderItems } from './stacking';
import { authored, AuthorSettings, ChangeWallpaper, sceneMenus, WallpaperFields, wallpaperFields } from './wallpaper';

const COMMON_TEXT = ['show', 'font', 'weight', 'size', 'color', 'opacity'];
// A backdrop's corners and padding shape a plate; a glow has neither.
const PLATE_ONLY = ['radius', 'padding-x', 'padding-y'];

/* --- the panel --- */
export function Inspector() {
  const s = useStore();
  const sel = s.sel;
  const inst = instOf(sel.inst);
  // In the Editor only a part is under what the list names.
  const layer = EDITOR ? sceneLayer(sel.inst) : undefined, effect = effectOf(layer, sel.part), chain = chainOf(layer, sel.part);
  // An effect is shown in its layer's stack, unfolded: the panel stays where it is.
  const depth = chain ? 2 : effect ? 0 : !inst ? 0 : sel.part ? (tiltPart(sel.part) && multiPanel(sel.inst) ? 3 : 2) : inst.id === 'wallpaper' || EDITOR ? 0 : 1;
  const bones = useBoneTool(), meshing = bones.on && bones.mode === 'mesh', shaping = bones.on && bones.mode === 'shapes';
  // An effect of the background is selected with the background's panel as it is, though it is that layer's.
  const area = useAreaTool().on, key = `${isGround(sel.inst) ? '' : sel.inst ?? ''}/${effect ? '' : sel.part ?? ''}/${area}/${meshing}/${shaping}`;
  const content = useRef<HTMLDivElement>(null);
  const shownDepth = useRef(depth);
  const shownKey = useRef(key);
  // Going down a level slides in from the right, going up from the left.
  useLayoutEffect(() => {
    if (key !== shownKey.current && content.current && !calm()) {
      const dx = depth > shownDepth.current ? 16 : depth < shownDepth.current ? -16 : 0;
      content.current.animate([{ opacity: 0, transform: `translateX(${dx}px)` }, { opacity: 1, transform: 'none' }], { duration: 180, easing: ARRIVE });
      content.current.parentElement?.scrollTo({ top: 0 });
    }
    shownDepth.current = depth;
    shownKey.current = key;
  }, [key, depth]);

  let view: ReactNode;
  if (area && areaRef()) view = <AreaView />;
  else if (inst && sel.part?.startsWith('g:')) view = <GroupView inst={inst as Instance} id={sel.part.slice(2)} />;
  else if (inst && sel.part && inst.id !== 'wallpaper' && tiltPart(sel.part)) view = <TiltView inst={inst as Instance} pk={tiltPart(sel.part)!} />;
  else if (inst && sel.part && inst.id === 'wallpaper' && inst.parts?.find(p => p.key === sel.part)?.page) view = <PluginPartView partKey={sel.part} />;
  else if (inst && inst.id === 'wallpaper' && sel.part?.startsWith('m:')) view = <SceneMenuView first={sel.part.slice(2)} />;
  else if (inst && sel.part) view = <PartView inst={inst} partKey={sel.part} />;
  else if (inst && inst.id !== 'wallpaper') view = <InstanceView inst={inst as Instance} />;
  else if (!EDITOR) view = <Overview />;
  else if (layer && effect) view = isGround(layer.id) ? <BackgroundView /> : <SceneLayerView layer={layer} />;
  else if (layer && chain) view = <ChainView layer={layer} chain={chain} />;
  else if (layer && meshing && layer.attributes.rig) view = <MeshView layer={layer} />;
  else if (layer && shaping && layer.attributes.rig) view = bones.shaping === 'eyes' ? <EyesView layer={layer} /> : <ShapeView layer={layer} />;
  else if (layer) view = <SceneLayerView layer={layer} />;
  else if (sel.inst === CAMERA) view = <CameraView />;
  else if (sel.inst === THEME_SETTINGS) view = <ThemeSettingsView />;
  else if (layerOf(sel.inst)) view = <LayerView layer={layerOf(sel.inst)!} />;
  else view = <BackgroundView />;
  return (
    <aside className="inspector" data-scrolls aria-label={tr('inspector.label')}>
      <div ref={content}>{view}</div>
    </aside>
  );
}

// Its heading: where what it shows is, from the list that has it on. In the Editor that list is beside the
// stage, and the trail starts after it: a name alone, until a part is open.
function Head({ path, children, sub }: { path: { label: string; go?: () => void }[]; children?: ReactNode; sub?: ReactNode }) {
  const trail = EDITOR ? path.slice(1) : path;
  return (
    <div className="ihead">
      <div className="top">
        {trail.length > 1 ? <Crumbs label={tr('inspector.crumbs')} items={trail} /> : <h2 className="ititle ellipsis">{trail[0]?.label}</h2>}
        {children}
      </div>
      {sub}
    </div>
  );
}
const inOutline = () => ({ label: tr('outline.title'), go: () => select(null) });
// The pages of what the wallpaper draws, which its fields open.
const underBackground = () => (EDITOR ? [inOutline(), { label: tr('outline.background'), go: () => select(null) }]
  : [{ label: tr('inspector.picture_section'), go: () => select(null) }]);

/* --- the theme as a whole --- */
// The first window's: the outline, then the picture's fields and what is the whole theme's.
function Overview() {
  const s = useStore();
  const sections = useSections('overview', ['outline', 'picture', 'author', 'material']);
  const t = s.open!;
  return (
    <>
      <Head path={[{ label: t.name }]} />
      <Section value="outline" title={tr(s.themePage === 'sign-in' ? 'inspector.components' : 'outline.title')} sections={sections}>
        {s.themePage === 'sign-in' ? <SignInList /> : <Outline />}
      </Section>
      {t.wallpaper.kind !== 'none' && (
        <Section value="picture" title={tr('inspector.picture_section')} sections={sections}><WallpaperFields /></Section>
      )}
      {authored(t.wallpaper) && <Section value="author" title={tr('inspector.author_settings')} sections={sections}><AuthorSettings /></Section>}
      <ThemeSections sections={sections} />
    </>
  );
}

// The Editor's, from the foot of its list.
function ThemeSettingsView() {
  const sections = useSections('theme', ['material', 'wake', 'music', 'greeting']);
  return (
    <>
      <Head path={[inOutline(), { label: tr('layers.theme') }]} />
      <ThemeSections sections={sections} />
    </>
  );
}

function ThemeSections({ sections }: { sections: Sections }) {
  const t = useStore().open!, scene = t.wallpaper.scene;
  return (
    <>
      <Section value="material" title={tr('inspector.material')} sections={sections}>
        <div className="props">
          <ChoiceField id="theme-material" label={tr('inspector.material.plates')} detail={tr('inspector.material.plates.detail')} value={t.material} modified={t.materialModified}
            options={[{ value: '', label: tr('inspector.material.own') }, ...t.materials.options]}
            write={v => edit('material', { value: v })} onReset={() => edit('material', { value: t.ownMaterial })} />
        </div>
      </Section>
      {/* How the lock screen gives way to the sign-in screen when a key or a click wakes it. The
          lock-screen preview plays it. */}
      <Section value="wake" title={tr('inspector.wake')} sections={sections}>
        <div className="props">
          <ChoiceField id="wake-style" label={tr('inspector.wake.effect')} detail={tr('inspector.wake.effect.detail')} value={t.wake} modified={t.wakeModified}
            options={[{ value: 'fade', label: tr('inspector.wake.fade') }, { value: 'zoom', label: tr('inspector.wake.zoom') }, { value: 'slide', label: tr('inspector.wake.slide') }, { value: 'cut', label: tr('inspector.wake.cut') }]}
            write={v => edit('wake', { value: v })} onReset={() => edit('wake', { value: t.ownWake })} />
          {t.wake !== 'cut' && (
            <NumberField id="wake-seconds" label={tr('inspector.duration')} min={0.1} max={2} step={0.05} value={String(t.wakeSeconds)} modified={t.wakeSecondsModified}
              view={{ factor: 1, digits: 2, unit: () => tr('unit.seconds') }}
              write={(v, gesture) => edit('wakeSeconds', { value: v, ...(gesture ? { gesture } : {}) })}
              onReset={() => edit('wakeSeconds', { value: t.ownWakeSeconds })} />
          )}
        </div>
      </Section>
      <Section value="music" title={tr('inspector.music')} sections={sections}>
        {/* The logon screen plays no background music with a plugin, which plays its own sound (overlay/src/plan.cpp). */}
        {t.plugin ? <p className="inote">{tr('inspector.music.plugin')}</p> : <MusicView m={t.music} web={!!scene?.web} />}
      </Section>
      <Section value="greeting" title={tr('inspector.greeting')} sections={sections}>
        <GreetingView g={t.greeting} />
      </Section>
    </>
  );
}

/* --- the Editor: the background, a layer --- */
function BackgroundView() {
  const sections = useSections('background', ['look']);
  const t = useStore().open!, wp = t.wallpaper;
  return (
    <>
      <Head path={[inOutline(), { label: tr('outline.background') }]}
        sub={<div className="sub"><span className="t-cap3 ellipsis num" title={wp.name}>{[wp.name, wp.meta].filter(Boolean).join(' · ')}</span></div>}>
        <ChangeWallpaper />
      </Head>
      {wp.kind !== 'none' && <Section value="look" title={tr('inspector.look')} sections={sections}><WallpaperFields /><FreeGround /></Section>}
      {canAnimate() && <GroundEffects />}
    </>
  );
}

function LayerView({ layer }: { layer: ThemeLayer }) {
  return (
    <>
      <Head path={[inOutline(), { label: layer.name }]} sub={<div className="sub"><span className="t-cap3 ellipsis">{tr('outline.layer')}</span></div>}>
        <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
          <MenuTrigger disableButtonEnhancement>
            <IconButton size="sm" label={tr('theme.more_named', { name: layer.name })} tip={tr('common.more')} icon={<MoreHorizontal16Regular />} />
          </MenuTrigger>
          <MenuPopover className="menu"><MenuList><OrderItems id={layer.id} /></MenuList></MenuPopover>
        </Menu>
      </Head>
      <div className="ibody">
        {layer.picture && <ShapePicture layer={layer} height={288} className="layer-large" />}
        <p className="inote">{tr('outline.layer.detail')}</p>
      </div>
    </>
  );
}

/* --- the components --- */
// Under a component's name: only what is worth knowing, that it is missing or who made it; that it
// is built in, hidden or changed shows elsewhere (its switch, the reset buttons).
const describe = (i: Instance) =>
  i.missing ? tr('inspector.missing') : !i.builtIn && i.author ? tr('inspector.by', { author: i.author }) : '';

/* --- a plugin's group that is a page of its own, opened from its row --- */
function SceneMenuView({ first }: { first: string }) {
  const sections = useSections('scene-menu', ['look']);
  const settings = getState().open?.wallpaper.scene?.settings ?? [];
  const menu = sceneMenus(settings).find(m => m.first === first);
  if (!menu) return null;
  const keys = menu.settings.map(st => st.id);
  return (
    <>
      <Head path={[...underBackground(), { label: menu.label }]} />
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <PluginSoundOff settings={menu.settings} />
        <div className="props">{wallpaperFields(menu.settings, false)}</div>
      </Section>
      <div className="ifoot">
        <Button size="sm" disabled={!menu.settings.some(st => st.modified)} onClick={() => clearValues('wallpaper', keys)}>{tr('inspector.reset_part', { name: menu.label })}</Button>
      </div>
    </>
  );
}

// What is on the sign-in page: the parts the plugin's program draws there, which the person moves
// and sizes as components but neither adds, hides nor removes. The plugin's own settings for them
// are among the wallpaper's.
function SignInList() {
  const s = useStore();
  const parts = partsOn('sign-in');
  const addable = (s.open?.wallpaper.scene?.addable ?? []).filter(a => a.page === 'sign-in');
  const hoverOn = (key: string, on: boolean) =>
    setState({ hover: on ? { inst: 'wallpaper', pk: key } : getState().hover?.pk === key ? null : getState().hover });
  return (
    <>
      <div className="list">
        {parts.map(p => (
          <div key={p.key} className={cx('item', s.hover?.inst === 'wallpaper' && s.hover.pk === p.key && 'hover')}
            onPointerEnter={() => hoverOn(p.key, true)} onPointerLeave={() => hoverOn(p.key, false)}>
            <button type="button" className="go" onClick={() => select('wallpaper', p.key)}>
              <span className="ic"><Person16Regular /></span>
              <span className="tx">
                <span className="ellipsis">{p.label}</span>
                <small className="ellipsis">{tr(p.auto ? 'inspector.part.auto' : 'inspector.part.placed')}</small>
              </span>
              <ChevronRight12Regular className="chev" />
            </button>
          </div>
        ))}
      </div>
      {/* A part there is room for another of, such as a second character. */}
      {addable.length > 0 && (
        <div className="adds">
          {addable.map(a => (
            <Button key={a.part} size="sm" variant="ghost" icon={<Add16Regular />} onClick={() => edit('addPart', { part: a.part })}>
              {tr('inspector.part.add', { name: a.label })}
            </Button>
          ))}
        </div>
      )}
      <p className="inote">{tr('inspector.sign_in.note')}</p>
    </>
  );
}

/* --- a format 2 component's settings, laid out as its <settings> is --- */
// The settings in the order written, each switch with those written in it under it while it is in
// their state -- on, or off for those written while="off" -- and each choice with those written in
// the option chosen.
function settingFields(inst: Instance, list: Setting[], viewKey?: (st: Setting) => string | undefined) {
  const out: ReactNode[] = [];
  for (const st of list) {
    if (st.parent) continue;
    out.push(<SettingField key={st.id} instId={inst.id} setting={st} viewKey={viewKey?.(st)} onReset={k => clearValues(inst.id, k)} />);
    if (st.kind !== 'toggle' && st.kind !== 'choice') continue;
    const shown = (c: Setting) => (st.kind === 'toggle' ? (st.value === 'on') !== !!c.whileOff : c.whileOption === st.value);
    for (const c of list)
      if (c.parent === st.id && shown(c))
        out.push(<SettingField key={c.id} instId={inst.id} setting={c} sub viewKey={viewKey?.(c)} onReset={k => clearValues(inst.id, k)} />);
  }
  return out;
}

// A group's settings; a ready-made group's that mean something now.
function groupFields(inst: Instance, g: Group) {
  const list = (inst.settings || []).filter(st => st.groupId === g.id);
  const laid = g.preset === 'reflection' ? (inst.parts || []).find(p => isReflectionLaid(inst.id, p.key)) : undefined;
  const fields = settingFields(inst, shownIn(g, list, !!laid), st => presetViewKey(g, st));
  if (laid) fields.push(<ReflectionToggle key="laid" instId={inst.id} pk={laid.key} />);
  return fields;
}

// The card of a ready-made <animation/>: its effect, then how long the panel's entrance waits, which the
// person may set for any format 2 panel (p1.delay), and its duration. The group's own delay is how the
// component comes in and is not offered beside it, unless it was changed here before (shownIn).
function animationFields(inst: Instance, g: Group, single: boolean) {
  const fields = groupFields(inst, g);
  if (single && adjustment(inst.id, 'p1.delay')) fields.splice(Math.min(1, fields.length), 0, <PanelField key="p1.delay" instId={inst.id} pk="p1" attr="delay" />);
  return fields;
}

/* --- one component --- */
function InstanceView({ inst }: { inst: Instance }) {
  // What it shows starts open, as how it looks does: the switches that show or hide its parts, and
  // a format 2 component's group of them (`<group id="content">`, a card of its own).
  const sections = useSections('component', ['look', 'content', 'g:content', 'layout', 'parts']);
  // A single panel's own adjustments are on this page, so its row is left out.
  const parts = (inst.parts || []).filter(p => (inst.panels ?? 1) > 1 || p.key.includes('.'));
  // A format 2 component's groups: cards of their own, and rows of the Properties card; or among how it looks.
  const valueOf = (key: string) => inst.settings?.find(st => st.id === key)?.value;
  const groups = (inst.groups || []).filter(g => !g.whileChosen || valueOf(g.whileChosen.id) === g.whileChosen.option);
  const looks = groups.filter(inLook);
  const cards = groups.filter(g => !g.properties && !inLook(g));
  const rows = groups.filter(g => g.properties && !inLook(g));
  // How it looks first, then what it shows: switches that only show or hide parts of it.
  const own = (inst.settings || []).filter(st => !st.groupId && !st.folded && !st.content);
  const content = (inst.settings || []).filter(st => !st.folded && st.content);
  // Everything the component's reset puts back: its settings, the values its switches turn on and the
  // values its settings stand for, its parts, and values it no longer takes.
  const keys = [
    ...(inst.settings || []).flatMap(st => [st.id, ...(st.strength ? [st.strength.key] : []), ...(st.adjusts ? [st.adjusts] : [])]),
    ...(inst.parts || []).flatMap(p => p.adjustments.map(a => a.key)),
    ...(inst.stale || []),
  ];
  const single = (inst.panels ?? 1) === 1;
  return (
    <>
      <Head path={[inOutline(), { label: inst.label }]} sub={<>
        <div className="sub">
          <span className="t-cap3 ellipsis">{describe(inst) || (EDITOR ? tr('outline.component') : '')}</span>
          {/* In the Editor, on its row of the list. */}
          {!EDITOR && (
            <label className="showsw">
              {tr('inspector.show')}
              <Switch checked={inst.visible} onChange={on => edit('visible', { instance: inst.id, on })} />
            </label>
          )}
        </div>
        {/* What the component keeps for the person is filled in on the Feed page, for every placement of it. */}
        {inst.feed && (
          <div className="sub">
            <button type="button" className="link feedlink" onClick={() => openFeed(inst.ref)}>{tr('feed.edit')}</button>
          </div>
        )}
      </>}>
        <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
          <MenuTrigger disableButtonEnhancement>
            <IconButton size="sm" label={tr('theme.more_named', { name: inst.label })} tip={tr('common.more')} icon={<MoreHorizontal16Regular />} />
          </MenuTrigger>
          <MenuPopover className="menu">
            <MenuList>
              <OrderItems id={inst.id} />
              <MenuDivider />
              <MenuItem disabled={!inst.modified} onClick={() => clearValues(inst.id, keys)}>{tr('inspector.reset_component')}</MenuItem>
              {!inst.base && <MenuItem onClick={() => { select(null); edit('removeInstance', { instance: inst.id }); }}>{tr('inspector.remove')}</MenuItem>}
            </MenuList>
          </MenuPopover>
        </Menu>
      </Head>
      {inst.missing ? (
        <div className="ibody">
          <div className="notice"><Warning16Regular /><span>{tr('inspector.missing_file')}</span></div>
        </div>
      ) : (
        // What a component looks like and what it shows come first, then its parts one by one; how
        // its lines sit together follows, and where it is (mostly set by dragging it on the stage)
        // and how it comes in are folded until opened. Its opacity as a whole ends the first
        // section, apart from the settings of its own, so that it is not taken for one of them.
        <>
          {(single || own.length + looks.length > 0) && (
            <Section value="look" title={tr('inspector.look')} sections={sections}>
              <div className="props">
                {single && <PanelField instId={inst.id} pk="p1" attr="size" />}
                {single && <PanelField instId={inst.id} pk="p1" attr="width" />}
                {single && <PanelField instId={inst.id} pk="p1" attr="height" />}
                {settingFields(inst, own)}
                {looks.map(g => groupFields(inst, g))}
                {single && <PanelField instId={inst.id} pk="p1" attr="opacity" label={tr('inspector.component_opacity')} />}
              </div>
            </Section>
          )}
          {content.length > 0 && (
            <Section value="content" title={tr('inspector.content')} sections={sections}>
              <div className="props">
                {content.map(st => <SettingField key={st.id} instId={inst.id} setting={st} onReset={k => clearValues(inst.id, k)} />)}
              </div>
            </Section>
          )}
          {cards.map(g => (
            <Section key={g.id} value={'g:' + g.id} title={g.label} sections={sections}>
              <div className="props">{g.preset === 'animation' ? animationFields(inst, g, single) : groupFields(inst, g)}</div>
            </Section>
          ))}
          {(parts.length + rows.length > 0 || (single && tiltsOf(inst.id, 'p1').length > 0)) && (
            <Section value="parts" title={tr('inspector.parts')} sections={sections}>
              <div className="list">
                {parts.map(p => {
                  const show = p.adjustments.find(a => a.key === p.key + '.show');
                  return <OpenRow key={p.key} title={p.label} onOpen={() => select(inst.id, p.key)}
                    shown={show?.value !== 'false'} onShow={show && (on => setValue(inst.id, show.key, on ? 'true' : 'false'))} />;
                })}
                {rows.map(g => (
                  <OpenRow key={'g:' + g.id} title={g.label} onOpen={() => select(inst.id, 'g:' + g.id)}
                    shown={!g.toggle || valueOf(g.toggle) === 'on'} onShow={g.toggle ? (on => setValue(inst.id, g.toggle, on ? 'on' : 'off')) : undefined} />
                ))}
                {single && <TiltRow instId={inst.id} pk="p1" />}
              </div>
            </Section>
          )}
          {single && holdsText(inst, 'p1') && (
            <Section value="layout" title={tr('inspector.layout')} sections={sections}>
              <LayoutFields inst={inst} pk="p1" />
            </Section>
          )}
          {single && (
            <Section value="place" title={tr('inspector.place')} sections={sections}>
              <PlaceFields instId={inst.id} pk="p1" />
            </Section>
          )}
          {single && adjustment(inst.id, 'p1.enter') && (
            <Section value="enter" title={tr('inspector.enter')} sections={sections}>
              <EnterFields instId={inst.id} pk="p1" />
            </Section>
          )}
          {/* A format 2 component whose author offers no <animation/> card still has its entrance's wait. */}
          {single && !adjustment(inst.id, 'p1.enter') && adjustment(inst.id, 'p1.delay') && !cards.some(g => g.preset === 'animation') && (
            <Section value="enter" title={tr('inspector.enter')} sections={sections}>
              <div className="props"><PanelField instId={inst.id} pk="p1" attr="delay" /></div>
            </Section>
          )}
        </>
      )}
    </>
  );
}

/* --- one group of a format 2 component's settings, opened from its Properties card --- */
function GroupView({ inst, id }: { inst: Instance; id: string }) {
  const sections = useSections('group', ['look']);
  const g = inst.groups?.find(x => x.id === id);
  if (!g) return null;
  // How the reflection is laid on the stage is put back with the rest of it.
  const laid = g.preset === 'reflection' ? (inst.parts || []).flatMap(p => adjustment(inst.id, p.key + '.reflection-plane') ?? []).filter(a => a.modified) : [];
  const keys = [...(inst.settings || []).filter(st => st.groupId === id).map(st => st.id), ...laid.map(a => a.key)];
  return (
    <>
      <Head path={[inOutline(), { label: inst.label, go: () => select(inst.id) }, { label: g.label }]} />
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <div className="props">{groupFields(inst, g)}</div>
      </Section>
      <div className="ifoot">
        <Button size="sm" disabled={!g.modified && !laid.length} onClick={() => clearValues(inst.id, keys)}>{tr('inspector.reset_part', { name: g.label })}</Button>
      </div>
    </>
  );
}

/* --- how a format 2 panel is tilted and seen in perspective, opened from the Properties card --- */
// Its page is that of a part of the panel: p1.tilt. Any panel has one, whatever its component offers.
const tiltPart = (part: string | null) => /^(p\d+)\.tilt$/.exec(part ?? '')?.[1];
const tiltsOf = (instId: string, pk: string) => ['rotate-y', 'rotate-x', 'perspective'].map(k => adjustment(instId, `${pk}.${k}`)).filter(a => !!a);

const TiltRow = ({ instId, pk }: { instId: string; pk: string }) =>
  tiltsOf(instId, pk).length > 0 && <OpenRow title={tr('inspector.transform3d')} onOpen={() => select(instId, pk + '.tilt')} />;

// Whether its reflection is laid by its far corners, on the stage, in place of its angle, perspective and skew.
function ReflectionToggle({ instId, pk }: { instId: string; pk: string }) {
  const { g } = useKeeping(instId, pk);
  return (
    <ToggleField id={`lay-${instId}-${pk}`} label={tr('inspector.lay_reflection')} value={isReflectionLaid(instId, pk)}
      write={on => setValue(instId, pk + '.reflection-plane', on && g?.mirror ? lieText(g.mirror.lie, g.em) : 'none')} />
  );
}

// Its angles (p1.rotate-y, p1.rotate-x) and how strongly they show perspective (p1.perspective), which is offered
// once it is tilted; or its four corners (p1.plane), dragged on the stage or set here in percent of its display.
// Its middle stays where it is as its angles change.
const CORNERS = ['inspector.corner.nw', 'inspector.corner.ne', 'inspector.corner.se', 'inspector.corner.sw'] as const;
function TiltView({ inst, pk }: { inst: Instance; pk: string }) {
  const sections = useSections('group', ['look']);
  const { draft, g, keeping } = useKeeping(inst.id, pk);
  const plane = adjustment(inst.id, pk + '.plane'), mirror = adjustment(inst.id, pk + '.reflection-plane'), laid = isLaid(inst.id, pk);
  const tilts = tiltsOf(inst.id, pk), panel = inst.parts?.find(p => p.key === pk), name = tr('inspector.transform3d');
  const at = (attr: string) => +(draft?.[`${pk}.${attr}`] ?? valueOf(inst.id, `${pk}.${attr}`)) || 0;
  const tilted = !!at('rotate-x') || !!at('rotate-y');
  // What else is set as it is first tilted, so that it stays as wide as it is drawn: a spectrum's width.
  const setting = (id: string) => +(inst.settings?.find(s => s.id === id)?.value ?? 0) || 1;
  const asDrawn = (): Record<string, string> => {
    const width = g && !g.tilt && inst.ref === 'spectrum' ? widthKept(setting('width'), setting('spectrum.height'), g.fr.width, g.em) : null;
    return width ? { width } : {};
  };
  const write = (values: Record<string, string>, gesture?: number) => {
    const to = (attr: string) => +(values[`${pk}.${attr}`] ?? valueOf(inst.id, `${pk}.${attr}`)) || 0;
    const size = +valueOf(inst.id, pk + '.size') || 10;
    if (to('rotate-x') || to('rotate-y')) values = { ...values, ...asDrawn() };
    keeping(values, g => offsetsTiltedTo(g, size, to('rotate-x'), to('rotate-y'), to('perspective')), gesture);
  };
  const byAngles = { [pk + '.plane']: 'none', [pk + '.reflection-plane']: 'none' };
  // From how it is seen now, whichever way.
  const lay = () => setValues(inst.id, { [pk + '.plane']: g ? laidAt(g).plane : '1 0 0 1 0 0', ...asDrawn() });
  const corner = (i: number, across: boolean, v: number, gesture?: number) => keeping({}, g => cornersTo(g, planeCorners(g).map((p, j) =>
    (j !== i ? p : across ? { x: g.f.left + (v / 100) * g.W, y: p.y } : { x: p.x, y: g.f.top + (v / 100) * g.H }))), gesture);
  const quad = laid && g ? planeCorners(g) : null;
  const planes = [plane, mirror].filter(a => !!a);
  return (
    <>
      <Head path={[inOutline(), { label: inst.label, go: () => select(inst.id) },
        ...(multiPanel(inst.id) && panel ? [{ label: panel.label, go: () => select(inst.id, pk) }] : []), { label: name }]} />
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <div className="props">
          {plane && (
            <ChoiceField id={`tilt-${inst.id}-${pk}`} label={tr('inspector.tilt_by')} value={laid ? 'corners' : 'angles'} modified={false} onReset={() => {}}
              options={[{ value: 'angles', label: tr('inspector.tilt_by.angles') }, { value: 'corners', label: tr('inspector.tilt_by.corners') }]}
              write={v => (v === 'corners') !== laid && (laid ? write(byAngles) : lay())} />
          )}
          {laid && g?.mirror && <ReflectionToggle instId={inst.id} pk={pk} />}
          {!laid && tilts.filter(a => tilted || a.modified || !a.key.endsWith('.perspective')).map(a => (
            <PanelNumber key={a.key} instId={inst.id} a={a} value={draft?.[a.key]} write={(v, gesture) => write({ [a.key]: v }, gesture)} />
          ))}
        </div>
      </Section>
      {quad && g && (
        <Section value="corners" title={tr('inspector.corners')} sections={sections}>
          <div className="props">
            {CORNERS.flatMap((name, i) => [true, false].map(across => (
              <NumberField key={name + across} id={`corner-${inst.id}-${pk}-${i}-${across ? 'x' : 'y'}`} min={-50} max={150} step={0.01}
                label={tr(across ? 'inspector.corner_x' : 'inspector.corner_y', { corner: tr(name) })}
                value={(across ? ((quad[i].x - g.f.left) / g.W) * 100 : ((quad[i].y - g.f.top) / g.H) * 100).toFixed(2)} modified={false} onReset={() => {}}
                view={{ factor: 1, digits: 2, unit: () => tr(across ? 'unit.screen_width' : 'unit.screen_height') }}
                write={(v, gesture) => corner(i, across, +v, gesture)} />
            )))}
          </div>
        </Section>
      )}
      <div className="ifoot">
        <Button size="sm" disabled={![...tilts, ...planes].some(a => a.modified)} onClick={() => write(Object.fromEntries([...tilts, ...planes].map(a => [a.key, a.own ?? a.value])))}>{tr('inspector.reset_part', { name })}</Button>
      </div>
    </>
  );
}

/* --- one part: a text, a panel, its shadow or backdrop; or a layer of a scene --- */
function PartView({ inst, partKey }: { inst: Instance | SceneControls; partKey: string }) {
  const kind = /^p\d+\.l\d+\.t\d+$/.test(partKey) ? 'text' : /^p\d+$/.test(partKey) ? 'panel' : 'other';
  const sections = useSections(kind === 'text' ? 'text' : kind === 'panel' ? (inst.id === 'wallpaper' ? 'layer' : 'panel') : 'part',
    kind === 'text' ? ['common'] : ['look', 'parts', 'layout', 'place']);
  const pt: Part | undefined = inst.parts?.find(p => p.key === partKey);
  if (!pt) return null;
  const attr = (key: string) => key.split('.').pop() || '';
  const field = (a: Part['adjustments'][number]) => <AdjustmentField key={a.key} instId={inst.id} a={a} onReset={() => clearValues(inst.id, [a.key])} />;
  const path = inst.id === 'wallpaper'
    ? [...underBackground(), { label: pt.label }]
    : [inOutline(), { label: inst.label, go: () => select(inst.id) }, { label: pt.label }];
  let body: ReactNode;
  if (kind === 'text') {
    const common = pt.adjustments.filter(a => COMMON_TEXT.includes(attr(a.key)) && a.key.startsWith(pt.key + '.'));
    const more = pt.adjustments.filter(a => !common.includes(a));
    body = (
      <>
        <Section value="common" title={tr('inspector.common')} sections={sections}><div className="props">{common.map(field)}</div></Section>
        {more.length > 0 && <Section value="more" title={tr('common.more')} sections={sections}><div className="props">{more.map(field)}</div></Section>}
      </>
    );
  } else if (kind === 'panel') {
    const look = inst.id === 'wallpaper' ? pt.adjustments.filter(a => ['opacity', 'visible'].includes(attr(a.key))) : [];
    body = (
      <>
        <Section value="look" title={tr('inspector.look')} sections={sections}>
          <div className="props">
            <PanelField instId={inst.id} pk={pt.key} attr="size" />
            <PanelField instId={inst.id} pk={pt.key} attr="width" />
            <PanelField instId={inst.id} pk={pt.key} attr="height" />
            {inst.id !== 'wallpaper' && <PanelField instId={inst.id} pk={pt.key} attr="opacity" />}
            {look.map(field)}
            {inst.id === 'wallpaper' && <PanelField instId={inst.id} pk={pt.key} attr="align" />}
          </div>
        </Section>
        {inst.id !== 'wallpaper' && tiltsOf(inst.id, pt.key).length > 0 && (
          <Section value="parts" title={tr('inspector.parts')} sections={sections}>
            <div className="list"><TiltRow instId={inst.id} pk={pt.key} /></div>
          </Section>
        )}
        {inst.id !== 'wallpaper' && holdsText(inst as Instance, pt.key) && (
          <Section value="layout" title={tr('inspector.layout')} sections={sections}>
            <LayoutFields inst={inst as Instance} pk={pt.key} />
          </Section>
        )}
        <Section value="place" title={tr('inspector.place')} sections={sections}><PlaceFields instId={inst.id} pk={pt.key} /></Section>
        {inst.id !== 'wallpaper' && adjustment(inst.id, pt.key + '.enter') && (
          <Section value="enter" title={tr('inspector.enter')} sections={sections}><EnterFields instId={inst.id} pk={pt.key} /></Section>
        )}
        {/* A format 2 panel's: how long its entrance waits; how it comes in is the component's <animation/> card. */}
        {inst.id !== 'wallpaper' && !adjustment(inst.id, pt.key + '.enter') && adjustment(inst.id, pt.key + '.delay') && (
          <Section value="enter" title={tr('inspector.enter')} sections={sections}>
            <div className="props"><PanelField instId={inst.id} pk={pt.key} attr="delay" /></div>
          </Section>
        )}
      </>
    );
  } else {
    const glow = pt.adjustments.find(a => a.key === pt.key + '.shape')?.value === 'glow';
    const shown = pt.adjustments.filter(a => !(glow && PLATE_ONLY.includes(attr(a.key))));
    body = <Section value="look" title={tr('inspector.look')} sections={sections}><div className="props">{shown.map(field)}</div></Section>;
  }
  return (
    <>
      <Head path={path} />
      {body}
      <div className="ifoot">
        <Button size="sm" disabled={!pt.modified} onClick={() => clearValues(inst.id, pt.adjustments.map(a => a.key))}>{tr('inspector.reset_part', { name: pt.label })}</Button>
      </div>
    </>
  );
}

// A part a plugin's program draws (plugin.xml <part>): its size and where it is, as a panel's, until
// moved or sized the program's own choice. Putting it back gives it back to the program.
function PluginPartView({ partKey }: { partKey: string }) {
  const sections = useSections('plugin-part', ['own', 'look', 'place']);
  const draft = useDraft('wallpaper');
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const pt = getState().open?.wallpaper.scene?.parts.find(p => p.key === partKey);
  if (!pt) return null;
  const size = adjustment('wallpaper', partKey + '.size');
  const g = pv.width ? geometry('wallpaper', partKey, 1, { width: pv.width, height: pv.height }, getState().screen) : null;
  // The height it is drawn at while its program places it; none until the program has drawn it.
  const shown = draft?.[partKey + '.size'] ?? (size?.value || (g ? String(roundTo((g.r.height / g.H) * 100, SIZE_STEP)) : ''));
  const keys = ['anchor', 'offset-x', 'offset-y', 'size'].map(k => partKey + '.' + k);
  const write = (v: number | string, gesture?: number) => {
    const set = { [partKey + '.size']: String(v) };
    const values = g ? wholePlacement('wallpaper', partKey, g, set) : set;
    if (gesture) liveSet('wallpaper', values, gesture);
    else setValues('wallpaper', values);
  };
  return (
    <>
      <Head path={[{ label: tr('inspector.components'), go: () => select(null) }, { label: pt.label }]} />
      {(pt.settings?.length ?? 0) > 0 && (
        <Section value="own" title={tr('inspector.part.settings')} sections={sections}>
          <div className="props">
            {pt.settings!.map(st => <SettingField key={st.id} instId="wallpaper" setting={st} onReset={() => clearValues('wallpaper', [st.id])} />)}
          </div>
        </Section>
      )}
      <Section value="look" title={tr('inspector.look')} sections={sections}>
        <div className="props">
          {size && shown !== '' && (
            <NumberField id={'part-' + partKey + '-size'} label={size.label} min={size.min} max={size.max} step={size.step} value={shown}
              modified={!pt.auto} view={{ factor: 1, digits: 1, unit: () => tr('unit.screen_height') }} proportional
              write={write} onReset={() => clearValues('wallpaper', keys)} />
          )}
        </div>
        {pt.auto && <p className="inote">{tr('inspector.part.auto.detail')}</p>}
      </Section>
      <Section value="place" title={tr('inspector.place')} sections={sections}><PlaceFields instId="wallpaper" pk={partKey} /></Section>
      <div className="ifoot">
        <Button size="sm" disabled={!pt.modified} onClick={() => clearValues('wallpaper', keys)}>{tr('inspector.reset_part', { name: pt.label })}</Button>
        {pt.removable && (
          <Button size="sm" onClick={() => { select(null); edit('removePart', { instance: partKey }); }}>{tr('inspector.part.remove', { name: pt.label })}</Button>
        )}
      </div>
    </>
  );
}

// One of a panel's own adjustments (its size, how its lines align), showing what a resize on the
// stage is about to set while it is under way. `label` names it where its own name is not enough.
function PanelField({ instId, pk, attr, label }: { instId: string; pk: string; attr: string; label?: string }) {
  const draft = useDraft(instId);
  const a = adjustment(instId, pk + '.' + attr);
  if (!a) return null;
  return <AdjustmentField instId={instId} a={{ ...a, label: label ?? a.label, value: draft?.[a.key] ?? a.value }} onReset={() => clearValues(instId, [a.key])} />;
}

// How a panel's lines sit together, in one place: how they align, whether a text that may hang
// beside the others (an AM/PM marker beside the numbers) is left out of the alignment or counted
// in it, and how far each line is from the one above. Counting the marker in centres the date
// under the whole first line, and the stage's snap lines then take the panel's full width. The
// same values are also on each text's own page.
// Whether a panel's lines hold any text: one that holds only a spectrum has nothing to line up.
const holdsText = (inst: Instance, pk: string) => (inst.parts || []).some(p => p.key.startsWith(pk + '.l') && /\.t\d+$/.test(p.key));

function LayoutFields({ inst, pk }: { inst: Instance; pk: string }) {
  const draft = useDraft(inst.id);
  const rows: { label: string; a: Part['adjustments'][number] }[] = [];
  for (const p of inst.parts || []) {
    if (!p.key.startsWith(pk + '.')) continue;
    for (const a of p.adjustments) {
      if (a.key.endsWith('.hang')) rows.push({ label: p.label, a });
      else if (/\.l\d+\.gap$/.test(a.key)) rows.push({ label: tr('inspector.line_gap_of', { name: p.label }), a });
    }
  }
  const align = adjustment(inst.id, pk + '.align');
  return (
    <div className="props">
      {align && <AdjustmentField instId={inst.id} a={{ ...align, value: draft?.[align.key] ?? align.value }} onReset={() => clearValues(inst.id, [align.key])} />}
      {rows.map(({ label, a }) => (
        <AdjustmentField key={a.key} instId={inst.id} a={{ ...a, label }} onReset={() => clearValues(inst.id, [a.key])} />
      ))}
    </div>
  );
}

// How a panel comes in on the logon screen once the wallpaper is up: its way in, how long it
// waits, how long it takes. The lock-screen preview plays it.
function EnterFields({ instId, pk }: { instId: string; pk: string }) {
  const how = adjustment(instId, pk + '.enter');
  const at = (attr: string) => adjustment(instId, pk + '.' + attr);
  return (
    <div className="props">
      {['enter', 'enter-delay', 'enter-duration'].map(attr => {
        const a = at(attr);
        if (!a || (attr === 'enter-duration' && how?.value === 'none')) return null;
        return <AdjustmentField key={a.key} instId={instId} a={a} onReset={() => clearValues(instId, [a.key])} />;
      })}
    </div>
  );
}

const POSITION_VIEW = (unit: string): View => ({ factor: 1, digits: 1, unit: () => unit });

// A panel as it is on the stage now, where a gesture on the stage is taking it, and how to set values of it that
// would move its middle, with the offsets `keep` says hold that where it is. A slider held keeps it where it was
// when it was taken hold of: each step reckoned from the one before, whose picture may not have come yet, it would
// wander. Once one of its steps has moved the offsets, the ones after it say them too.
function useKeeping(instId: string, pk: string, off = false) {
  const draft = useDraft(instId);
  const [, redraw] = useReducer((x: number) => x + 1, 0);
  useEffect(() => subscribePreview(redraw), []);
  const g = pv.width && !off ? geometry(instId, pk, 1, { width: pv.width, height: pv.height }, getState().screen) : null;
  const held = useRef<{ gesture: number; g: Geometry | null; moved: boolean }>({ gesture: 0, g: null, moved: false });
  const keeping = (values: Record<string, string>, keep: (g: Geometry) => { ox: number; oy: number; plane?: string } | null, gesture = 0): void | false => {
    if (!gesture || held.current.gesture !== gesture) held.current = { gesture, g, moved: false };
    const h = held.current;
    if (h.g) {
      const o = keep(h.g), was = shownOffset(h.g);
      if (!o) return false;
      if (o.ox !== was.ox || o.oy !== was.oy) h.moved = true;
      if (h.moved) Object.assign(values, { [pk + '.offset-x']: String(o.ox), [pk + '.offset-y']: String(o.oy) });
      if (o.plane) values[pk + '.plane'] = o.plane;
    }
    if (!Object.keys(values).length) return;
    if (gesture) liveSet(instId, values, gesture);
    else setValues(instId, values);
  };
  return { draft, g, keeping };
}

// A number of a panel's, written by `write`, also when it is put back, so that its middle stays then too; `value` is
// where a gesture on the stage is taking it.
function PanelNumber({ instId, a, value, write }: { instId: string; a: Part['adjustments'][number]; value?: string; write: (v: string, gesture?: number) => void }) {
  return (
    <NumberField id={`adj-${instId}-${a.key}`.replace(/\./g, '_')} label={a.label} detail={a.detail || undefined} min={a.min} max={a.max}
      step={a.step} value={value ?? a.value} modified={a.modified} view={viewFor(a.key, a.step)}
      write={(v, gesture) => write(String(v), gesture)} onReset={() => write(a.own ?? a.value)} />
  );
}

// Where a panel is: where the middle of its box is, in percent of its display, and for a component's
// panel how far it is turned about that middle (p1.rotate, also set by the knob on the stage; it turns
// about the point its anchor holds, so its offsets follow as the knob's do: offsetsTurnedTo). The
// anchor follows the position, as it does for a drag, unless the person pins the panel to one (p1.pin),
// when its position is said from there in percent of the display's height; lining a panel up with the
// display or with other panels is what the stage's snap lines are for. The margin from the
// display's edges and what it is pinned to are folded under a link; a pinned panel's position has its margin in it. While the panel is dragged, resized or turned on the stage,
// the fields show where it is going. A position may carry it partly past the display's edges, as long
// as a quarter of its box stays on the display in each direction (geometry.ts, edgeRange).
function PlaceFields({ instId, pk }: { instId: string; pk: string }) {
  const [more, setMore] = useState(false);
  const anchor = adjustment(instId, pk + '.anchor');
  const modified = ['anchor', 'offset-x', 'offset-y', 'pin'].some(k => adjustment(instId, pk + '.' + k)?.modified);
  const full = (useDraft(instId)?.[pk + '.anchor'] ?? (anchor ? anchor.value : 'top')) === 'full';
  const { draft, g, keeping } = useKeeping(instId, pk, full);
  const c = g ? centreOf(g) : null;
  // A plugin's part: placed whole the first time (geometry.ts wholePlacement), given back whole.
  const plugged = instId === 'wallpaper' && !!instOf(instId)?.parts?.find(p => p.key === pk)?.page;
  const put = (x: number | null, y: number | null, gesture?: number) => {
    if (!g) return;
    const p = placeCentre(g, x, y);
    const values = wholePlacement(instId, pk, g, { [pk + '.anchor']: p.anchor, [pk + '.offset-x']: String(p.ox), [pk + '.offset-y']: String(p.oy) });
    if (gesture) liveSet(instId, values, gesture);
    else setValues(instId, values);
  };
  const pin = instId !== 'wallpaper' ? adjustment(instId, pk + '.pin') : null, pinned = !!g?.pin;
  const placing = [pk + '.anchor', pk + '.offset-x', pk + '.offset-y', ...(pin ? [pin.key] : [])];
  // Held by another point of it, a panel its corners lay on a plane has that told about that point.
  const pinTo = (to: string) => {
    if (!g || !pin) return;
    const pins = to !== 'auto', p = pinnedTo(g, pins ? to : null);
    setValues(instId, { [pk + '.anchor']: p.anchor, [pk + '.offset-x']: String(p.ox), [pk + '.offset-y']: String(p.oy), [pin.key]: String(pins),
      ...(g.laid ? { [pk + '.plane']: planeHeldAt(g, p.anchor) } : {}) });
  };
  // Where a pinned panel is from what it is pinned to, and how far that can go.
  const from = g && pinned ? pinnedMargin(g) : null, lim = g && pinned ? offsetLimits(g) : null, at = g && pinned ? shownOffset(g) : null;
  const putFrom = (axis: 'x' | 'y', v: number, gesture?: number) => {
    if (!from || !lim) return;
    const [lo, hi] = axis === 'x' ? [lim.x0, lim.x1] : [lim.y0, lim.y1];
    const values = { [pk + '.offset-' + axis]: String(clamp(roundTo(v - from[axis], KEEP_STEP), lo, hi)) };
    if (gesture) liveSet(instId, values, gesture);
    else setValues(instId, values);
  };
  const fromAt = (axis: 'x' | 'y') => String(roundTo(from![axis] + +(draft?.[pk + '.offset-' + axis] ?? (axis === 'x' ? at!.ox : at!.oy)), KEEP_STEP));
  const reset = () => {
    if (!g?.laid) return clearValues(instId, [...placing, ...(plugged ? [pk + '.size'] : [])]);
    // Held by another point again, the plane its corners lay it on is told about that one.
    const own = Object.fromEntries(placing.map(key => adjustment(instId, key)).filter(a => !!a).map(a => [a.key, a.own ?? a.value]));
    setValues(instId, { ...own, [pk + '.plane']: planeHeldAt(g, own[pk + '.anchor'] ?? '') });
  };
  const margin = adjustment(instId, pk + '.margin');
  const turn = instId !== 'wallpaper' ? adjustment(instId, pk + '.rotate') : null;
  const turnTo = (v: string, gesture?: number) => turn && keeping({ [turn.key]: v }, g => offsetsTurnedTo(g, +v || 0), gesture);
  return (
    <div className="props">
      {instId === 'wallpaper' && !plugged && (
        <ToggleField id={`fill-${pk}`} label={tr('inspector.fill_picture')} value={full}
          write={on => (on ? setValue(instId, pk + '.anchor', 'full') : setValues(instId, { [pk + '.anchor']: 'center', [pk + '.offset-x']: '0', [pk + '.offset-y']: '0' }))} />
      )}
      {from && lim && (
        <>
          <NumberField id={`pos-${instId}-${pk}-x`} label={tr('inspector.x')} detail={tr('inspector.x.pinned')} min={roundTo(from.x + lim.x0, KEEP_STEP)} max={roundTo(from.x + lim.x1, KEEP_STEP)} step={0.1}
            value={fromAt('x')} modified={false} view={POSITION_VIEW(tr('unit.screen_height'))} write={(v, gesture) => putFrom('x', v, gesture)} onReset={reset} />
          <NumberField id={`pos-${instId}-${pk}-y`} label={tr('inspector.y')} detail={tr('inspector.y.pinned')} min={roundTo(from.y + lim.y0, KEEP_STEP)} max={roundTo(from.y + lim.y1, KEEP_STEP)} step={0.1}
            value={fromAt('y')} modified={false} view={POSITION_VIEW(tr('unit.screen_height'))} write={(v, gesture) => putFrom('y', v, gesture)} onReset={reset} />
        </>
      )}
      {c && !pinned && (
        <>
          <NumberField id={`pos-${instId}-${pk}-x`} label={tr('inspector.x')} detail={tr('inspector.x.detail')} min={c.x0} max={c.x1} step={0.1}
            value={draft?.['#x'] ?? String(clamp(c.x, c.x0, c.x1))} modified={false} view={POSITION_VIEW(tr('unit.screen_width'))}
            write={(v, gesture) => put(v, null, gesture)} onReset={reset} />
          <NumberField id={`pos-${instId}-${pk}-y`} label={tr('inspector.y')} detail={tr('inspector.y.detail')} min={c.y0} max={c.y1} step={0.1}
            value={draft?.['#y'] ?? String(clamp(c.y, c.y0, c.y1))} modified={false} view={POSITION_VIEW(tr('unit.screen_height'))}
            write={(v, gesture) => put(null, v, gesture)} onReset={reset} />
        </>
      )}
      {turn && <PanelNumber instId={instId} a={turn} value={draft?.[turn.key]} write={turnTo} />}
      {pin && anchor && g && (more || pinned) && (
        <ChoiceField id={`pin-${instId}-${pk}`} label={pin.label} detail={tr('inspector.pin.detail')} options={[{ value: 'auto', label: tr('inspector.pin.auto') }, ...anchor.options]}
          value={pinned ? anchor.value : 'auto'} modified={pin.modified} write={pinTo} onReset={() => pinTo(pin.own === 'true' ? anchor.own ?? anchor.value : 'auto')} />
      )}
      {!full && (margin || modified) && (
        <div className="pmore">
          {margin && !pinned && (
            <button type="button" className="link quietlink" aria-expanded={more} onClick={() => setMore(!more)}>
              {more ? tr('inspector.fewer') : tr(pin ? 'inspector.place_more' : 'inspector.margin_more')}
            </button>
          )}
          {modified && <button type="button" className="link" onClick={reset}>{tr('inspector.reset_place')}</button>}
        </div>
      )}
      {margin && !full && !pinned && more && <AdjustmentField instId={instId} a={margin} onReset={() => clearValues(instId, [margin.key])} />}
    </div>
  );
}
