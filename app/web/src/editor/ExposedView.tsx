// Beside the stage while the list of what the theme leaves to whoever uses it is open (ExposedList.tsx): the setting
// or group selected there. A setting's name, and its name in each of the settings app's languages (the theme page
// shows the one in the window's language, else the name); its kind, range, default and options; the group it is in
// and the setting it is shown under; where it is used, each place a row that goes there; and a value to try on the
// stage, which is the theme's no more than the preview under the stage is (exposed.ts).
import { useState } from 'react';
import { MenuItem } from '@fluentui/react-components';
import { Delete16Regular, Dismiss12Regular } from '@fluentui/react-icons';
import { LANGUAGES, t as tr } from '../i18n';
import { select, useStore } from '../store';
import type { SceneSetting, SettingPlace } from '../types';
import { Button, IconButton, NumberInput, Select, TextInput } from '../ui/controls';
import { conditionFor, conditionSources, exposedRows, groupKey, groupsOf, newOptionValue } from './exposedrows';
import { openExposed, selectExposed, tryValue, useExposed } from './exposed';
import { conditionText, KIND_NAMES } from './ExposedList';
import { ChoiceField, ColorField, GradientField, NumberField, Prop, ToggleField, type View } from './fields';
import { clipName, holderName, propertyName, trackLabel } from './keyframes';
import { CAMERA, edit, effectPart, scene } from './scene';
import { effectLabel, layerName, settingView } from './scenewords';
import { Section, useSections } from './sections';
import { Head } from './SceneView';

const decimals = (step: number) => Math.min(6, Math.max(0, -Math.floor(Math.log10(step) + 1e-9)));

export function ExposedView() {
  const s = useStore(), x = useExposed();
  const sc = s.project?.scene ?? null, settings = sc?.settings ?? [];
  const rows = exposedRows(settings, sc?.settingGroups ?? []);
  const row = rows.find(r => r.key === x.sel);
  let view;
  if (row?.kind === 'group') view = <GroupEdit label={row.id} />;
  else if (row) view = <SettingEdit key={row.id} st={settings.find(z => z.id === row.id)!} />;
  else view = <Head title={tr('exposed.title')} />;
  return (
    <aside className="inspector exposed-view" data-scrolls aria-label={tr('inspector.label')} data-own-keys>
      <div>{view}</div>
    </aside>
  );
}

/* --- a group --- */
function GroupEdit({ label }: { label: string }) {
  const sc = useStore().project?.scene ?? null, group = sc?.settingGroups?.find(g => g.label === label), words = group?.words ?? {};
  const sections = useSections('exposed-group', ['props']);
  const rename = async (to: string) => {
    if (!to.trim() || to === label) return;
    const a = await edit([{ do: 'settingGroup', label, to }]);
    if (a.ok) selectExposed(groupKey(to.trim()));
  };
  return (
    <>
      <Head title={label} menu={<MenuItem icon={<Delete16Regular />} onClick={() => void edit([{ do: 'settingGroupRemove', label }])}>{tr('exposed.group.remove')}</MenuItem>} />
      <Section value="props" title={tr('exposed.props')} sections={sections}>
        <div className="props">
          <Prop id="xg-name" label={tr('exposed.name')}><TextInput id="xg-name" size="sm" label={tr('exposed.name')} value={label} maxLength={40} onCommit={v => void rename(v)} /></Prop>
          {LANGUAGES.map(([lang, native]) => (
            <Prop key={lang} id={'xg-' + lang} label={native}>
              <TextInput id={'xg-' + lang} size="sm" label={native} value={words[lang] ?? ''} placeholder={label} maxLength={40}
                onCommit={v => { if (v !== (words[lang] ?? '')) void edit([{ do: 'settingGroup', label, words: { ...words, [lang]: v } }]); }} />
            </Prop>
          ))}
        </div>
      </Section>
    </>
  );
}

/* --- a setting --- */
// A number's units: those of the theme page where it is used, else as many decimals as its step has.
function viewOf(st: SceneSetting, preview: { id: string; uses?: unknown }[] | null): View & { step: number } {
  const p = preview?.find(z => z.id === st.id) as Parameters<typeof settingView>[0] | undefined;
  if (p?.uses) return settingView(p);
  const step = st.step || 0.01;
  return { factor: 1, digits: decimals(step), unit: () => '', step };
}

