// The author's own presets in the Editor: what there are, as the native side has read them (app/src/host_presets.cpp), and
// what is done with them: one saved of an effect, a layer of particles, a chain's sway or physics or the camera, put on
// another, renamed, deleted and had back, taken out to a file and in from one.
import { useSyncExternalStore } from 'react';
import { currentLang, t as tr, tn, type Key } from '../i18n';
import { send } from '../native';
import { pv } from '../preview';
import { getState, openDialog, toast } from '../store';
import type { FromNative, OwnPreset, PresetAnswer, PresetKind, Worn } from '../types';
import { put, take, type PresetOf } from './presetapply';
import { effectName } from './scenewords';
import { edit, scene, theCatalog } from './scene';

/* --- what there are --- */
type Listed = Extract<FromNative, { type: 'presets' }>;
export type Presets = Pick<Listed, 'list' | 'deleted' | 'unread'>;
let now: Presets = { list: [], deleted: [], unread: [] };
const told = new Set<() => void>();
const listen = (f: () => void) => {
  told.add(f);
  return () => { told.delete(f); };
};
// In the order of their names; those deleted, the last first.
export const presets = () => now;
export const usePresets = () => useSyncExternalStore(listen, presets);
export function setPresets({ list, deleted, unread }: Presets) {
  now = { list: [...list].sort((a, b) => a.name.localeCompare(b.name, currentLang(), { numeric: true })), deleted, unread };
  told.forEach(f => f());
}
// Asked for as a project is opened, and where they are listed: another Editor may have saved some since.
export const askPresets = () => send('presetList');

// Several presets can have the same values, ours and the author's own. Which of the author's own was chosen for an effect, a
// strand or a layer is not part of the theme: it is kept on this computer, by project, and then by what it was chosen for.
const CHOSEN_KEPT = 'editor.presets';
type Chosen = Record<string, Record<string, string>>;
function chosenKept(): Chosen {
  try {
    const kept = JSON.parse(globalThis.localStorage?.getItem(CHOSEN_KEPT) ?? '{}');
    return Object.fromEntries(Object.entries(kept ?? {}).filter((e): e is [string, Record<string, string>] => !!e[1] && typeof e[1] === 'object'));
  } catch {
    return {};
  }
}
let chosen = chosenKept();
type ChosenFor = Exclude<PresetOf, { kind: 'effect' }> | { kind: 'effect'; effect: { id: string } };
const forWhat = (of: ChosenFor) => [of.kind, of.kind === 'effect' ? of.effect.id : of.kind === 'particles' ? of.layer.id : of.kind === 'camera' ? '' : `${of.layer.id}/${of.bone}`].join(' ');
const inProject = () => getState().project?.id ?? '';
export const presetChosen = (of: ChosenFor): string => chosen[inProject()]?.[forWhat(of)] ?? '';
// `preset`: the id of one of the author's own, or '' for one of ours, which is what nothing kept means.
export function choosePreset(of: ChosenFor, preset: string) {
  const project = inProject(), what = forWhat(of);
  if (presetChosen(of) === preset) return;
  const all = chosenKept(), { [project]: mine = {}, ...others } = all, { [what]: _, ...rest } = mine, next = preset ? { ...rest, [what]: preset } : rest;
  chosen = Object.keys(next).length ? { ...others, [project]: next } : others;
  globalThis.localStorage?.setItem(CHOSEN_KEPT, JSON.stringify(chosen));
  now = { ...now };
  told.forEach(f => f());
}

// Those that can be put on it.
export const presetsFor = (of: PresetOf, list: OwnPreset[]) => list.filter(p => p.kind === of.kind && (of.kind !== 'effect' || p.type === of.effect.type));

const KINDS: Record<Exclude<PresetKind, 'effect'>, Key> = { particles: 'fx.group.particles', sway: 'bones.sway', physics: 'bones.physics', camera: 'layers.camera' };
// What it is a preset of: the effect, or the kind.
export const kindLabel = (kind: PresetKind, type = '') => (kind === 'effect' ? effectName(type) : tr(KINDS[kind]));

/* --- what is asked of the native side --- */
const answers = new Map<number, (a: PresetAnswer) => void>();
export function presetAnswered(a: PresetAnswer) {
  answers.get(a.seq)?.(a);
  answers.delete(a.seq);
}
function askPreset(op: string, args: Record<string, unknown>): Promise<PresetAnswer> {
  const seq = ++pv.seq;
  return new Promise(done => {
    answers.set(seq, done);
    send(op, { ...args, seq });
  });
}
const refused = (title: Key, a: PresetAnswer) => { if (a.why) openDialog({ kind: 'problem', title: tr(title), text: a.why }); };

// The pictures particles of a preset wear, asked for once: a preset's never change.
const worn = new Map<string, Worn[]>(), wanted = new Map<string, ((w: Worn[]) => void)[]>();
export function setPresetPictures(m: { id: string; pictures: Worn[] }) {
  worn.set(m.id, m.pictures);
  wanted.get(m.id)?.forEach(f => f(m.pictures));
  wanted.delete(m.id);
}
export const wornNow = (p: OwnPreset): Worn[] | undefined => (p.pictures.length ? worn.get(p.id) : []);
export function wornOf(p: OwnPreset): Promise<Worn[]> {
  const there = wornNow(p);
  if (there) return Promise.resolve(there);
  return new Promise(done => {
    const waiting = wanted.get(p.id);
    if (waiting) return void waiting.push(done);
    wanted.set(p.id, [done]);
    send('presetPictures', { id: p.id, seq: ++pv.seq });
  });
}

