// One control for one value of the open theme, as a row of the panel's grid: the label, the
// control, and room at the end for the button that puts a changed value back. Sliders and the
// colour picker show their changes live and save when let go; a typed number, a choice or a
// switch saves at once.
import { Fragment, useEffect, useMemo, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent, type ReactNode } from 'react';
import { AlphaSlider, ColorArea, ColorPicker, ColorSlider, Popover, PopoverSurface, PopoverTrigger, Tooltip } from '@fluentui/react-components';
import { endGesture, importFont, importPageFile, importPicture, importSound, liveSet, newGesture, setValue } from '../preview';
import { currentLang, t, type Key } from '../i18n';
import { useStore } from '../store';
import type { Adjustment, Setting } from '../types';
import { Add16Regular, Delete16Regular, Eyedropper16Regular, FolderOpen16Regular, Image20Regular, ImageOff20Regular } from '@fluentui/react-icons';
import { fontUrl, pictureUrl } from '../native';
import { Button, cx, IconButton, NumberInput, ResetButton, SearchSelect, Segmented, Select, Slider, Switch, type Choice } from '../ui/controls';
import { coordinatesOf, PlaceSearch, usePlaceNear, whereOf } from '../ui/places';
import { cancelPick, startPick, useEyedropper } from './eyedropper';
import { clamp, decimals, roundTo } from './geometry';
import {
  bandsOf, colorAt, cssGradient, formatStops, MAX_BANDS, MAX_STOPS, moveEdge, parseStops, reachOf, split, startOf, stopsOf, toBands, toGradient, widen, widest, widthOf, without,
  type Band, type Stop,
} from './gradient';
import { useSummary } from './summary';

interface Common {
  id: string;
  label: string;
  detail?: string;
  modified: boolean;
  onReset: () => void;
  sub?: boolean;  // set under the row above it, which turns it on (a strength under its switch)
  bind?: ReactNode;  // at the end of the row: what the value is bound to, which opens it (scenefields.tsx)
  lit?: 'hover' | 'chosen';  // lit up while a preset that sets it is shown, or just after one is chosen (PresetPick.tsx)
}

// What a value is, said on the label: a tooltip, for those who point at it.
function Name({ label, detail }: { label: string; detail?: string }) {
  if (!detail) return <Words of={label} />;
  return (
    <Tooltip content={detail} relationship="description" positioning="above-start" withArrow={false}>
      <span><Words of={label} /></span>
    </Tooltip>
  );
}
// Chinese has no spaces to wrap at, and Chromium would break a label within a word: it is given its words, and breaks
// only between them (editor.css .plabel). A 不 belongs to the word after it.
const words = new Map<string, Intl.Segmenter>();
function Words({ of }: { of: string }) {
  const lang = currentLang();
  if (!lang.startsWith('zh') || of.length < 3) return <>{of}</>;
  if (!words.has(lang)) words.set(lang, new Intl.Segmenter(lang, { granularity: 'word' }));
  const all: string[] = [];
  for (const { segment, isWordLike } of words.get(lang)!.segment(of)) {
    if (all.length && (!isWordLike || all[all.length - 1] === '不')) all[all.length - 1] += segment;
    else all.push(segment);
  }
  return <>{all.map((w, i) => <Fragment key={i}>{i > 0 && <wbr />}{w}</Fragment>)}</>;
}

function Reset({ modified, onReset }: { modified: boolean; onReset?: () => void }) {
  return <span className="preset">{modified && onReset && <ResetButton onClick={onReset} />}</span>;
}

// A row of the grid: the label in the first column, the control and its reset button in the second.
// `summary` is the value as the heading of its section says it while the section is folded, after
// the label. With `scrub`, the value is dragged by its label, left and right, as in image editors: it is given how many
// pixels the pointer has gone since the press, and whether Shift is held.
// `modified` also marks the label: the value is changed from what it is by default.
export function Prop({ id, label, detail, modified = false, onReset, top, sub, summary, scrub, bind, lit, children }: Partial<Common> & { label: string; top?: boolean; summary?: string | null; scrub?: Scrub; children: ReactNode }) {
  const said = useSummary<HTMLLabelElement>(summary ? `${label} ${summary}` : null);
  const press = (e: ReactPointerEvent<HTMLLabelElement>) => {
    if (!scrub || e.button !== 0) return;
    const el = e.currentTarget, x0 = e.clientX;
    let moved = false;
    el.setPointerCapture(e.pointerId);
    const move = (m: PointerEvent) => {
      moved ||= Math.abs(m.clientX - x0) >= 3;
      if (moved) scrub.by(m.clientX - x0, m.shiftKey);
    };
    const up = () => {
      el.removeEventListener('pointermove', move);
      el.removeEventListener('pointerup', up);
      el.removeEventListener('pointercancel', up);
      scrub.end();
      // A drag is not a click, which would put the focus in the control.
      if (moved) el.addEventListener('click', c => c.preventDefault(), { once: true, capture: true });
    };
    scrub.start();
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', up);
    el.addEventListener('pointercancel', up);
  };
  return (
    <>
      <label ref={said} className={cx('plabel', top && 'top', sub && 'sub', scrub && 'scrub', modified && 'changed', lit && 'lit-' + lit)} htmlFor={id} id={id ? id + '-label' : undefined} onPointerDown={scrub ? press : undefined}>
        <Name label={label} detail={detail} />
      </label>
      <div className={cx('pctl', lit && 'lit-' + lit)}>
        <div className="pmain">{children}</div>
        <Reset modified={modified} onReset={onReset} />
        {bind}
      </div>
    </>
  );
}

// What dragging a value by its label does (Prop).
export interface Scrub {
  start: () => void;
  by: (pixels: number, faster: boolean) => void;
  end: () => void;
}

/* --- numbers --- */
// The weights' common names, by the number CSS and DirectWrite give them.
const weightName = (w: number) => (w % 100 === 0 && w >= 100 && w <= 900 ? t(`weight.${w}` as Key) : '');

