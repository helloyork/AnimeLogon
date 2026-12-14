// The page's own controls, drawn by styles/controls.css on the scale in styles/tokens.css. What
// needs a layer over the page (menus, lists of options, tooltips, dialogs) is Fluent's, restyled
// in styles/fluent.css; everything else is here.
import { useEffect, useRef, useState, type ButtonHTMLAttributes, type CSSProperties, type KeyboardEvent, type ReactElement, type ReactNode, type Ref } from 'react';
import { t } from '../i18n';
import { Combobox as FluentCombobox, Dropdown, Option, Tooltip } from '@fluentui/react-components';
import { ArrowCounterclockwise16Regular, ChevronDown12Regular, Info16Regular } from '@fluentui/react-icons';
import { UacShield } from '../icons';

export const cx = (...names: (string | false | null | undefined)[]) => names.filter(Boolean).join(' ');

/* --- buttons --- */
export type ButtonProps = ButtonHTMLAttributes<HTMLButtonElement> & {
  variant?: 'secondary' | 'primary' | 'ghost';
  size?: 'md' | 'sm' | 'xs';
  icon?: ReactNode;
  // Windows' shield before the words: this asks for an administrator's approval.
  shield?: boolean;
  danger?: boolean;
  quiet?: boolean;
  // What it does, beyond the words on it, and its key: shown as an icon's name is.
  tip?: string;
  ref?: Ref<HTMLButtonElement>;
};

export function Button({ variant = 'secondary', size = 'md', icon, shield, danger, quiet, tip, className, children, type = 'button', ...rest }: ButtonProps) {
  const iconOnly = !children;
  const button = (
    <button type={type} className={cx('btn', variant !== 'secondary' && variant, size !== 'md' && size, iconOnly && 'icon', danger && 'danger', quiet && 'quiet', className)} {...rest}>
      {shield && <UacShield className="shield" />}
      {icon}
      {children}
    </button>
  );
  return tip ? <Tooltip content={tip} relationship="description" withArrow={false}>{button}</Tooltip> : button;
}

// A button that is only an icon: its name is said as a tooltip and to screen readers.
export function IconButton({ label, tip, ...rest }: Omit<ButtonProps, 'children'> & { label: string; tip?: string }) {
  return (
    <Tooltip content={tip ?? label} relationship="label" withArrow={false}>
      <Button variant="ghost" aria-label={label} {...rest} />
    </Tooltip>
  );
}

// An information icon beside a control, explaining it: the words show while it is pointed at or has
// the focus, and are read as its description after its name.
export function InfoTip({ label, text }: { label: string; text: string }) {
  return (
    <Tooltip content={{ children: text, className: 'tip-wide' }} relationship="description" withArrow={false} positioning="below-end">
      <button type="button" className="infotip" aria-label={label}><Info16Regular /></button>
    </Tooltip>
  );
}

// Puts a modified value back as the theme has it.
export function ResetButton({ onClick, label = t('field.reset') }: { onClick: () => void; label?: string }) {
  return <IconButton size="xs" quiet label={label} icon={<ArrowCounterclockwise16Regular />} onClick={onClick} />;
}

/* --- switches --- */
export function Switch({ checked, onChange, label, id, disabled, labelledBy }: {
  checked: boolean;
  onChange: (on: boolean) => void;
  label?: string;
  id?: string;
  disabled?: boolean;
  labelledBy?: string;
}) {
  return (
    <input type="checkbox" role="switch" className="switch" id={id} checked={checked} disabled={disabled} aria-label={label} aria-labelledby={labelledBy}
      onChange={e => onChange(e.currentTarget.checked)} />
  );
}

/* --- sliders --- */
// How many places along its track a proportional slider has: finer than a pixel of any track.
const SPAN = 1000;