function SettingEdit({ st }: { st: SceneSetting }) {
  const s = useStore(), x = useExposed();
  const sc = s.project?.scene ?? null, settings = sc?.settings ?? [];
  const sections = useSections('exposed-setting', ['props', 'places', 'try']);
  const put = (values: Record<string, unknown>, gesture = 0): Promise<unknown> => edit([{ do: 'setting', id: st.id, ...values }], gesture ? { gesture, live: true } : {});
  const groups = groupsOf(settings, sc?.settingGroups ?? []);
  const view = viewOf(st, x.preview);
  const words = st.words ?? {};

  // The settings it can be shown under, each way.
  const conditions = [{ value: '', label: tr('exposed.when.always') }];
  for (const c of conditionSources(settings, st.id)) {
    if (c.kind === 'toggle') conditions.push({ value: conditionFor(c.id, 'on'), label: tr('exposed.when.on', { name: c.label }) }, { value: conditionFor(c.id, 'off'), label: tr('exposed.when.off', { name: c.label }) });
    else for (const o of c.options ?? []) conditions.push({ value: conditionFor(c.id, o.value), label: tr('exposed.when.is', { name: c.label, option: o.label }) });
  }
  if (st.when && !conditions.some(c => c.value === st.when)) conditions.push({ value: st.when, label: conditionText(st.when, settings) });

  const tried = x.trial[st.id];
  return (
    <>
      <Head title={st.label} menu={<MenuItem icon={<Delete16Regular />} onClick={() => void edit([{ do: 'settingRemove', id: st.id }])}>{tr('exposed.remove')}</MenuItem>} />
      <Section value="props" title={tr('exposed.props')} sections={sections}>
        <div className="props">
          <Prop id="xs-name" label={tr('exposed.name')}><TextInput id="xs-name" size="sm" label={tr('exposed.name')} value={st.label} maxLength={40} onCommit={v => { if (v.trim() && v !== st.label) void put({ label: v }); }} /></Prop>
          {LANGUAGES.map(([lang, native]) => (
            <Prop key={lang} id={'xs-' + lang} label={native}>
              <TextInput id={'xs-' + lang} size="sm" label={native} value={words[lang] ?? ''} placeholder={st.label} maxLength={40}
                onCommit={v => { if (v !== (words[lang] ?? '')) void put({ words: { ...words, [lang]: v } }); }} />
            </Prop>
          ))}
          <Prop label={tr('exposed.kind')}><span className="xkind">{tr(KIND_NAMES[st.kind])}</span></Prop>
          {st.kind === 'number' && (
            <>
              <Prop label={tr('exposed.range')}>
                <span className="xrange">
                  <NumberInput label={tr('moves.user.min')} value={+(st.min ?? 0) * view.factor} min={-99999} max={99999} step={view.step * view.factor} digits={view.digits}
                    onCommit={v => void put({ min: v / view.factor, default: String(Math.max(v / view.factor, +st.default)) })} />
                  <span aria-hidden="true">–</span>
                  <NumberInput label={tr('moves.user.max')} value={+(st.max ?? 1) * view.factor} min={-99999} max={99999} step={view.step * view.factor} digits={view.digits}
                    onCommit={v => void put({ max: v / view.factor, default: String(Math.min(v / view.factor, +st.default)) })} />
                </span>
              </Prop>
              <NumberField id="xs-default" label={tr('moves.user.default')} min={st.min ?? 0} max={st.max ?? 1} step={st.step || view.step} value={st.default} modified={false} onReset={() => {}}
                view={view} write={(v, gesture) => void put({ default: String(v) }, gesture)} />
            </>
          )}
          {st.kind === 'color' && <ColorField id="xs-default" label={tr('moves.user.default')} value={st.default} modified={false} onReset={() => {}} write={(v, gesture) => void put({ default: v }, gesture)} />}
          {st.kind === 'colors' && <GradientField id="xs-default" label={tr('moves.user.default')} value={st.default} modified={false} onReset={() => {}} write={(v, gesture) => void put({ default: v }, gesture)} />}
          {st.kind === 'toggle' && <ToggleField id="xs-default" label={tr('moves.user.default')} value={st.default === 'on'} modified={false} write={on => void put({ default: on ? 'on' : 'off' })} />}
          {st.kind === 'choice' && (
            <>
              <ChoiceField id="xs-default" label={tr('moves.user.default')} value={st.default} modified={false} onReset={() => {}} options={(st.options ?? []).map(o => ({ value: o.value, label: o.label }))} write={v => void put({ default: v })} />
              <Options st={st} put={put} />
            </>
          )}
          <Prop id="xs-group" label={tr('exposed.group')}>
            <Select id="xs-group" size="sm" label={tr('exposed.group')} value={st.group ?? ''} options={[{ value: '', label: tr('exposed.group.none') }, ...groups.map(g => ({ value: g, label: g }))]}
              onChange={g => void edit([{ do: 'settingMove', id: st.id, group: g, at: -1 }])} />
          </Prop>
          <Prop id="xs-when" label={tr('exposed.when')}>
            <Select id="xs-when" size="sm" label={tr('exposed.when')} value={st.when ?? ''} options={conditions} onChange={w => void put({ when: w })} />
          </Prop>
        </div>
      </Section>
      <Section value="places" title={tr('exposed.places')} sections={sections}>
        <Places st={st} />
      </Section>
      <Section value="try" title={tr('exposed.try')} sections={sections}>
        <div className="props">
          <TryField st={st} view={view} value={tried} />
        </div>
      </Section>
    </>
  );
}