// How a value reads beside its slider: in what units, scaled how, with how many digits.
export interface View {
  factor: number;
  digits: number;
  unit: (v: number) => string;
}
// A format 2 number shown in the unit its component declares (alc::Setting::unit): a share as a whole
// percentage, a frequency in whole hertz, the rest with as many decimals as the step has. None at 0
// with zeroNone.
export function unitView(unit: Setting['unit'], zeroNone: boolean, step: number): View {
  const factor = unit === 'percent' ? 100 : 1;
  const digits = unit === 'percent' || unit === 'hz' ? 0 : decimals(step);
  const named = unit === 'percent' ? '%' : unit === 'em' ? 'em' : unit === 'seconds' ? t('unit.seconds') : unit === 'hz' ? 'Hz'
    : unit === 'degrees' ? '°' : unit === 'times' ? t('unit.times') : '';
  return { factor, digits, unit: v => (zeroNone && !v ? t('unit.none') : named) };
}

export function viewFor(key: string, step: number): View {
  const attr = key.split('.').pop() || '', panel = /^p\d+\.[^.]+$/.test(key);
  const plain = (unit: string, digits: number): View => ({ factor: 1, digits, unit: () => unit });
  // A spectrum's (p1.l1.a1.gap): shares of something in percent, frequencies in hertz.
  if (/\.a\d+\.[^.]+$/.test(key)) {
    switch (attr) {
      case 'gap': case 'floor': case 'idle-opacity': return { factor: 100, digits: 0, unit: () => '%' };
      case 'peak': return { factor: 100, digits: 0, unit: v => (!v ? t('unit.none') : '%') };
      case 'low': case 'high': return plain('Hz', 0);
      case 'sensitivity': return plain(t('unit.times'), 2);
      case 'stroke': return plain('em', 3);
      case 'flow': return { factor: 1, digits: 1, unit: v => (v ? t('unit.seconds') : t('unit.none')) };
    }
  }
  // A format 2 component's reflection folds by degrees.
  // A reflection's fold, in a group of a component's settings (glass.angle).
  if (/^[a-z0-9_]+\.angle$/.test(key)) return plain('°', 0);
  switch (attr) {
    case 'offset-x': return plain(t('unit.screen_width'), 1);
    case 'offset-y': return plain(t('unit.screen_height'), 1);
    case 'size': return panel ? plain(t('unit.screen_height'), 1) : plain(t('unit.times'), 2);
    case 'margin': return plain(t('unit.short_side'), 1);
    // A format 2 free panel's box, in em of the panel's size.
    case 'width': case 'height': if (panel) return plain('em', 1); break;
    // A format 2 panel's turn about its middle.
    case 'rotate': if (panel) return plain('°', 0); break;
    // And its tilt, and how strongly that shows perspective.
    case 'rotate-x': case 'rotate-y': if (panel) return plain('°', 0); break;
    case 'perspective': if (panel) return { factor: 100, digits: 0, unit: v => (v ? '%' : t('unit.none')) }; break;
    // How long a format 2 panel's entrance waits, to a hundredth of a second.
    case 'delay': if (panel) return plain(t('unit.seconds'), 2); break;
    case 'tracking': case 'x': case 'y': case 'blur': case 'rise': return plain('em', 3);
    case 'space': case 'gap': case 'padding-x': case 'padding-y': return plain('em', 2);
    // A plate's corners are in em; a bar's are a share of its thickness.
    case 'radius': return /\.b\.radius$/.test(key) ? plain('em', 2) : plain('', decimals(step));
    case 'max': return { factor: 1, digits: 1, unit: v => (v ? 'em' : t('unit.none')) };
    case 'enter-delay': case 'enter-duration': return plain(t('unit.seconds'), 2);
    // A spectrum's colours flowing, as the built-in spectrum's setting names it.
    case 'flow': return { factor: 1, digits: 1, unit: v => (v ? t('unit.seconds') : t('unit.none')) };
    case 'opacity': return { factor: 100, digits: 0, unit: v => (/\.(s\d+|b)\.opacity$/.test(key) && !v ? t('unit.none') : '%') };
  }
  return plain('', decimals(step));
}

// A panel's size, which a corner of its box also sets: its slider runs by ratio (Slider proportional).
export const isPanelSize = (key: string) => /^p\d+\.size$/.test(key);

export function NumberField({ id, label, detail, min, max, step, value, modified, view, write, onReset, sub, proportional }: Common & {
  min: number;
  max: number;
  step: number;
  value: string;
  view: View;
  write: (v: number, gesture?: number) => unknown;  // false: not a value it can have, and it keeps the one it has
  proportional?: boolean;
}) {
  const [live, setLive] = useState<number | null>(null);
  const gesture = useRef(0);
  // What the native side says wins once it has answered; while the slider is held, the slider
  // does, since a value drawn from the moving picture trails the pointer.
  useEffect(() => {
    if (!gesture.current) setLive(null);
  }, [value]);
  const shown = live ?? +value;
  // Shown as it is set, and as it was again where it cannot be set so: once let go of, while it is dragged.
  const refused = useRef(false);
  const put = (v: number) => {
    setLive(v);
    refused.current = write(v, gesture.current || undefined) === false;
    if (refused.current && !gesture.current) setLive(null);
  };
  const end = () => {
    if (!gesture.current) return;
    gesture.current = 0;
    if (refused.current) setLive(null);
    endGesture();
  };
  const f = view.factor, display = +(shown * f).toFixed(view.digits);
  // A value that stands for nothing (no peak, no flow) is said as that alone.
  const unit = view.unit(display), digits = display.toFixed(view.digits);
  const summary = unit === t('unit.none') ? unit : unit ? `${digits} ${unit}` : digits;
  // Dragged by its label: a step for each pixel the pointer goes, ten with Shift; one gesture to undo.
  const from = useRef(0);
  const scrub: Scrub = {
    start: () => { from.current = shown; },
    by: (pixels, faster) => {
      if (!gesture.current) gesture.current = newGesture();
      put(clamp(roundTo(from.current + Math.round(pixels) * step * (faster ? 10 : 1), step), min, max));
    },
    end,
  };
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} sub={sub} summary={summary} scrub={scrub}>
      <Slider id={id} label={label} min={min} max={max} step={step} value={shown} onDone={end} proportional={proportional}
        onChange={v => {
          if (!gesture.current) gesture.current = newGesture();
          put(v);
        }} />
      <NumberInput label={label} value={display} min={+(min * f).toFixed(view.digits)} max={+(max * f).toFixed(view.digits)} step={+(step * f).toFixed(6)} digits={view.digits}
        unit={unit}
        onCommit={typed => put(clamp(roundTo(typed / f, step), min, max))} />
    </Prop>
  );
}