// Moves freely; `onChange` follows the thumb and `onDone` says when it is let go.
// `proportional` lays the values out by ratio rather than by difference, for a size: every stretch
// of the track grows or shrinks what it sizes by the same factor, so the small sizes most things
// have take as much of the track as the large ones and a pixel moved changes a small thing as
// gently as a large one. It needs min above 0. The arrow keys step by `step` either way.
export function Slider({ id, label, min, max, step, value, onChange, onDone, disabled, proportional }: {
  id?: string;
  label?: string;
  min: number;
  max: number;
  step: number;
  value: number;
  onChange: (v: number) => void;
  onDone?: () => void;
  disabled?: boolean;
  proportional?: boolean;
}) {
  if (proportional && min > 0 && max > min) {
    const ratio = Math.log(max / min);
    const at = Math.min(1, Math.max(0, Math.log(Math.max(value, min) / min) / ratio));
    const valueAt = (place: number) => Math.min(max, Math.max(min, roundTo(min * Math.exp((place / SPAN) * ratio), step)));
    const move = (v: number) => {
      const next = Math.min(max, Math.max(min, roundTo(v, step)));
      if (next !== value) onChange(next);
    };
    return (
      <input type="range" className="slider" id={id} aria-label={label} aria-valuetext={String(value)} min={0} max={SPAN} step={1}
        value={Math.round(at * SPAN)} disabled={disabled} style={{ '--f': String(at) } as CSSProperties}
        onChange={e => move(valueAt(+e.currentTarget.value))}
        onKeyDown={e => {
          const by = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 10, PageDown: -10 }[e.key];
          if (by) {
            e.preventDefault();
            move(value + by * step);
          } else if (e.key === 'Home' || e.key === 'End') {
            e.preventDefault();
            move(e.key === 'Home' ? min : max);
          }
        }}
        onPointerUp={onDone} onKeyUp={onDone} onBlur={onDone} />
    );
  }
  const f = max > min ? Math.min(1, Math.max(0, (value - min) / (max - min))) : 0;
  return (
    <input type="range" className="slider" id={id} aria-label={label} min={min} max={max} step={step} value={value} disabled={disabled}
      style={{ '--f': String(f) } as CSSProperties}
      onChange={e => onChange(+e.currentTarget.value)} onPointerUp={onDone} onKeyUp={onDone} onBlur={onDone} />
  );
}

/* --- numbers --- */
function roundTo(v: number, step: number) {
  const digits = (String(step).split('.')[1] || '').length;
  return +(Math.round(v / step) * step).toFixed(digits);
}

// A number typed or stepped with the arrow keys, kept between min and max; Enter or leaving the
// field writes it, Esc puts back what it was.
export function NumberInput({ id, label, value, min, max, step, digits, unit, onCommit, size = 'sm' }: {
  id?: string;
  label?: string;
  value: number;
  min: number;
  max: number;
  step: number;
  digits: number;
  unit?: string;
  onCommit: (v: number, alt: boolean) => void;  // `alt`: written with Alt held as Enter was pressed
  size?: 'md' | 'sm';
}) {
  const [text, setText] = useState<string | null>(null);
  const shown = text ?? value.toFixed(digits);
  const chars = Math.max(min.toFixed(digits).length, max.toFixed(digits).length, 2);
  const write = (v: number, alt = false) => {
    const next = Math.min(max, Math.max(min, roundTo(v, step)));
    if (next !== value) onCommit(next, alt);
  };
  const commit = (alt = false) => {
    if (text == null) return;
    const typed = parseFloat(text.replace('−', '-').replace(/[^\d.+-]/g, ''));
    setText(null);
    if (Number.isFinite(typed)) write(typed, alt);
  };
  const key = (e: KeyboardEvent<HTMLInputElement>) => {
    if (e.key === 'Enter') commit(e.altKey);
    else if (e.key === 'Escape') { setText(null); e.currentTarget.blur(); }
    else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
      e.preventDefault();
      setText(null);
      write(value + (e.key === 'ArrowUp' ? 1 : -1) * step * (e.shiftKey ? 10 : 1));
    }
  };
  return (
    <label className={cx('field', 'num', size === 'sm' && 'sm')}>
      <input id={id} aria-label={label} inputMode="decimal" value={shown} style={{ width: chars + 0.5 + 'ch' }}
        onFocus={e => e.currentTarget.select()} onChange={e => setText(e.currentTarget.value)} onBlur={() => commit()} onKeyDown={key} />
      {unit && <span className="unit">{unit}</span>}
    </label>
  );
}

// A time of day as HH:MM (24-hour), typed or stepped a quarter of an hour with the arrow keys (an hour
// with Shift); Enter or leaving the field writes it, Esc puts back what it was. 9, 930 and 9:30 are
// read as 09:00, 09:30 and 09:30.
const dayTime = (m: number) => `${String(Math.floor(m / 60)).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`;
function readDayTime(text: string): number | null {
  const m = /^(\d{1,2})(?:[:：.]?(\d{2}))?$/.exec(text.trim());
  if (!m) return null;
  const h = Number(m[1]), min = m[2] ? Number(m[2]) : 0;
  return h < 24 && min < 60 ? h * 60 + min : null;
}
export function TimeInput({ id, label, value, onCommit, size = 'sm' }: {
  id?: string;
  label?: string;
  value: string;
  onCommit: (v: string) => void;
  size?: 'md' | 'sm';
}) {
  // What is typed, or a time written and not yet come back as `value`: the next step goes on from it.
  const [text, setText] = useState<string | null>(null);
  useEffect(() => setText(null), [value]);
  const write = (m: number) => {
    const next = dayTime(((m % 1440) + 1440) % 1440);
    setText(next === value ? null : next);
    if (next !== value) onCommit(next);
  };
  const commit = () => {
    if (text == null) return;
    const typed = readDayTime(text);
    if (typed != null) write(typed);
    else setText(null);
  };
  const key = (e: KeyboardEvent<HTMLInputElement>) => {
    if (e.key === 'Enter') commit();
    else if (e.key === 'Escape') { setText(null); e.currentTarget.blur(); }
    else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
      e.preventDefault();
      const now = readDayTime(text ?? value) ?? 0;
      const step = e.shiftKey ? 60 : 15;
      // To the next quarter (or hour) in that direction, then on by whole steps.
      write(e.key === 'ArrowUp' ? Math.floor(now / step) * step + step : Math.ceil(now / step) * step - step);
    }
  };
  return (
    <label className={cx('field', 'num', 'time', size === 'sm' && 'sm')}>
      <input id={id} aria-label={label} inputMode="numeric" value={text ?? value} style={{ width: '5.5ch' }}
        onFocus={e => e.currentTarget.select()} onChange={e => setText(e.currentTarget.value)} onBlur={commit} onKeyDown={key} />
    </label>
  );
}

