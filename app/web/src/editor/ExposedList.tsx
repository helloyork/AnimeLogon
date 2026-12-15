// The Editor's list of what the theme leaves to whoever uses it, in place of the list of layers while it is open
// (exposed.ts): the settings in no group, then each group with its settings, as the theme page shows them. A row
// says the setting's kind and, when it is shown only under another, which; one nothing uses is dimmed, as the theme
// built leaves it out. Rows are dragged to another place or group, groups among themselves; Delete takes the
// selected one away; "+" adds a setting of a kind, in the group of what is selected.
import { useMemo, useRef, useState, type KeyboardEvent as ReactKeyboardEvent, type PointerEvent as ReactPointerEvent } from 'react';
import { Menu, MenuDivider, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { Add16Regular, ArrowLeft16Regular, ChevronDown12Regular, ChevronRight12Regular, ReOrderDotsVertical16Regular } from '@fluentui/react-icons';
import { t as tr, type Key } from '../i18n';
import { useStore } from '../store';
import type { SceneSetting } from '../types';
import { cx, IconButton } from '../ui/controls';
import { openExposed, selectExposed, useExposed } from './exposed';
import { conditionOf, exposedRows, groupDrop, groupKey, groupsOf, settingDrop, settingKey, type ExposedRow } from './exposedrows';
import { edit, type Edit } from './scene';

// The most settings a scene may have (common/include/animelogon/scenegraph.h kMaxSettings).
export const MAX_SETTINGS = 64;

const folded = new Set<string>();

export const KIND_NAMES: Record<SceneSetting['kind'], Key> = {
  number: 'exposed.kind.number', color: 'exposed.kind.color', colors: 'exposed.kind.colors', toggle: 'exposed.kind.toggle', choice: 'exposed.kind.choice', image: 'exposed.kind.image',
};

// What a condition says, for the row and the list of conditions: 「Petals」 on, 「Time」 is 「Night」.
export function conditionText(when: string | undefined, settings: SceneSetting[]): string {
  const c = conditionOf(when);
  if (!c) return '';
  const s = settings.find(x => x.id === c.id), name = s?.label ?? c.id;
  if (c.show === 'on') return tr('exposed.when.on', { name });
  if (c.show === 'off') return tr('exposed.when.off', { name });
  const not = c.show.startsWith('!'), value = not ? c.show.slice(1) : c.show;
  const option = s?.options?.find(o => o.value === value)?.label ?? value;
  return tr(not ? 'exposed.when.not' : 'exposed.when.is', { name, option });
}

// A new setting of a kind, with what it starts as; in the group of what is selected.
export async function addSetting(kind: SceneSetting['kind'], group: string) {
  const label = tr(('exposed.new.' + kind) as Key);
  const base: Edit = { do: 'setting', kind, label, group };
  const more: Record<string, Record<string, unknown>> = {
    number: { min: 0, max: 1, step: 0.01, default: 0.5 },
    color: { default: '#FFFFFF' },
    toggle: { default: 'on' },
    choice: { options: [1, 2].map(n => ({ value: `option-${n}`, label: tr('exposed.option.n', { n }) })), default: 'option-1' },
  };
  const a = await edit([{ ...base, ...more[kind] }]);
  if (a.ok && a.made?.[0]) selectExposed(settingKey(a.made[0]));
}

export function ExposedList() {
  const s = useStore(), x = useExposed();
  const scene = s.project?.scene ?? null, settings = scene?.settings ?? [], groups = scene?.settingGroups ?? [];
  const [turns, setTurns] = useState(0);
  const rows = useMemo(() => exposedRows(settings, groups, folded), [settings, groups, turns]);
  const list = useRef<HTMLDivElement>(null);
  const [line, setLine] = useState<number | null>(null);
  const [lifted, setLifted] = useState('');
  const sel = rows.some(r => r.key === x.sel) ? x.sel : '';
  const selRow = rows.find(r => r.key === sel);
  const groupOfSel = selRow ? selRow.group : '';

  const fold = (label: string, on: boolean) => {
    if (on) folded.add(label);
    else folded.delete(label);
    setTurns(n => n + 1);
  };
  const remove = (r: ExposedRow) => void edit([r.kind === 'group' ? { do: 'settingGroupRemove', label: r.id } : { do: 'settingRemove', id: r.id }]);
  const addGroup = async () => {
    const names = groupsOf(settings, groups);
    let n = names.length + 1;
    while (names.includes(tr('exposed.group.n', { n }))) n++;
    const label = tr('exposed.group.n', { n });
    const a = await edit([{ do: 'settingGroup', label: '', to: label }]);
    if (a.ok) selectExposed(groupKey(label));
  };

  /* --- dragging a row --- */
  const dragged = useRef(false);
  const grab = (e: ReactPointerEvent<HTMLElement>, r: ExposedRow) => {
    if (e.button !== 0 || (e.target as HTMLElement).closest('button:not(.grip), input')) return;
    const y0 = e.clientY;
    let moving = false, act: (() => void) | null = null;
    const boxes = () => [...list.current!.querySelectorAll<HTMLElement>('[data-row]')].map(el => el.getBoundingClientRect());
    let all: DOMRect[] = [];
    const move = (ev: PointerEvent) => {
      if (!moving) {
        if (Math.abs(ev.clientY - y0) < 4) return;
        moving = true;
        all = boxes();
        setLifted(r.key);
      }
      // The line goes between the rows nearest the pointer.
      let at = all.findIndex(b => ev.clientY < b.top + b.height / 2);
      if (at < 0) at = all.length;
      act = null;
      if (r.kind === 'setting') {
        const to = settingDrop(rows, r.id, at);
        setLine(to ? at : null);
        if (to) act = () => void edit([{ do: 'settingMove', id: r.id, group: to.group, at: to.at }]);
      } else {
        const to = groupDrop(rows, r.id, at);
        setLine(to ? to.line : null);
        if (to) act = () => void edit([{ do: 'settingGroupMove', label: r.id, at: to.at }]);
      }
    };
    const end = (ev: PointerEvent | KeyboardEvent) => {
      if (ev instanceof KeyboardEvent && ev.key !== 'Escape') return;
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', end);
      window.removeEventListener('pointercancel', end);
      window.removeEventListener('keydown', end, true);
      setLine(null);
      setLifted('');
      if (!moving) return;
      ev.stopPropagation();
      dragged.current = true;
      window.setTimeout(() => { dragged.current = false; }, 0);
      if (ev.type === 'pointerup') act?.();
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', end);
    window.addEventListener('pointercancel', end);
    window.addEventListener('keydown', end, true);
  };

  /* --- the keyboard --- */
  const focusRow = (key: string) => requestAnimationFrame(() => list.current?.querySelector<HTMLElement>(`[data-key="${CSS.escape(key)}"]`)?.focus());
  const onKey = (e: ReactKeyboardEvent<HTMLElement>) => {
    const key = (e.target as HTMLElement).closest<HTMLElement>('[data-key]')?.dataset.key;
    const at = rows.findIndex(r => r.key === key), r = rows[at];
    if (!r || e.ctrlKey || e.metaKey || e.altKey) return;
    const go = (to: ExposedRow | undefined) => {
      if (!to) return;
      selectExposed(to.key);
      focusRow(to.key);
    };
    switch (e.key) {
      case 'ArrowDown': go(rows[at + 1]); break;
      case 'ArrowUp': go(rows[at - 1]); break;
      case 'Home': go(rows[0]); break;
      case 'End': go(rows.at(-1)); break;
      case 'ArrowRight': if (r.kind === 'group' && !r.open) fold(r.id, false); break;
      case 'ArrowLeft':
        if (r.kind === 'group' && r.open) fold(r.id, true);
        else if (r.group) go(rows.find(g => g.kind === 'group' && g.id === r.group));
        break;
      case 'Delete': remove(r); break;
      case 'Escape': openExposed(false); break;
      default: return;
    }
    e.preventDefault();
    e.stopPropagation();
  };

  const count = settings.length;
  return (
    <section className="layers exposed" aria-label={tr('exposed.title')} onKeyDown={onKey} data-own-keys>
      <div className="layers-head">
        <span className="exposed-title">
          <IconButton size="sm" label={tr('exposed.back')} icon={<ArrowLeft16Regular />} onClick={() => openExposed(false)} />
          <h2 className="ititle">{tr('exposed.title')}</h2>
          <span className="t-cap3 num">{tr('exposed.count', { n: count, most: MAX_SETTINGS })}</span>
        </span>
        <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
          <MenuTrigger disableButtonEnhancement>
            <IconButton size="sm" label={tr('exposed.add')} icon={<Add16Regular />} disabled={count >= MAX_SETTINGS} />
          </MenuTrigger>
          <MenuPopover className="menu">
            <MenuList>
              {(['number', 'toggle', 'choice', 'color'] as const).map(k => <MenuItem key={k} onClick={() => void addSetting(k, groupOfSel)}>{tr(KIND_NAMES[k])}</MenuItem>)}
              <MenuDivider />
              <MenuItem onClick={() => void addGroup()}>{tr('exposed.group.add')}</MenuItem>
            </MenuList>
          </MenuPopover>
        </Menu>
      </div>
      <div className="layers-list" data-scrolls role="tree" aria-label={tr('exposed.title')}>
        <div ref={list} className="rows" role="presentation">
          {rows.map((r, i) => {
            const st = r.kind === 'setting' ? settings.find(z => z.id === r.id)! : null;
            const on = r.key === sel, first = sel ? on : i === 0;
            const lineHere = line === i ? 'before' : line === rows.length && i === rows.length - 1 ? 'after' : '';
            if (!st) {
              return (
                <div key={r.key} data-row data-key={r.key} role="treeitem" aria-level={1} aria-expanded={r.open} aria-selected={on} tabIndex={first ? 0 : -1}
                  className={cx('lrow', 'xgroup', on && 'on', lifted === r.key && 'lifted', lineHere && 'line-' + lineHere)}
                  onPointerDown={e => grab(e, r)} onClick={() => { if (!dragged.current) selectExposed(r.key); }}>
                  <button type="button" className="fold" tabIndex={-1} aria-label={tr(r.open ? 'layers.fold' : 'layers.unfold', { name: r.id })}
                    onClick={e => { e.stopPropagation(); fold(r.id, !!r.open); }}>
                    {r.open ? <ChevronDown12Regular /> : <ChevronRight12Regular />}
                  </button>
                  <span className="nm ellipsis">{r.id}</span>
                  <span className="xtag num">{r.count}</span>
                </div>
              );
            }
            const when = conditionText(st.when, settings);
            return (
              <div key={r.key} data-row data-key={r.key} role="treeitem" aria-level={r.group ? 2 : 1} aria-selected={on} tabIndex={first ? 0 : -1}
                className={cx('lrow', 'xsetting', r.group && 'in', on && 'on', !st.used && 'unused', lifted === r.key && 'lifted', lineHere && 'line-' + lineHere)}
                onPointerDown={e => grab(e, r)} onClick={() => { if (!dragged.current) selectExposed(r.key); }}>
                <span className="grip" aria-hidden="true"><ReOrderDotsVertical16Regular /></span>
                <span className="nm">
                  <span className="ellipsis">{st.label}</span>
                  {when && <small className="xwhen ellipsis">{when}</small>}
                </span>
                <span className="xtag">{!st.used ? tr('exposed.unused') : tr(KIND_NAMES[st.kind])}</span>
              </div>
            );
          })}
        </div>
        <button type="button" className="xaddgroup" onClick={() => void addGroup()}>{tr('exposed.group.add')}</button>
      </div>
    </section>
  );
}