/* --- choices, switches, dates --- */
// A few short choices side by side; a longer list drops down.
export function ChoiceField({ id, label, detail, options, value, modified, write, onReset, sub, lit }: Common & { options: Choice[]; value: string; write: (v: string) => void }) {
  const short = options.length <= 4 && options.every(o => o.label.length <= 2);
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} sub={sub} lit={lit} summary={options.find(o => o.value === value)?.label}>
      {short ? <Segmented id={id} label={label} options={options} value={value} onChange={write} />
        : <Select id={id} label={label} size="sm" options={options} value={value} onChange={write} />}
    </Prop>
  );
}

// A switch sits at the end of its row, its label free to take the row's width. Its section's
// heading names it while it is on.
export function ToggleField({ id, label, detail, value, modified, write, onReset }: Partial<Common> & { id: string; label: string; value: boolean; write: (on: boolean) => void }) {
  const said = useSummary<HTMLDivElement>(value ? label : null);
  return (
    <div ref={said} className="ptoggle">
      <label className="plabel" htmlFor={id}><Name label={label} detail={detail} /></label>
      <Switch id={id} checked={value} onChange={write} />
      <Reset modified={!!modified} onReset={onReset} />
    </div>
  );
}

export function DateField({ id, label, detail, value, modified, write, onReset }: Common & { value: string; write: (v: string) => void }) {
  const [text, setText] = useState(value);
  useEffect(() => setText(value), [value]);
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} summary={value}>
      <label className="field sm">
        <input id={id} type="date" value={text} min="1601-01-01" max="9999-12-31" onChange={e => setText(e.currentTarget.value)}
          onBlur={() => (/^\d{4}-\d{2}-\d{2}$/.test(text) ? text !== value && write(text) : setText(value))} />
      </label>
    </Prop>
  );
}

// A line of words: a format 2 component's text setting. Written when the field is left;
// the native side refuses what the setting cannot take, and the field shows the value again.
export function TextField({ id, label, detail, value, modified, write, onReset }: Common & { value: string; write: (v: string) => void }) {
  const [text, setText] = useState(value);
  useEffect(() => setText(value), [value]);
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} summary={value}>
      <label className="field">
        <input id={id} type="text" value={text} maxLength={128} spellCheck={false} onChange={e => setText(e.currentTarget.value)}
          onBlur={() => (text !== value ? write(text) : undefined)}
          onKeyDown={e => { if (e.key === 'Enter') e.currentTarget.blur(); }} />
      </label>
    </Prop>
  );
}

// A format 2 component's place setting, kept as "lat,lon": the city found by searching for it (or the
// coordinates typed), shown by the name of the place at those coordinates in the interface language.
export function PlaceField({ id, label, detail, value, modified, write, onReset }: Common & { value: string; write: (v: string) => void }) {
  const { env } = useStore();
  const here = usePlaceNear(coordinatesOf(value), env.lang);
  const shown = here ? here.name : value;
  const title = here ? [whereOf(here), here.tz, value].filter(Boolean).join(' · ') : value;
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} summary={shown}>
      <PlaceSearch id={id} label={label} shown={shown} title={title}
        onPick={p => p.value !== value && write(p.value)} onCoordinates={(lat, lon) => write(`${lat},${lon}`)} />
    </Prop>
  );
}

/* --- fonts --- */
// A font file the library keeps is named by its id (common/include/animelogon/files.h); the page
// draws it as a face of its own, loaded from the settings app.
const isFileId = (v: string) => /^[0-9a-f]{64}$/.test(v);
const fileFace = (id: string) => `al-file-${id}`;
export const fontStack = (stored: string) =>
  !stored ? 'var(--font-display)' : `"${isFileId(stored) ? fileFace(stored) : stored}", var(--font)`;

// The library's font files as faces the page can draw with, one rule each, kept up to date.
// Every state the settings app sends lists them again, so the rules are written only when the list
// itself changes, and faces already loaded are not loaded again.
export function useFileFaces(files: { id: string }[]) {
  const ids = files.map(f => f.id).join(' ');
  useEffect(() => {
    let sheet = document.getElementById('font-files');
    if (!sheet) {
      sheet = document.createElement('style');
      sheet.id = 'font-files';
      document.head.append(sheet);
    }
    const rules = ids ? ids.split(' ').map(id => `@font-face { font-family: "${fileFace(id)}"; src: url("${fontUrl(id)}"); font-display: swap; }`) : [];
    sheet.textContent = rules.join('\n');
  }, [ids]);
}

// Fonts installed for every user, as the logon screen runs as the system and sees no others, and the
// font files imported into the library, which it reads from there. The list's first entry imports one.
// A plugin's font (`filesOnly`) is one of the font files alone, which its program reads by path, or
// the plugin's own.
export function FontField({ id, label, detail, value, modified, write, onReset, onImport, filesOnly }: Common & { value: string; write: (v: string) => void; onImport?: () => void; filesOnly?: boolean }) {
  const { env, lib } = useStore();
  const fontFiles = useMemo(() => lib?.fontFiles ?? [], [lib]);
  useFileFaces(fontFiles);
  // A font file the library does not have (named by a theme from another PC) is drawn in the default
  // font, and said to be missing rather than shown as its id.
  const missing = isFileId(value) && !fontFiles.some(f => f.id === value);
  const options = useMemo<Choice[]>(
    () => [
      { value: '', label: t(filesOnly ? 'inspector.plugin_file.own_font' : 'font.default') },
      ...(missing ? [{ value, label: t(filesOnly ? 'inspector.plugin_file.missing_font' : 'font.missing') }] : []),
      ...fontFiles.map(f => ({ value: f.id, label: f.family, hint: t('font.imported') })),
      ...(filesOnly ? [] : env.fonts.map(f => ({ value: f.stored, label: f.name }))),
    ],
    [env.fonts, fontFiles, env.lang, missing, value, filesOnly],
  );
  const action = onImport && { label: t('font.import'), icon: <Add16Regular />, run: onImport };
  return (
    <Prop id={id} label={label} detail={detail ?? t(filesOnly ? 'font.detail.files' : 'font.detail')} modified={modified} onReset={onReset}
      summary={options.find(o => o.value === value)?.label}>
      <SearchSelect id={id} label={label} options={options} value={value} onChange={write} placeholder={t('font.search')}
        render={o => ({ fontFamily: fontStack(o.value) })} action={action} />
    </Prop>
  );
}