// A line of text, written when Enter is pressed or the field is left.
export function TextInput({ id, label, value, onCommit, size = 'md', maxLength, mono, autoFocus, onEnter, live, placeholder }: {
  id?: string;
  label?: string;
  value: string;
  onCommit?: (v: string) => void;
  size?: 'md' | 'sm';
  maxLength?: number;
  mono?: boolean;
  autoFocus?: boolean;
  onEnter?: () => void;
  live?: (v: string) => void;  // every keystroke, for dialogs that hold the value themselves
  placeholder?: string;
}) {
  const [text, setText] = useState(value);
  useEffect(() => setText(value), [value]);
  return (
    <label className={cx('field', size === 'sm' && 'sm', mono && 'mono')}>
      <input id={id} aria-label={label} value={text} maxLength={maxLength} autoFocus={autoFocus} spellCheck={false} placeholder={placeholder}
        onFocus={e => e.currentTarget.select()}
        onChange={e => { setText(e.currentTarget.value); live?.(e.currentTarget.value); }}
        onBlur={() => onCommit?.(text)}
        onKeyDown={e => { if (e.key === 'Enter') { onCommit?.(text); onEnter?.(); } }} />
    </label>
  );
}

/* --- a few short choices side by side --- */
// One that is `disabled` stays in its place, greyed, and the arrow keys pass over it.
export function Segmented({ label, options, value, onChange, id }: { label: string; options: { value: string; label: string; disabled?: boolean }[]; value: string; onChange: (v: string) => void; id?: string }) {
  const refs = useRef<(HTMLButtonElement | null)[]>([]);
  const at = Math.max(0, options.findIndex(o => o.value === value));
  const move = (e: KeyboardEvent, d: number) => {
    e.preventDefault();
    let i = at;
    for (let n = 0; n < options.length; n++) {
      i = (i + d + options.length) % options.length;
      if (!options[i].disabled) break;
    }
    onChange(options[i].value);
    refs.current[i]?.focus();
  };
  return (
    <div className="seg" role="radiogroup" aria-label={label} id={id}>
      {options.map((o, i) => (
        <button key={o.value} ref={el => { refs.current[i] = el; }} type="button" role="radio" aria-checked={i === at} tabIndex={i === at ? 0 : -1} disabled={o.disabled}
          onClick={() => onChange(o.value)}
          onKeyDown={e => {
            if (e.key === 'ArrowRight' || e.key === 'ArrowDown') move(e, 1);
            else if (e.key === 'ArrowLeft' || e.key === 'ArrowUp') move(e, -1);
          }}>
          {o.label}
        </button>
      ))}
    </div>
  );
}

/* --- one of a list: Fluent's dropdown, drawn as the page's fields are --- */
export interface Choice {
  value: string;
  label: string;
  hint?: string;  // a dimmed word after the label, in a SearchSelect's list (a font from a file)
  apart?: boolean;  // a line over it, in a Select's list: it begins another group
}

export function Select({ id, label, options, value, onChange, size = 'md', disabled, className }: {
  id?: string;
  label?: string;
  options: Choice[];
  value: string;
  onChange: (v: string) => void;
  size?: 'md' | 'sm';
  disabled?: boolean;
  className?: string;
}) {
  const selected = options.find(o => o.value === value);
  const shown = selected?.label ?? value;
  // The chosen entry in a span of its own, so that one too long for the field (a file's name) is
  // cut with an ellipsis rather than wrapping out of it; the whole of it shows when pointed at. Fluent's button that
  // clears it, which these never show and which has an English name, is left out.
  return (
    <Dropdown id={id} aria-label={label} disabled={disabled} className={cx('select', size === 'sm' && 'sm', className)} size={size === 'sm' ? 'small' : 'medium'}
      expandIcon={<ChevronDown12Regular />} clearButton={null} listbox={{ className: 'listbox' }} positioning={{ position: 'below', align: 'start', offset: 4 }}
      button={{ children: <span className="value">{shown}</span>, title: shown }}
      value={shown} selectedOptions={[value]} onOptionSelect={(_, d) => d.optionValue != null && d.optionValue !== value && onChange(d.optionValue)}>
      {options.map(o => <Option key={o.value} value={o.value} text={o.label} className={o.apart ? 'apart' : undefined}>{o.label}</Option>)}
    </Dropdown>
  );
}

