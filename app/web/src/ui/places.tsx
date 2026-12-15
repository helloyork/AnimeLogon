// Choosing a place: searching the cities AnimeLogon carries by name as one types, in the interface
// language, or giving a latitude and a longitude ("31.23, 121.47"). The settings app answers from its
// place list, made from GeoNames (app/src/placesearch.h). A component's <place> setting
// (editor/fields.tsx) and a Feed <place> module (feed/FeedPage.tsx) both use it.
import { useEffect, useState, type KeyboardEvent } from 'react';
import { Combobox as FluentCombobox, Option } from '@fluentui/react-components';
import { Search16Regular } from '@fluentui/react-icons';
import { t, type Lang } from '../i18n';
import { discard, ORIGIN, send } from '../native';
import { cx, openList } from './controls';

export type PlaceNames = Record<Lang, string>;
export interface FoundPlace {
  name: string;     // in the interface language
  region: string;   // its first-level region's name; empty where it has none or is named as its country is
  country: string;
  lat: number;
  lon: number;
  tz: string;       // its IANA time zone
  names: PlaceNames;
  value: string;    // "lat,lon", as a <place> setting keeps it
}

// A latitude and a longitude typed as "31.23, 121.47", "31.23 121.47" or "31.23，121.47"; else null.
export function coordinatesOf(text: string): { lat: number; lon: number } | null {
  const m = /^\s*([+-]?\d+(?:\.\d+)?)\s*(?:[,，]\s*|\s+)([+-]?\d+(?:\.\d+)?)\s*$/.exec(text);
  if (!m) return null;
  const lat = Number(m[1]), lon = Number(m[2]);
  return Math.abs(lat) <= 90 && Math.abs(lon) <= 180 ? { lat, lon } : null;
}

async function ask<T>(path: string): Promise<T | null> {
  try {
    const response = await fetch(ORIGIN + path, { cache: 'no-store' });
    if (response.ok) return (await response.json()) as T;
    discard(response);
    return null;
  } catch {
    return null;
  }
}
// The places one of whose names starts with `text`, the most populous first.
export const findPlaces = async (text: string, n = 8) => (await ask<FoundPlace[]>(`places?q=${encodeURIComponent(text)}&n=${n}`)) ?? [];
// The place a point is at or near; null where the app has no place list.
export const placeNear = (lat: number, lon: number) => ask<FoundPlace>(`places/near?lat=${lat}&lon=${lon}`);
// Where a place is, after its name: its region and its country.
export const whereOf = (p: FoundPlace) => [p.region, p.country].filter(Boolean).join(' · ');

// The place at or near a point, looked up again when the point or the interface language changes;
// null while it is not known.
export function usePlaceNear(point: { lat: number; lon: number } | null, lang: string): FoundPlace | null {
  const [here, setHere] = useState<FoundPlace | null>(null);
  const lat = point?.lat, lon = point?.lon;
  useEffect(() => {
    if (lat === undefined || lon === undefined) return setHere(null);
    let live = true;
    placeNear(lat, lon).then(p => live && setHere(p));
    return () => { live = false; };
  }, [lat, lon, lang]);
  return here;
}

const COORDINATES = ' coordinates';  // no place's value starts with a space
// The search box. What is typed is looked up a moment after the last key; choosing a place gives it,
// choosing the coordinates typed gives them, and Enter takes the first entry when none is highlighted.
// `shown` is what the box says while nothing is typed: the place chosen now.
export function PlaceSearch({ id, label, shown, title, size = 'sm', disabled, onPick, onCoordinates }: {
  id?: string;
  label: string;
  shown?: string;
  title?: string;
  size?: 'sm' | 'md';
  disabled?: boolean;
  onPick: (p: FoundPlace) => void;
  onCoordinates: (lat: number, lon: number) => void;
}) {
  const [query, setQuery] = useState<string | null>(null);
  const [found, setFound] = useState<FoundPlace[]>([]);
  const typed = (query ?? '').trim();
  const coordinates = coordinatesOf(typed);
  useEffect(() => {
    if (!typed || coordinates) return setFound([]);
    let live = true;
    const timer = setTimeout(() => findPlaces(typed).then(r => live && setFound(r)), 80);
    return () => { live = false; clearTimeout(timer); };
  }, [typed]);
  const done = () => {
    setQuery(null);
    setFound([]);
  };
  const pick = (v: string | undefined) => {
    if (v === COORDINATES && coordinates) onCoordinates(coordinates.lat, coordinates.lon);
    else if (v !== undefined && found[Number(v)]) onPick(found[Number(v)]);
    else return;
    done();
  };
  const enter = (e: KeyboardEvent<HTMLInputElement>) => {
    if (e.key !== 'Enter' || e.currentTarget.getAttribute('aria-activedescendant')) return;
    if (!coordinates && !found.length) return;
    e.preventDefault();
    pick(coordinates ? COORDINATES : '0');
  };
  const [before, after] = t('place.credit', { source: '\u0000' }).split('\u0000');
  return (
    <FluentCombobox id={id} aria-label={label} title={title} className={cx('select', size === 'sm' && 'sm', 'placesearch')}
      size={size === 'sm' ? 'small' : 'medium'} disabled={disabled}
      expandIcon={openList(label, <Search16Regular />)} listbox={{ className: 'listbox' }} positioning={{ position: 'below', align: 'start', offset: 4 }}
      value={query ?? shown ?? ''} selectedOptions={[]} placeholder={t('place.search')}
      onChange={e => setQuery(e.target.value)} onKeyDown={enter} onOpenChange={(_, d) => !d.open && setQuery(null)}
      onOptionSelect={(_, d) => pick(d.optionValue)}>
      {coordinates && (
        <Option value={COORDINATES} text={typed}>{t('place.coordinates', { lat: coordinates.lat, lon: coordinates.lon })}</Option>
      )}
      {found.map((p, i) => (
        <Option key={`${p.value}-${i}`} value={String(i)} text={p.name}>
          {p.name}
          <span className="hint">{whereOf(p)}</span>
        </Option>
      ))}
      {typed && !coordinates && !found.length && <Option disabled value=" none" text={typed}>{t('place.none')}</Option>}
      {found.length > 0 && <Option disabled value=" credit" text="" className="credit">{before}GeoNames{after}</Option>}
    </FluentCombobox>
  );
}

// Where the places come from, with a link to it: under a Feed place, and on the About page.
export function PlaceCredit() {
  const [before, after] = t('place.credit', { source: '\u0000' }).split('\u0000');
  return (
    <p className="t-cap3 placecredit">
      {before}
      <button type="button" className="link" onClick={() => send('link', { to: 'geonames' })}>GeoNames</button>
      {after}
    </p>
  );
}