/* --- colours --- */
type HsvColor = { h: number; s: number; v: number; a?: number };  // as ColorPicker takes it
const SWATCHES: [Key, string][] = [['color.white', '#FFFFFF'], ['color.warm', '#FFF1DC'], ['color.pink', '#FFC6D6'], ['color.sky', '#A8D8FF'], ['color.gold', '#FFD27A'], ['color.ink', '#16181F']];

function hexToHsv(hex: string): HsvColor {
  const m = /^#?([0-9a-f]{6})([0-9a-f]{2})?$/i.exec(hex) || ['', 'ffffff', ''];
  const n = parseInt(m[1], 16), r = (n >> 16) / 255, g = ((n >> 8) & 255) / 255, b = (n & 255) / 255;
  const max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min;
  let h = 0;
  if (d) h = max === r ? ((g - b) / d) % 6 : max === g ? (b - r) / d + 2 : (r - g) / d + 4;
  return { h: (h * 60 + 360) % 360, s: max ? d / max : 0, v: max, a: m[2] ? parseInt(m[2], 16) / 255 : 1 };
}
function hsvToHex({ h, s, v, a = 1 }: HsvColor) {
  const f = (n: number) => {
    const k = (n + h / 60) % 6;
    return Math.round((v - v * s * Math.max(0, Math.min(k, 4 - k, 1))) * 255);
  };
  const hex = (x: number) => x.toString(16).padStart(2, '0').toUpperCase();
  return '#' + hex(f(5)) + hex(f(3)) + hex(f(1)) + (a < 1 ? hex(Math.round(a * 255)) : '');
}

// Picks a colour off the theme page's preview (eyedropper.ts) and hands it to `onPick`; pressed
// again while picking, puts the pick away. Only there while a preview is.
function PickButton({ onPick }: { onPick: (hex: string) => void }) {
  const { available, picking } = useEyedropper();
  const own = useRef<((hex: string) => void) | null>(null);
  const latest = useRef(onPick);
  latest.current = onPick;
  if (!available) return null;
  const mine = !!picking && picking.done === own.current;
  return (
    <IconButton size="sm" label={t('color.pick')} icon={<Eyedropper16Regular />} aria-pressed={mine} data-eyedropper
      onClick={() => {
        if (mine) return cancelPick();
        own.current = hex => latest.current(hex);
        startPick(own.current);
      }} />
  );
}
// A colour picked off the preview is opaque; the alpha the colour had stays.
const withAlpha = (picked: string, was: string) => picked + (was.length === 9 ? was.slice(7) : '');

// The colour as typed, its chip opening a picker, a button picking it off the preview, and a row
// of colours that suit a lock screen.
export function ColorField({ id, label, detail, value, modified, write, onReset, sub, bind, lit }: Common & { value: string; write: (v: string, gesture?: number) => void }) {
  const v0 = String(value).toUpperCase();
  const [hex, setHex] = useState(v0);
  const [hsv, setHsv] = useState<HsvColor>(() => hexToHsv(v0));
  const gesture = useRef(0);
  useEffect(() => {
    setHex(v0);
    setHsv(hexToHsv(v0));
  }, [v0]);
  const commitHex = () => {
    const v = hex.trim().toUpperCase();
    if (/^#[0-9A-F]{6}([0-9A-F]{2})?$/.test(v)) { if (v !== v0) write(v); } else setHex(v0);
  };
  // Each drag or key press in the picker is a step of its own, as on a slider, so that Ctrl+Z there takes it back.
  const settle = () => {
    if (!gesture.current) return;
    gesture.current = 0;
    endGesture();
  };
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} sub={sub} bind={bind} lit={lit} top summary={v0}>
      <div className="pcolor">
        <div className="pcolor-row">
          <div className="field sm mono">
            <Popover positioning={{ position: 'below', align: 'start', offset: 6 }} trapFocus
              onOpenChange={(_, d) => { if (!d.open) settle(); }}>
              <PopoverTrigger disableButtonEnhancement>
                <button type="button" className="chip" style={{ background: v0 }} aria-label={t('color.custom')} />
              </PopoverTrigger>
              <PopoverSurface className="pop picker" aria-label={t('color.custom')} onPointerUp={settle} onKeyUp={settle}>
                <ColorPicker color={hsv} onColorChange={(_, d) => {
                  setHsv(d.color);
                  const next = hsvToHex(d.color);
                  setHex(next);
                  if (!gesture.current) gesture.current = newGesture();
                  write(next, gesture.current);
                }}>
                  <ColorArea />
                  <ColorSlider />
                  <AlphaSlider />
                </ColorPicker>
              </PopoverSurface>
            </Popover>
            <input id={id} value={hex} maxLength={9} spellCheck={false} aria-label={t('color.hex', { label })} onChange={e => setHex(e.currentTarget.value)}
              onBlur={commitHex} onKeyDown={e => e.key === 'Enter' && commitHex()} />
          </div>
          <PickButton onPick={hex => { const v = withAlpha(hex, v0); if (v !== v0) write(v); }} />
        </div>
        <div className="swatches" role="radiogroup" aria-label={label}>
          {SWATCHES.map(([name, c]) => (
            <button key={c} type="button" role="radio" aria-checked={v0.slice(0, 7) === c && v0.length === 7} aria-label={t(name)} title={t(name)} style={{ background: c }}
              onClick={() => write(c)} />
          ))}
        </div>
      </div>
    </Prop>
  );
}

