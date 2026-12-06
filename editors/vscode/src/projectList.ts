// The workspace's projects as the commands and the Projects view use them: which project a command
// run without a file acts on, how a project is named in a list, and which workspace folder each is
// in. Nothing here touches VS Code or the disk, so the unit tests run it with plain Node.
import * as path from 'path';
import { isAtOrInside, kindLabel, Project, ProjectKind, projectName } from './project';

export type Choice =
  /** The project to act on. */
  | { project: Project }
  /** Several would do: the person picks one of these. */
  | { pick: Project[] }
  /** None would do; `wrongKind` is the active editor's project when it is of another kind. */
  | { none: true; wrongKind?: Project };

/**
 * The project a command that works on `kinds` acts on when it is given no file: the active editor's
 * project when it is of such a kind; else the workspace's only project of such a kind; else a choice
 * among the workspace's projects of such kinds.
 */
export function chooseProject(kinds: readonly ProjectKind[], active: Project | undefined, workspace: readonly Project[]): Choice {
  if (active && kinds.includes(active.kind)) return { project: active };
  const fitting = workspace.filter((p) => kinds.includes(p.kind));
  if (fitting.length === 1) return { project: fitting[0] };
  if (fitting.length > 1) return { pick: fitting };
  return active ? { none: true, wrongKind: active } : { none: true };
}

/** What a command works on, in words: "a component (a folder with component.alc)". */
export function describeKinds(kinds: readonly ProjectKind[]): string {
  const has = (k: ProjectKind) => kinds.includes(k);
  if (kinds.length === 1 && has('component')) return 'a component (a folder with component.alc)';
  if (kinds.length === 1 && has('theme')) return 'a theme package (a folder with theme.xml)';
  if (kinds.length === 1 && has('plugin')) return 'a plugin (a folder with plugin.xml)';
  const names = kinds.map((k) => `a ${kindLabel(k)}`);
  return names.length <= 1 ? (names[0] ?? 'a project') : `${names.slice(0, -1).join(', ')} or ${names[names.length - 1]}`;
}

export interface Folder {
  name: string;
  path: string;
}

/** The workspace folder `target` is in: the innermost, when folders are nested. */
export function folderOf(target: string, folders: readonly Folder[]): Folder | undefined {
  let best: Folder | undefined;
  for (const f of folders) if (isAtOrInside(f.path, target) && (!best || f.path.length > best.path.length)) best = f;
  return best;
}

/**
 * Where a project is, for a list: its folder relative to its workspace folder, with that folder's
 * name in front when the workspace has several ("clock", "components\clock", "Shared: clock"). A
 * project outside every workspace folder is named by its whole path.
 */
export function relativePlace(root: string, folders: readonly Folder[]): string {
  const folder = folderOf(root, folders);
  if (!folder) return root;
  const rel = path.win32.relative(folder.path, root) || '.';
  return folders.length > 1 ? `${folder.name}: ${rel}` : rel;
}

export interface PickItem {
  label: string;
  description: string;
  detail: string;
  project: Project;
}

/** The quick pick's items for projects: name, kind and place, in the order of their places. */
export function pickItems(projects: readonly Project[], folders: readonly Folder[]): PickItem[] {
  return projects
    .map((p) => ({ label: projectName(p), description: kindLabel(p.kind), detail: relativePlace(p.root, folders), project: p }))
    .sort((a, b) => a.detail.toLowerCase().localeCompare(b.detail.toLowerCase()));
}

export interface Group {
  /** Undefined for projects outside every workspace folder. */
  folder?: Folder;
  projects: Project[];
}

/**
 * The projects by workspace folder, in the folders' order, each folder's projects in the order of
 * their places; folders without a project are left out.
 */
export function groupByFolder(projects: readonly Project[], folders: readonly Folder[]): Group[] {
  const groups = new Map<Folder | undefined, Project[]>();
  for (const f of folders) groups.set(f, []);
  for (const p of projects) {
    const f = folderOf(p.root, folders);
    const list = groups.get(f);
    if (list) list.push(p);
    else groups.set(f, [p]);
  }
  const out: Group[] = [];
  for (const [folder, list] of groups) {
    if (!list.length) continue;
    list.sort((a, b) => relativePlace(a.root, folders).toLowerCase().localeCompare(relativePlace(b.root, folders).toLowerCase()));
    out.push(folder ? { folder, projects: list } : { projects: list });
  }
  return out;
}

/**
 * The folders a new project could be made in, nearest first: the folder holding the active editor's
 * project, the workspace folders, then the other folders that already hold projects (a repository's
 * components\, say), each once and at most `limit` in all.
 */
export function parentChoices(active: Project | undefined, folders: readonly Folder[], projects: readonly Project[], limit = 8): string[] {
  const out: string[] = [];
  const add = (p: string) => {
    if (out.length < limit && !out.some((o) => o.toLowerCase() === p.toLowerCase())) out.push(p);
  };
  if (active) add(path.win32.dirname(active.root));
  for (const f of folders) add(f.path);
  for (const p of projects) add(path.win32.dirname(p.root));
  return out;
}