// A choice's options: each one's name, and its names in the other languages under it while it is unfolded.
function Options({ st, put }: { st: SceneSetting; put: (values: Record<string, unknown>) => Promise<unknown> }) {
  const options = st.options ?? [];
  const write = (next: typeof options, more: Record<string, unknown> = {}) => void put({ options: next, ...more });
  return (
    <Prop label={tr('exposed.options')} top>
      <div className="xoptions">
        {options.map((o, i) => (
          <details key={o.value} className="xoption">
            <summary>
              <TextInput size="sm" label={tr('exposed.option.name', { n: i + 1 })} value={o.label} maxLength={40}
                onCommit={v => { if (v.trim() && v !== o.label) write(options.map(z => (z.value === o.value ? { ...z, label: v } : z))); }} />
              <IconButton size="sm" label={tr('exposed.option.remove', { name: o.label })} icon={<Dismiss12Regular />} disabled={options.length < 2}
                onClick={() => write(options.filter(z => z.value !== o.value))} />
            </summary>
            <div className="xoption-words">
              {LANGUAGES.map(([lang, native]) => (
                <label key={lang} className="xword">
                  <span className="t-cap3">{native}</span>
                  <TextInput size="sm" label={`${o.label} · ${native}`} value={o.words?.[lang] ?? ''} placeholder={o.label} maxLength={40}
                    onCommit={v => { if (v !== (o.words?.[lang] ?? '')) write(options.map(z => (z.value === o.value ? { ...z, words: { ...z.words, [lang]: v } } : z))); }} />
                </label>
              ))}
            </div>
          </details>
        ))}
        <Button size="sm" variant="ghost" disabled={options.length >= 32}
          onClick={() => write([...options, { value: newOptionValue(options), label: tr('exposed.option.n', { n: options.length + 1 }) }])}>{tr('exposed.option.add')}</Button>
      </div>
    </Prop>
  );
}

// What a place is, said as the panel names it: "Petals › Count", "Sky · Glow › Strength", "Petals is shown when on".
function placeText(p: SettingPlace, st: SceneSetting): string {
  const s = scene();
  if (p.how === 'clip') return tr('exposed.place.clip', { name: clipName(p.on) });
  // An effect's: on its layer, by the effect's name.
  const fx = effectOwner(p.on);
  if (p.how === 'show') {
    const what = fx ? `${layerName(fx.layer)} · ${effectLabel(fx.layer, fx.effect)}` : holderName(p.on, s);
    return tr('exposed.place.shown', { name: what, when: showText(p.show, st) });
  }
  if (fx) return `${layerName(fx.layer)} › ${propertyName(fx.layer.id, `${p.on}.${p.name}`, s)}`;
  return `${holderName(p.on || CAMERA, s)} › ${trackLabel({ id: p.on || CAMERA, property: p.name }, s)}`;
}
function showText(show: string, st: SceneSetting): string {
  if (show === 'on') return tr('exposed.show.on');
  if (show === 'off') return tr('exposed.show.off');
  const not = show.startsWith('!'), v = not ? show.slice(1) : show, option = st.options?.find(o => o.value === v)?.label ?? v;
  return tr(not ? 'exposed.show.not' : 'exposed.show.is', { option });
}
function effectOwner(id: string) {
  const walk = (list: NonNullable<ReturnType<typeof scene>>['layers']): { layer: (typeof list)[number]; effect: (typeof list)[number]['effects'][number] } | null => {
    for (const layer of list) {
      const effect = layer.effects.find(e => e.id === id);
      if (effect) return { layer, effect };
      const inner = layer.layers && walk(layer.layers);
      if (inner) return inner;
    }
    return null;
  };
  return walk(scene()?.layers ?? []);
}
// Goes to what has the place: its layer, with its effect unfolded.
function goTo(p: SettingPlace) {
  const fx = effectOwner(p.on);
  const layer = fx ? fx.layer.id : p.on.split('/')[0];
  if (p.how === 'clip' || !layer) return;
  openExposed(false);
  if (fx) select(layer, effectPart(p.on));
  else select(layer);
}