/* --- gradients --- */
// Colours along a line, mixed between their places or each a band of its own (gradient.ts). `key` follows a
// colour while it is dragged past another and the list is sorted again.
interface GStop extends Stop { key: number }
interface GBand extends Band { key: number }
let stopKeys = 0;
const keyed = <T,>(list: T[]) => list.map(x => ({ ...x, key: ++stopKeys }));
const PRESETS: [Key, string][] = [
  ['gradient.preset.sky', '#8FD3FF 0%, #C6B9FF 50%, #F3A6FF 100%'],
  ['gradient.preset.rainbow', '#FF5E5E 0%, #FFB347 17%, #FFF06A 33%, #7CFF8A 50%, #5EC8FF 67%, #8F7CFF 83%, #E77CFF 100%'],
  ['gradient.preset.neon', '#00F5FF 0%, #7B2FFF 50%, #FF2E9A 100%'],
  ['gradient.preset.sunset', '#FFB36B 0%, #FF6F91 50%, #8E5CFF 100%'],
  ['gradient.preset.ocean', '#00C9A7 0%, #0089BA 50%, #2C3E9E 100%'],
  ['gradient.preset.forest', '#C6FF8E 0%, #4BC27A 100%'],
  ['gradient.preset.fire', '#FFE259 0%, #FF7A3D 50%, #E52D27 100%'],
  ['gradient.preset.white', '#FFFFFF 0%'],
];