// The button that opens a list one can type into, as a screen reader names it: Fluent's own name for it is English.
export const openList = (label: string, icon: ReactElement) => ({ children: icon, 'aria-label': t('common.open_list', { name: label }) });

// A list one can also type into to find an entry (the fonts). What is typed only searches: emptying
// the field, or typing what no entry starts with, leaves the choice as it was, and closing the list
// without picking shows the chosen entry again. An action, when given, is the list's first entry
// whatever is typed (importing a font file): picking it runs it and leaves the choice as it was.
const ACTION = ' action';  // no entry's value starts with a space: font names are trimmed
export function SearchSelect({ id, label, options, value, onChange, size = 'sm', render, placeholder, action }: {
  id?: string;
  label: string;
  options: Choice[];
  value: string;
  onChange: (v: string) => void;
  size?: 'md' | 'sm';
  render?: (o: Choice) => CSSProperties;
  placeholder?: string;
  action?: { label: string; icon?: ReactElement; run: () => void };
}) {
  const current = options.find(o => o.value === value)?.label ?? value;
  const [query, setQuery] = useState<string | null>(null);
  const q = (query ?? '').trim().toLowerCase();
  const shown = (q ? options.filter(o => o.label.toLowerCase().includes(q) || o.value.toLowerCase().includes(q)) : options).slice(0, 200);
  // Fluent reports a selection with no value whenever the typed text stops matching the chosen entry
  // (on deleting its last letter, say). That is not a choice: taking it as one put the chosen entry's
  // name back into the field under the cursor, so nothing could be typed after it.
  const pick = (optionValue: string | undefined) => {
    if (optionValue == null) return;
    setQuery(null);
    if (optionValue === ACTION) action?.run();
    else if (optionValue !== value) onChange(optionValue);
  };
  // The chosen entry, too long for the field (a font's full name), is cut with an ellipsis
  // (fluent.css) and shows whole when pointed at, as Select's does.
  return (
    <FluentCombobox id={id} aria-label={label} className={cx('select', size === 'sm' && 'sm')} size={size === 'sm' ? 'small' : 'medium'}
      expandIcon={openList(label, <ChevronDown12Regular />)} listbox={{ className: 'listbox' }} positioning={{ position: 'below', align: 'start', offset: 4 }}
      value={query ?? current} title={query === null ? current : undefined} selectedOptions={[value]} placeholder={placeholder}
      onChange={e => setQuery(e.target.value)} onOpenChange={(_, d) => !d.open && setQuery(null)}
      onOptionSelect={(_, d) => pick(d.optionValue)}>
      {action && (
        <Option key={ACTION} value={ACTION} text={action.label} className="action" checkIcon={action.icon}>
          {action.label}
        </Option>
      )}
      {shown.map(o => (
        <Option key={o.value || '-'} value={o.value} text={o.label} style={render?.(o)}>
          {o.label}
          {o.hint && <span className="hint">{o.hint}</span>}
        </Option>
      ))}
    </FluentCombobox>
  );
}

/* --- progress and breadcrumbs --- */
// `value` in percent, or null while how far it is is not known: then a short stretch runs across.
export function Progress({ value, label }: { value: number | null; label: string }) {
  if (value === null)
    return (
      <div className="progress indeterminate" role="progressbar" aria-label={label}>
        <i />
      </div>
    );
  return (
    <div className="progress" role="progressbar" aria-label={label} aria-valuemin={0} aria-valuemax={100} aria-valuenow={Math.round(value)}>
      <i style={{ width: Math.max(0, Math.min(100, value)) + '%' }} />
    </div>
  );
}

// Where one is, each level above it a way back: Themes / 4K, Components / Clock / Time.
export function Crumbs({ label, items, className }: { label: string; items: { label: string; go?: () => void }[]; className?: string }) {
  return (
    <nav className={cx('crumbs', className)} aria-label={label}>
      {items.map((it, i) => (
        <span key={i} style={{ display: 'contents' }}>
          {i > 0 && <span className="sep" aria-hidden="true">/</span>}
          {it.go ? <button type="button" className="crumb" onClick={it.go}>{it.label}</button> : <span className="crumb now" aria-current="page">{it.label}</span>}
        </span>
      ))}
    </nav>
  );
}