// Where it is used, each with a way there and a way to take it away; a switch or a choice can show and hide layers.
function Places({ st }: { st: SceneSetting }) {
  const places = st.places ?? [];
  const sc = useStore().project?.scene ?? null;
  const layers: { id: string; name: string }[] = [];
  const walk = (list: NonNullable<typeof sc>['layers'], depth: number) => {
    for (const l of [...list].reverse()) {
      layers.push({ id: l.id, name: ' '.repeat(depth) + layerName(l) });
      if (l.layers) walk(l.layers, depth + 1);
    }
  };
  if (sc) walk(sc.layers, 0);
  const shows = st.kind === 'toggle' ? ['on', 'off'] : st.kind === 'choice' ? (st.options ?? []).map(o => o.value) : [];
  return (
    <div className="xplaces">
      {!places.length && <p className="t-cap3 xnone">{tr('exposed.places.none')}</p>}
      {places.map((p, i) => (
        <div key={i} className="xplace">
          <button type="button" className="go" disabled={p.how === 'clip'} onClick={() => goTo(p)}><span className="ellipsis">{placeText(p, st)}</span></button>
          {p.how !== 'clip' && (
            <IconButton size="sm" label={tr('exposed.place.remove', { name: placeText(p, st) })} icon={<Dismiss12Regular />}
              onClick={() => void edit([{ do: 'settingUnplace', id: st.id, on: p.on, name: p.how === 'show' ? '' : p.name }])} />
          )}
        </div>
      ))}
      {shows.length > 0 && layers.length > 0 && <ShowLayer st={st} layers={layers} shows={shows} />}
    </div>
  );
}

// A layer that is shown only while the setting has a value: which, and while it is what.
function ShowLayer({ st, layers, shows }: { st: SceneSetting; layers: { id: string; name: string }[]; shows: string[] }) {
  const [layer, setLayer] = useState(layers[0].id), [show, setShow] = useState(shows[0]);
  const at = layers.some(l => l.id === layer) ? layer : layers[0].id, when = shows.includes(show) ? show : shows[0];
  return (
    <div className="xshow">
      <span className="t-cap3">{tr('exposed.show.layer')}</span>
      <Select size="sm" label={tr('exposed.show.layer')} value={at} options={layers.map(l => ({ value: l.id, label: l.name }))} onChange={setLayer} />
      <Select size="sm" label={tr('exposed.show.while')} value={when} options={shows.map(v => ({ value: v, label: showText(v, st) }))} onChange={setShow} />
      <Button size="sm" onClick={() => void edit([{ do: 'settingPlace', id: st.id, on: at, show: when }])}>{tr('exposed.show.add')}</Button>
    </div>
  );
}

// A value to try on the stage: of the setting's kind, as the theme page has it.
function TryField({ st, view, value }: { st: SceneSetting; view: View & { step: number }; value: string | undefined }) {
  const now = value ?? st.default, modified = value !== undefined, reset = () => tryValue(st.id, null);
  const write = (v: string | number) => tryValue(st.id, String(v));
  switch (st.kind) {
    case 'number':
      return <NumberField id="xt-value" label={tr('exposed.try.value')} min={st.min ?? 0} max={st.max ?? 1} step={st.step || view.step} value={now} modified={modified} onReset={reset} view={view} write={write} />;
    case 'color': return <ColorField id="xt-value" label={tr('exposed.try.value')} value={now} modified={modified} onReset={reset} write={write} />;
    case 'colors': return <GradientField id="xt-value" label={tr('exposed.try.value')} value={now} modified={modified} onReset={reset} write={write} />;
    case 'toggle': return <ToggleField id="xt-value" label={tr('exposed.try.value')} value={now === 'on'} modified={modified} onReset={reset} write={on => write(on ? 'on' : 'off')} />;
    case 'choice': return <ChoiceField id="xt-value" label={tr('exposed.try.value')} value={now} modified={modified} onReset={reset} options={(st.options ?? []).map(o => ({ value: o.value, label: o.label }))} write={write} />;
    default: return null;
  }
}