// A bar showing the colours. Of a gradient, a handle on it for each colour: pressing the bar adds a colour
// there and dragging moves it, as does dragging a handle. Of bands, a handle on each edge between two, and
// pressing a band chooses it. Below, the chosen colour and its place or width, and a row of colours to
// start from.
export function GradientField({ id, label, detail, value, modified, write, onReset, sub }: Common & { value: string; write: (v: string, gesture?: number) => void }) {
  const [stops, setStops] = useState<GStop[]>(() => keyed(parseStops(value)));
  // The bands, or null for a gradient. Two colours dragged to one place stay a gradient until the value is read again.
  const [bands, setBands] = useState<GBand[] | null>(() => { const b = bandsOf(stops); return b && keyed(b); });
  const list: { key: number; color: string }[] = bands ?? stops;
  const [sel, setSel] = useState(() => list[0].key);
  const at = Math.max(0, list.findIndex(s => s.key === sel)), chosen = list[at];
  const [hsv, setHsv] = useState<HsvColor>(() => hexToHsv(chosen.color));
  const [hex, setHex] = useState(chosen.color);
  const written = useRef(String(value));
  const gesture = useRef(0);
  const bar = useRef<HTMLDivElement>(null);
  // What the colours were before they were last turned into bands or a gradient, and what they became.
  const turned = useRef<{ from: string; to: string } | null>(null);
  // A value from elsewhere (put back, another theme) is read again, the same place in the list
  // staying chosen; the echo of what this field wrote, or one that arrives mid-drag, is not.
  useEffect(() => {
    if (gesture.current || String(value) === written.current) return;
    written.current = String(value);
    const next = keyed(parseStops(value)), made = bandsOf(next), nextBands = made && keyed(made), all = nextBands ?? next;
    setStops(next);
    setBands(nextBands);
    setSel(all[Math.min(at, all.length - 1)].key);
  }, [value]);
  useEffect(() => {
    setHex(chosen.color);
    setHsv(h => (hsvToHex(h) === chosen.color ? h : hexToHsv(chosen.color)));
  }, [chosen.color, chosen.key]);

  const say = (next: Stop[], live?: number) => {
    written.current = formatStops(next);
    write(written.current, live);
  };
  const put = (next: GStop[], live?: number) => {
    next.sort((a, b) => a.at - b.at);
    setStops(next);
    say(next, live);
  };
  const putBands = (next: GBand[], live?: number) => {
    setBands(next);
    say(stopsOf(next), live);
  };
  const change = (key: number, edit: Partial<GStop>, live?: number) => put(stops.map(s => (s.key === key ? { ...s, ...edit } : s)), live);
  const recolor = (color: string, live?: number) =>
    bands ? putBands(bands.map(b => (b.key === chosen.key ? { ...b, color } : b)), live) : change(chosen.key, { color }, live);
  const least = bands ? 2 : 1;
  const remove = (key: number) => {
    if (list.length <= least) return;
    const i = list.findIndex(s => s.key === key), rest = list.filter(s => s.key !== key);
    setSel(rest[Math.min(i, rest.length - 1)].key);
    if (bands) putBands(without(bands, i));
    else put(stops.filter(s => s.key !== key));
  };
  const add = (from: GBand[]) => {
    const [next, i] = split(from, at), key = ++stopKeys;
    setSel(key);
    putBands(next.map((b, k) => ({ ...b, key: k === i ? key : from[k < i ? k : k - 1].key })));
  };
  // Into bands or a gradient of the same colours; straight back, into what it was.
  const turn = (kind: string) => {
    if ((kind === 'bands') === !!bands) return;
    const from = formatStops(bands ? stopsOf(bands) : stops), was = turned.current?.to === from ? parseStops(turned.current.from) : null;
    if (bands) {
      const next = keyed(was ?? toGradient(bands));
      setBands(null);
      setSel(next[Math.min(at, next.length - 1)].key);
      put(next);
    } else {
      const next = keyed((was && bandsOf(was)) ?? toBands(stops));
      setSel(next[Math.min(at, next.length - 1)].key);
      putBands(next);
    }
    turned.current = { from, to: written.current };
  };
  const settle = () => {
    if (!gesture.current) return;
    gesture.current = 0;
    endGesture();
  };
  const placeAt = (clientX: number) => {
    const r = bar.current!.getBoundingClientRect();
    return clamp(Math.round(((clientX - r.left) / r.width) * 100), 0, 100);
  };
  // Tells `to` the place the pointer is at until it is let go; the picture follows, settings.ini waits.
  const follow = (e: ReactPointerEvent, to: (place: number) => void) => {
    e.preventDefault();
    const target = e.currentTarget as HTMLElement;
    target.setPointerCapture(e.pointerId);
    const move = (ev: PointerEvent) => to(placeAt(ev.clientX));
    const up = () => {
      target.removeEventListener('pointermove', move);
      target.removeEventListener('pointerup', up);
      target.removeEventListener('pointercancel', up);
      settle();
    };
    target.addEventListener('pointermove', move);
    target.addEventListener('pointerup', up);
    target.addEventListener('pointercancel', up);
  };
  const drag = (e: ReactPointerEvent, key: number, now: GStop[]) => follow(e, place => {
    if (now.find(s => s.key === key)!.at === place) return;
    if (!gesture.current) gesture.current = newGesture();
    now = now.map(s => (s.key === key ? { ...s, at: place } : s)).sort((a, b) => a.at - b.at);
    put(now, gesture.current);
  });
  const dragEdge = (e: ReactPointerEvent, i: number, now: GBand[]) => follow(e, place => {
    const next = moveEdge(now, i, place);
    if (next[i].to === now[i].to) return;
    if (!gesture.current) gesture.current = newGesture();
    now = next;
    putBands(now, gesture.current);
  });
  // The place an arrow key, Home or End takes a handle at `from` to; null for another key.
  const stepped = (e: ReactKeyboardEvent, from: number) => {
    const step = e.shiftKey ? 10 : 1;
    if (e.key === 'ArrowLeft' || e.key === 'ArrowDown') return Math.max(0, Math.round(from) - step);
    if (e.key === 'ArrowRight' || e.key === 'ArrowUp') return Math.min(100, Math.round(from) + step);
    return e.key === 'Home' ? 0 : e.key === 'End' ? 100 : null;
  };
  const full = list.length >= (bands ? MAX_BANDS : MAX_STOPS);
  const commitHex = () => {
    const v = hex.trim().toUpperCase();
    if (/^#[0-9A-F]{6}([0-9A-F]{2})?$/.test(v)) { if (v !== chosen.color) recolor(v); } else setHex(chosen.color);
  };
  const shown = bands ? stopsOf(bands) : stops, current = formatStops(shown);
  const presets = PRESETS.map(([name, v]) => ({ name, colors: parseStops(v) })).filter(p => !bands || p.colors.length > 1)
    .map(p => (bands ? { ...p, colors: stopsOf(toBands(p.colors)) } : p));
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} sub={sub} top>
      <div className="pgrad">
        <Segmented label={t('gradient.kind')} value={bands ? 'bands' : 'gradient'} onChange={turn}
          options={[{ value: 'gradient', label: t('gradient.kind.gradient') }, { value: 'bands', label: t('gradient.kind.bands') }]} />
        <div ref={bar} className={cx('gbar', full && 'full', bands && 'bands')} role="group" aria-label={label}
          title={bands ? t('gradient.bands.hint') : full ? t('gradient.full', { n: MAX_STOPS }) : t('gradient.hint')}
          onPointerDown={e => {
            if (bands || e.button !== 0 || full || e.target !== e.currentTarget) return;
            // A colour added where the bar is pressed, as the gradient already is there, then dragged.
            const place = placeAt(e.clientX), added = { at: place, color: colorAt(stops, place), key: ++stopKeys };
            const next = [...stops, added].sort((a, b) => a.at - b.at);
            setSel(added.key);
            gesture.current = newGesture();
            put(next, gesture.current);
            drag(e, added.key, next);
          }}>
          <i className="gfill" style={{ background: cssGradient(shown) }} />
          {bands?.map((b, n) => (
            <button key={b.key} type="button" className={cx('gband', b.key === chosen.key && 'on')} style={{ left: `${startOf(bands, n)}%`, width: `${widthOf(bands, n)}%` }}
              id={n === 0 ? id : undefined} aria-pressed={b.key === chosen.key} aria-label={`${t('gradient.band', { n: n + 1 })}, ${b.color}`}
              onClick={() => setSel(b.key)}
              onKeyDown={e => {
                if (e.key !== 'Delete' && e.key !== 'Backspace') return;
                remove(b.key);
                e.preventDefault();
              }} />
          ))}
          {bands?.slice(1).map((b, n) => (
            <button key={`edge ${b.key}`} type="button" role="slider" className="gedge" style={{ left: `${bands[n].to}%` }} aria-label={t('gradient.edge', { n: n + 1 })}
              aria-valuemin={reachOf(bands, n)[0]} aria-valuemax={reachOf(bands, n)[1]} aria-valuenow={bands[n].to} aria-valuetext={`${bands[n].to}%`}
              onPointerDown={e => { if (e.button === 0) dragEdge(e, n, bands); }}
              onKeyDown={e => {
                const place = stepped(e, bands[n].to);
                if (place === null) return;
                putBands(moveEdge(bands, n, place));
                e.preventDefault();
              }} />
          ))}
          {!bands && stops.map((s, n) => (
            <button key={s.key} type="button" role="slider" className={cx('gstop', s.key === chosen.key && 'on')} style={{ left: `${s.at}%`, color: s.color }}
              id={n === 0 ? id : undefined} aria-label={t('gradient.stop', { n: n + 1 })} aria-valuemin={0} aria-valuemax={100} aria-valuenow={s.at} aria-valuetext={`${s.at}%, ${s.color}`}
              onPointerDown={e => { if (e.button === 0) { setSel(s.key); drag(e, s.key, stops); } }}
              onFocus={() => setSel(s.key)}
              onKeyDown={e => {
                const place = stepped(e, s.at);
                if (place !== null) change(s.key, { at: place });
                else if (e.key === 'Delete' || e.key === 'Backspace') remove(s.key);
                else return;
                e.preventDefault();
              }} />
          ))}
        </div>
        <div className="gedit">
          <div className="field sm mono">
            <Popover positioning={{ position: 'below', align: 'start', offset: 6 }} trapFocus
              onOpenChange={(_, d) => { if (!d.open) settle(); }}>
              <PopoverTrigger disableButtonEnhancement>
                <button type="button" className="chip" style={{ background: chosen.color }} aria-label={t('color.custom')} />
              </PopoverTrigger>
              {/* Each drag or key press in the picker is a step of its own, as in a color row's. */}
              <PopoverSurface className="pop picker" aria-label={t('color.custom')} onPointerUp={settle} onKeyUp={settle}>
                <ColorPicker color={hsv} onColorChange={(_, d) => {
                  setHsv(d.color);
                  if (!gesture.current) gesture.current = newGesture();
                  recolor(hsvToHex(d.color), gesture.current);
                }}>
                  <ColorArea />
                  <ColorSlider />
                  <AlphaSlider />
                </ColorPicker>
              </PopoverSurface>
            </Popover>
            <input value={hex} maxLength={9} spellCheck={false} aria-label={t('color.hex', { label: t(bands ? 'gradient.band' : 'gradient.stop', { n: at + 1 }) })}
              onChange={e => setHex(e.currentTarget.value)} onBlur={commitHex} onKeyDown={e => e.key === 'Enter' && commitHex()} />
          </div>
          <PickButton onPick={hex => { const v = withAlpha(hex, chosen.color); if (v !== chosen.color) recolor(v); }} />
          {bands
            ? <NumberInput label={t('gradient.width')} value={widthOf(bands, at)} min={1} max={widest(bands, at)} step={1} digits={0} unit="%"
                onCommit={width => putBands(widen(bands, at, width))} />
            : <NumberInput label={t('gradient.position')} value={stops[at].at} min={0} max={100} step={1} digits={0} unit="%"
                onCommit={place => change(chosen.key, { at: place })} />}
          {bands && <IconButton size="sm" label={t('gradient.bands.add')} tip={full ? t('gradient.bands.full', { n: MAX_BANDS }) : undefined} icon={<Add16Regular />} disabled={full} onClick={() => add(bands)} />}
          <IconButton size="sm" label={t(bands ? 'gradient.bands.remove' : 'gradient.remove')} icon={<Delete16Regular />} disabled={list.length <= least} onClick={() => remove(chosen.key)} />
        </div>
        <div className="swatches gpresets" role="group" aria-label={t('gradient.presets')}>
          {presets.map(p => (
            <button key={p.name} type="button" aria-pressed={current === formatStops(p.colors)} aria-label={t(p.name)} title={t(p.name)} style={{ background: cssGradient(p.colors) }}
              onClick={() => {
                const next = keyed(p.colors), made = bands && keyed(bandsOf(next)!);
                setSel((made ?? next)[0].key);
                if (made) putBands(made);
                else put(next);
              }} />
          ))}
        </div>
      </div>
    </Prop>
  );
}