/* --- what is done with them --- */
// Keeps what it is now as a preset, under a name the person gives.
export function saveAsPreset(of: PresetOf, name: string) {
  const s = scene(), catalog = theCatalog();
  if (!s || !catalog) return;
  const preset = take(s, of, catalog);
  openDialog({
    kind: 'name', title: tr('preset.save.title'), value: name.slice(0, 64), action: tr('preset.save.action'), free: true,
    run: async named => {
      const a = await askPreset('presetSave', { preset: { ...preset, name: named }, ...(of.kind === 'particles' ? { layer: of.layer.id } : {}) });
      if (!a.ok) return refused('preset.refused.save', a);
      if (a.ids[0]) choosePreset(of, a.ids[0]);
      // Under another name where there was one of that name already.
      toast(tr('preset.saved', { name: now.list.find(p => p.id === a.ids[0])?.name ?? named }));
    },
  });
}

export const presetStep = (p: OwnPreset) => tr('step.preset', { name: p.name });
// What puts it on `of`, whatever it wears given.
export const presetEdits = (of: PresetOf, p: OwnPreset, pictures: Worn[], s = scene()) => {
  const catalog = theCatalog();
  return s && catalog ? put(s, of, p, catalog, { worn: pictures, name: tr('bones.physics') }) : [];
};
// What is as it was saved is left so: no loop of it is closed for coming round smoothly.
export const HOW = { loops: false } as const;
export async function applyPreset(of: PresetOf, p: OwnPreset) {
  const a = await edit(presetEdits(of, p, await wornOf(p)), { ...HOW, step: presetStep(p) });
  if (a.ok) choosePreset(of, p.id);
  return a;
}

export async function renamePreset(p: { id: string; name: string }, name: string) {
  const to = name.trim();
  if (!to || to === p.name) return;
  const a = await askPreset('presetRename', { id: p.id, name: to });
  if (!a.ok) refused('preset.refused.save', a);
}
export async function deletePreset(p: { id: string; name: string }) {
  const a = await askPreset('presetDelete', { id: p.id });
  if (a.ok) toast(tr('preset.deleted', { name: p.name }), { label: tr('edit.undo'), op: 'presetRestore', args: { id: p.id } });
  else refused('preset.refused.save', a);
}
export async function restorePreset(id: string) {
  const a = await askPreset('presetRestore', { id });
  if (!a.ok) refused('preset.refused.save', a);
}

export async function exportPresets(ids: string[], file = '') {
  const a = await askPreset('presetExport', { ids, ...(file ? { file } : {}) });
  if (a.ok) toast(tn('preset.exported', ids.length));
  else refused('preset.refused.export', a);
}
// From a file the person picks, or one dropped on the window. Its size is the native side's to refuse, but for one it is
// not worth sending there.
export async function importPresets(from: { file?: string; bytes?: string; name?: string } = {}) {
  const a = await askPreset('presetImport', from);
  if (!a.ok) return refused('preset.refused.import', a);
  toast(!a.ids.length ? tr('preset.imported_none') : a.there ? tr('preset.imported_some', { n: a.ids.length, there: a.there }) : tn('preset.imported', a.ids.length));
}

/* --- files dropped on the window --- */
const MOST_MB = 32;
const bytesOf = (file: File) => new Promise<string>((done, failed) => {
  const reader = new FileReader();
  reader.onload = () => done(String(reader.result).replace(/^[^,]*,/, ''));
  reader.onerror = () => failed(reader.error);
  reader.readAsDataURL(file);
});
async function dropped(files: File[]) {
  for (const file of files) {
    const fail = (why: string) => openDialog({ kind: 'problem', title: tr('preset.refused.import'), text: why });
    if (!/\.alpreset$/i.test(file.name)) fail(tr('preset.refused.other'));
    else if (file.size > MOST_MB * 1024 * 1024) fail(tr('preset.refused.large', { n: MOST_MB }));
    else try {
      await importPresets({ bytes: await bytesOf(file), name: file.name });
    } catch {
      fail(tr('preset.refused.unreadable'));
    }
  }
}
// Files of presets can be dropped anywhere on the Editor. What is dragged within the page is others' to take.
export function takeDroppedPresets() {
  const files = (e: DragEvent) => !!e.dataTransfer?.types.includes('Files');
  const over = (e: DragEvent) => {
    if (!files(e)) return;
    e.preventDefault();
    e.dataTransfer!.dropEffect = 'copy';
  };
  const drop = (e: DragEvent) => {
    if (!files(e)) return;
    e.preventDefault();
    void dropped([...e.dataTransfer!.files]);
  };
  window.addEventListener('dragover', over);
  window.addEventListener('drop', drop);
  return () => {
    window.removeEventListener('dragover', over);
    window.removeEventListener('drop', drop);
  };
}
