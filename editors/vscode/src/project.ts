// The project a file belongs to, found as alc finds it (alc/src/project.cpp): from the file's folder
// upwards, the first folder holding component.alc (a component), theme.xml (a theme package) or
// plugin.xml (a plugin), in that order, stopping at a folder that holds .git (a repository's root
// holds many projects, or none) or at the drive's root. The theme a plugin comes with, its theme\
// folder, belongs to the plugin. The disk is reached through `ProjectFs`, so the unit tests give
// their own.
//
// theme.xml and plugin.xml are common names (Android, Eclipse and Cordova use them), so a folder
// holding one is taken for AnimeLogon's only when the file looks like AnimeLogon's; one that does not
// ends the search, as alc's search would end there too.
import * as path from 'path';

export type ProjectKind = 'component' | 'theme' | 'plugin';

export const KINDS: readonly ProjectKind[] = ['component', 'theme', 'plugin'];

export interface Project {
  root: string;
  kind: ProjectKind;
  /** The project's own file: component.alc, theme.xml or plugin.xml. */
  mainFile: string;
}

export interface ProjectFs {
  exists(absolute: string): boolean;
  isDirectory(absolute: string): boolean;
  /** The start of a file, as text; undefined when it cannot be read. */
  head(absolute: string): string | undefined;
}

/** The file each kind of project is known by. */
export const MAIN_FILE: Readonly<Record<ProjectKind, string>> = {
  component: 'component.alc',
  theme: 'theme.xml',
  plugin: 'plugin.xml',
};

/** The three files a project is known by, as a glob for workspace searches. */
export const MAIN_FILES_GLOB = '**/{component.alc,theme.xml,plugin.xml}';

export function isMainFileName(name: string): boolean {
  const lower = name.toLowerCase();
  return lower === 'component.alc' || lower === 'theme.xml' || lower === 'plugin.xml';
}

/** "component", "theme package", "plugin". */
export function kindLabel(kind: ProjectKind): string {
  return kind === 'theme' ? 'theme package' : kind;
}

/** The project's name: its folder's. */
export function projectName(project: Project): string {
  return path.win32.basename(project.root);
}

// AnimeLogon's theme.xml has a <theme> element; another program's (Android's <resources>) has not.
export function looksLikeTheme(head: string | undefined): boolean {
  return head !== undefined && /<theme[\s>/]/.test(head);
}

// AnimeLogon's plugin.xml has a <plugin> element with a contract attribute, which the format
// requires; Eclipse's and Cordova's plugin.xml have a <plugin> element without one.
export function looksLikePlugin(head: string | undefined): boolean {
  return head !== undefined && /<plugin\s[^>]*\bcontract\s*=/.test(head);
}

/** The project `start` (a file or a folder) is in, or undefined when it is in none. */
export function findProject(start: string, fs: ProjectFs): Project | undefined {
  let dir = path.win32.normalize(start);
  if (!fs.isDirectory(dir)) dir = path.win32.dirname(dir);
  for (;;) {
    const parent = path.win32.dirname(dir);
    const component = path.win32.join(dir, MAIN_FILE.component);
    if (fs.exists(component)) return { root: dir, kind: 'component', mainFile: component };
    const theme = path.win32.join(dir, MAIN_FILE.theme);
    if (fs.exists(theme)) {
      // A plugin's theme\ folder: alc names the folder exactly so.
      const ownerPlugin = path.win32.join(parent, MAIN_FILE.plugin);
      if (parent !== dir && path.win32.basename(dir) === 'theme' && fs.exists(ownerPlugin))
        return looksLikePlugin(fs.head(ownerPlugin)) ? { root: parent, kind: 'plugin', mainFile: ownerPlugin } : undefined;
      return looksLikeTheme(fs.head(theme)) ? { root: dir, kind: 'theme', mainFile: theme } : undefined;
    }
    const plugin = path.win32.join(dir, MAIN_FILE.plugin);
    if (fs.exists(plugin)) return looksLikePlugin(fs.head(plugin)) ? { root: dir, kind: 'plugin', mainFile: plugin } : undefined;
    if (fs.exists(path.win32.join(dir, '.git')) || parent === dir) return undefined;
    dir = parent;
  }
}

const same = (a: string, b: string) => a.toLowerCase() === b.toLowerCase();

/**
 * The projects that the main files a workspace search found make, each once, by their roots. A file
 * makes a project only when it is that project's own file: a theme.xml beside a component.alc, or
 * in a plugin's theme\ folder, is part of the other project, not one of its own.
 */
export function projectsFromFiles(files: Iterable<string>, fs: ProjectFs): Project[] {
  const byRoot = new Map<string, Project>();
  for (const file of files) {
    const project = findProject(file, fs);
    if (project && same(project.mainFile, path.win32.normalize(file))) byRoot.set(project.root.toLowerCase(), project);
  }
  return [...byRoot.values()].sort((a, b) => a.root.toLowerCase().localeCompare(b.root.toLowerCase()));
}

/** Whether `inner` is `outer` or inside it. */
export function isAtOrInside(outer: string, inner: string): boolean {
  const rel = path.win32.relative(outer, inner);
  return rel === '' || (rel !== '..' && !rel.startsWith('..\\') && !path.win32.isAbsolute(rel));
}