/* --- a setting or an adjustment of an instance --- */
export function writer(instId: string, key: string) {
  return (v: string | number, gesture?: number) => (gesture ? liveSet(instId, { [key]: String(v) }, gesture) : setValue(instId, key, v));
}

export function AdjustmentField({ instId, a, onReset, sub }: { instId: string; a: Adjustment; onReset: () => void; sub?: boolean }) {
  const id = `adj-${instId}-${a.key}`.replace(/\./g, '_');
  const write = writer(instId, a.key);
  const common = { id, label: a.label, detail: a.detail || undefined, modified: a.modified, onReset, sub };
  switch (a.control) {
    case 'slider':
      // A font's weight is one of its named weights, as Windows' and Office's font lists say them.
      if (a.key.endsWith('.weight')) {
        const options = [];
        for (let w = Math.ceil(a.min / 100) * 100; w <= a.max; w += 100) options.push({ value: String(w), label: t('weight.label', { name: weightName(w), w }) });
        return <ChoiceField {...common} options={options} value={String(Math.round(+a.value / 100) * 100)} write={write} />;
      }
      return <NumberField {...common} min={a.min} max={a.max} step={a.step} value={a.value} view={viewFor(a.key, a.step)} write={write}
        proportional={isPanelSize(a.key)} />;
    case 'choice':
      return <ChoiceField {...common} options={a.options} value={a.value} write={write} />;
    case 'color':
      return <ColorField {...common} value={a.value} write={write} />;
    case 'colors':
      return <GradientField {...common} value={a.value} write={write} />;
    case 'font':
      return <FontField {...common} value={a.value} write={write} onImport={() => importFont(instId, a.key)} />;
    case 'toggle':
      return <ToggleField {...common} value={a.value === 'true'} write={on => write(on ? 'true' : 'false')} />;
  }
}

// A switch that turns one value on and off, with the slider for that value under it while the
// switch is in the state that shows it (a format 1 backdrop and how strong it is). The slider
// starts at the switch's own value; turning the switch puts the slider back, so off is off and on
// starts again from there. The switch's reset puts back both. The slider also shows where its value
// was set by hand in the other state, so that what is drawn can be seen and put back.
function StrengthField({ instId, setting: s, strength, onReset }: { instId: string; setting: Setting; strength: NonNullable<Setting['strength']>; onReset: (keys: string[]) => void }) {
  const write = writer(instId, s.id);
  return (
    <>
      <ToggleField id={`set-${instId}-${s.id}`} label={s.label} detail={s.detail || undefined} modified={s.modified || strength.modified}
        value={s.value === 'on'} write={on => write(on ? 'on' : 'off')} onReset={() => onReset([s.id, strength.key])} />
      {(s.value === strength.when || strength.modified) && (
        <AdjustmentField instId={instId} a={strength} sub onReset={() => onReset([strength.key])} />
      )}
    </>
  );
}

