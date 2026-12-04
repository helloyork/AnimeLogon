// The rotation as the page words it, shared by the bar at the library's foot and the rotation's page:
// when a list moves on, the days a period begins on, and what comes next.
import { list, t as tr, tn, type Key } from '../i18n';
import { canRotate, periodLabel } from '../store';
import type { Rotation, RotationPeriod } from '../types';
import type { Choice } from '../ui/controls';

// When a list of the rotation moves on: every few minutes or hours, every day, after each lock, or
// only as its period begins.
const MINUTES = [5, 10, 15, 30, 60, 120, 180, 360, 720, 1440];
export const everyLabel = (m: number) =>
  m === 1440 ? tr('library.rotation.every_day') : m % 60 === 0 ? tn('library.rotation.every_hours', m / 60) : tn('library.rotation.every_minutes', m);
// How list `n` moves on (0 the main list, n the n-th period), and what it holds.
export function ruleOf(r: Rotation, n: number) {
  const p = n > 0 ? r.periods[n - 1] : undefined;
  return p ? { trigger: p.trigger, minutes: p.minutes, order: p.order } : { trigger: r.trigger, minutes: r.minutes, order: r.order };
}
export const themesOf = (r: Rotation, n: number) => (n > 0 ? r.periods[n - 1]?.themes ?? [] : r.themes);
export function whenChoices(r: Rotation, n: number): Choice[] {
  const rule = ruleOf(r, n);
  const minutes = MINUTES.includes(rule.minutes) ? MINUTES : [...MINUTES, rule.minutes].sort((a, b) => a - b);  // one set by hand
  // Waiting for the period to begin means something once there are periods.
  const start = n > 0 || (r.periodsOn && r.periods.length > 0) || rule.trigger === 'start'
    ? [{ value: 'start', label: tr(n > 0 ? 'library.rotation.every_start' : 'library.rotation.every_start_rest') }]
    : [];
  return [...start, ...minutes.map(m => ({ value: String(m), label: everyLabel(m) })), { value: 'lock', label: tr('library.rotation.every_lock') }];
}
// The choice of whenChoices a rule has.
export const whenValue = (rule: ReturnType<typeof ruleOf>) => (rule.trigger === 'interval' ? String(rule.minutes) : rule.trigger);
export const orderChoices = (): Choice[] => [
  { value: 'sequential', label: tr('library.rotation.order.sequential') },
  { value: 'shuffle', label: tr('library.rotation.order.shuffle') },
];

// Times of day as settings.ini writes them, HH:MM, and the days of the week as it counts them,
// Monday first.
export const hhmm = (m: number) => `${String(Math.floor(m / 60)).padStart(2, '0')}:${String(m % 60).padStart(2, '0')}`;
export const minutesOf = (t: string) => Number(t.slice(0, 2)) * 60 + Number(t.slice(3, 5));
export const DAYS = ['mon', 'tue', 'wed', 'thu', 'fri', 'sat', 'sun'] as const;
export const dayName = (i: number) => tr(`library.rotation.day.${DAYS[i]}` as Key);
export const EVERY_DAY = 0x7f, WEEKDAYS = 0x1f, WEEKEND = 0x60;
export const MAX_PERIODS = 24;  // kRotationPeriodMax in settings.h
export function daysLabel(days: number) {
  if (days === EVERY_DAY) return tr('library.rotation.every_day');
  if (days === WEEKDAYS) return tr('library.rotation.weekdays');
  if (days === WEEKEND) return tr('library.rotation.weekend');
  return list(DAYS.map((_, i) => i).filter(i => days & (1 << i)).map(dayName));
}
export const daysText = (days: number) => DAYS.filter((_, i) => days & (1 << i)).join(',');
// Whether a period runs past midnight into the next day.
export const overnight = (p: RotationPeriod) => p.end !== '00:00' && minutesOf(p.end) < minutesOf(p.start);

// How a list moves on, in a few words: 每天 · 每 30 分钟 · 随机; 固定显示 with one theme. `count` is
// how many themes the list shows, which for the main list can be the theme in use alone while
// nothing has been added to it (store.ts listShown): the words follow what is shown beside them.
export function listSummary(r: Rotation, n: number, count = themesOf(r, n).length) {
  const p = n > 0 ? r.periods[n - 1] : undefined;
  const rule = ruleOf(r, n);
  const how = !count ? [tr('library.rotation.no_themes')]
    : count === 1 ? [tr('library.rotation.fixed')]
    : [whenChoices(r, n).find(c => c.value === whenValue(rule))?.label ?? '', tr(`library.rotation.order.${rule.order}` as Key)];
  return [...(p ? [daysLabel(p.days)] : []), ...how].filter(Boolean).join(' · ');
}

// When a change comes, in a few words: 18:00, tomorrow 06:00, Saturday 06:00.
function whenText(at: number, now: number) {
  const d = new Date(at), today = new Date(now);
  const time = hhmm(d.getHours() * 60 + d.getMinutes());
  const days = Math.round((new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime() -
    new Date(today.getFullYear(), today.getMonth(), today.getDate()).getTime()) / 86400000);
  if (days <= 0) return tr('library.rotation.when_today', { time });
  if (days === 1) return tr('library.rotation.when_tomorrow', { time });
  return tr('library.rotation.when_day', { day: dayName((d.getDay() + 6) % 7), time });
}
function changeText(r: Rotation, now: number) {
  const when = whenText(r.change.at, now);
  const p = r.change.list > 0 ? r.periods[r.change.list - 1] : undefined;
  return p ? tr('library.rotation.change_to_period', { when, period: periodLabel(p) }) : tr('library.rotation.change_to_rest', { when });
}

// Stands for the next theme's name in a sentence, so that the bar can set the name apart.
export const NAME = '\u0001';

// What the running rotation does next, in a few words: the list in force moving on by its interval
// or at the next lock, to the theme named when it is known (NAME marks where), or the next change of
// list when that comes first. Before the logon screen has counted any time (just started), how often
// it moves on. Empty when nothing is to happen.
export function nextStep(r: Rotation, now: number, next: string) {
  if (!r.on || !canRotate(r)) return '';
  const rule = ruleOf(r, r.active);
  const moves = themesOf(r, r.active).length >= 2 && rule.trigger !== 'start';
  const named = next ? { name: NAME } : null;
  let own = '';
  if (moves && rule.trigger === 'lock') own = named ? tr('library.rotation.next_lock_to', named) : tr('library.rotation.next_lock');
  else if (moves && !r.next) own = everyLabel(rule.minutes);
  else if (moves) {
    const minutes = Math.ceil((r.next - now) / 60000);
    own = minutes <= 1
      ? (named ? tr('library.rotation.next_soon_to', named) : tr('library.rotation.next_soon'))
      : (named ? tn('library.rotation.next_in_to', minutes, named) : tn('library.rotation.next_in', minutes));
  }
  // A change of list that comes before the interval is up is what happens next.
  const change = r.change.at > 0 ? changeText(r, now) : '';
  if (change && moves && rule.trigger === 'interval' && r.next && r.change.at <= r.next) return change;
  return [own, change].filter(Boolean).join(' · ');
}