// `onReset` is given the keys to put back: the setting's own, with a strength its slider's, and the
// one value it stands for when it is all there is to it (the native side writes either, as the value asked takes).
// `sub` sets it under the switch above it. A setting that takes another's value until set says so.
// `viewKey` is the key its units are read from (viewFor), where that is not its own.
// With `write`, a value goes there instead of to the theme (the Editor's preview of a theme page, editor/exposed.ts).
export function SettingField({ instId, setting: s, onReset, sub, viewKey, write: own }: {
  instId: string; setting: Setting; onReset: (keys: string[]) => void; sub?: boolean; viewKey?: string; write?: (v: string | number, gesture?: number) => void;
}) {
  if (s.kind === 'toggle' && s.strength) return <StrengthField instId={instId} setting={s} strength={s.strength} onReset={onReset} />;
  const id = `set-${instId}-${s.id}`;
  const write = own ?? writer(instId, s.id);
  const follows = s.follows && !s.modified ? t('inspector.follows', { name: s.followsLabel ?? s.follows }) : '';
  const detail = [follows, s.detail].filter(Boolean).join(' ') || undefined;
  const common = { id, label: s.label, detail, modified: s.modified, sub, onReset: () => onReset(s.adjusts ? [s.id, s.adjusts] : [s.id]) };
  switch (s.kind) {
    case 'number':
      // A font's weight, as its named weights (AdjustmentField).
      if (s.unit === 'weight') {
        const options = [];
        for (let w = Math.ceil(s.min / 100) * 100; w <= s.max; w += 100) options.push({ value: String(w), label: t('weight.label', { name: weightName(w), w }) });
        return <ChoiceField {...common} options={options} value={String(Math.round(+s.value / 100) * 100)} write={write} />;
      }
      return <NumberField {...common} min={s.min} max={s.max} step={s.step} value={s.value}
        view={s.unit || s.zeroNone ? unitView(s.unit, !!s.zeroNone, s.step) : viewFor(viewKey ?? s.id, s.step)} write={write}
        proportional={!!s.adjusts && isPanelSize(s.adjusts)} />;
    case 'toggle':
      return <ToggleField {...common} value={s.value === 'on'} write={on => write(on ? 'on' : 'off')} />;
    case 'color':
      return <ColorField {...common} value={s.value} write={write} />;
    case 'colors':
      return <GradientField {...common} value={s.value} write={write} />;
    case 'font':
      return <FontField {...common} value={s.value} write={write} onImport={() => importFont(instId, s.id)} filesOnly={s.files} />;
    case 'file':
      return <PageFileField {...common} value={s.value} fileName={s.fileName ?? ''} missing={!!s.missing} write={write} onImport={() => importPageFile(s.id)} />;
    case 'sound':
      return <SoundField {...common} value={s.value} fileName={s.fileName ?? ''} missing={!!s.missing} write={write} onImport={() => importSound(instId, s.id)} />;
    case 'date':
      return <DateField {...common} value={s.value} write={write} />;
    case 'text':
      return <TextField {...common} value={s.value} write={write} />;
    case 'place':
      return <PlaceField {...common} value={s.value} write={write} />;
    case 'picture':
      return <PictureField {...common} value={s.value} fileName={s.fileName ?? ''} missing={!!s.missing} width={s.width ?? 0}
        height={s.height ?? 0} write={write} onImport={() => importPicture(instId, s.id)} />;
    default:
      return <ChoiceField {...common} options={s.options} value={s.value} write={write} />;
  }
}

/* --- a format 2 component's picture --- */
// A picture of the person's own, kept in the library (app/src/host.cpp ImportPicture): a small copy of
// it beside its name and size and a button that removes it, and under them one that chooses another
// -- one short row in every language, as the panel is narrow. With none
// chosen, the lock screen shows none, while the canvas draws a sample in its place so that the
// component can be placed: the line under the buttons says so. A picture the library does not have (a
// theme exported without its pictures, say) is said to be missing, and another can be chosen.
function PictureField({ id, label, detail, value, fileName, missing, width, height, modified, write, onReset, onImport, sub }: Common & {
  value: string;
  fileName: string;
  missing: boolean;
  width: number;
  height: number;
  write: (v: string) => void;
  onImport: () => void;
}) {
  const { busy } = useStore();
  // The library's copy that cannot be read after all shows as a picture that cannot be shown.
  const [unread, setUnread] = useState('');
  const chosen = !!value && !missing;
  const name = chosen ? fileName : t(missing ? 'inspector.picture.missing' : 'inspector.picture.none');
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} sub={sub} top summary={name}>
      <div id={id} className="ppicture" role="group" aria-labelledby={id + '-label'}>
        <div className="ppicture-row">
          <span className={cx('ppicture-thumb', !chosen && 'empty')} aria-hidden="true">
            {chosen && unread !== value ? <img src={pictureUrl(value)} alt="" draggable={false} onError={() => setUnread(value)} />
              : missing || chosen ? <ImageOff20Regular /> : <Image20Regular />}
          </span>
          <span className="ppicture-what">
            <span className={cx('ellipsis', !chosen && 'quiet')} title={chosen ? fileName : undefined}>{name}</span>
            {chosen && width > 0 && height > 0 && <span className="t-cap3">{`${width} × ${height}`}</span>}
          </span>
          {value && <IconButton size="sm" label={t('inspector.picture.remove')} icon={<Delete16Regular />} onClick={() => write('')} />}
        </div>
        <div className="ppicture-actions">
          <Button size="sm" shield disabled={!!busy} onClick={onImport}>{t('inspector.picture.choose')}</Button>
        </div>
        {!chosen && <p className="inote">{t(missing ? 'inspector.picture.missing.detail' : 'inspector.picture.none.detail')}</p>}
      </div>
    </Prop>
  );
}

/* --- a web wallpaper's file --- */
// What its page shows or plays of its own, or a file the person chose, kept in the library; the button
// beside it picks another.
function PageFileField({ id, label, detail, value, fileName, missing, modified, write, onReset, onImport }: Common & {
  value: string;
  fileName: string;
  missing: boolean;
  write: (v: string) => void;
  onImport: () => void;
}) {
  const options: Choice[] = [
    { value: '', label: t('inspector.page_file.own') },
    ...(value ? [{ value, label: missing ? t('inspector.page_file.missing') : fileName || value }] : []),
  ];
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} summary={options.find(o => o.value === value)?.label}>
      <Select id={id} label={label} size="sm" options={options} value={value} onChange={write} />
      <IconButton size="sm" label={t('inspector.page_file.choose')} icon={<FolderOpen16Regular />} onClick={onImport} />
    </Prop>
  );
}

/* --- a plugin's sound file --- */
// The plugin's own sound, or one the person chose, which is kept in the library; the button beside
// it picks another file.
function SoundField({ id, label, detail, value, fileName, missing, modified, write, onReset, onImport }: Common & {
  value: string;
  fileName: string;
  missing: boolean;
  write: (v: string) => void;
  onImport: () => void;
}) {
  const options: Choice[] = [
    { value: '', label: t('inspector.plugin_file.own_sound') },
    ...(value ? [{ value, label: missing ? t('inspector.plugin_file.missing') : fileName || value }] : []),
  ];
  return (
    <Prop id={id} label={label} detail={detail} modified={modified} onReset={onReset} summary={options.find(o => o.value === value)?.label}>
      <Select id={id} label={label} size="sm" options={options} value={value} onChange={write} />
      <IconButton size="sm" label={t('inspector.music.choose')} icon={<FolderOpen16Regular />} onClick={onImport} />
    </Prop>
  );
}
