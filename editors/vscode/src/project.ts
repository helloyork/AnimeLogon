// The project a file belongs to, found as alc finds it (alc/src/project.cpp): from the file's folder
// upwards, the first folder holding component.alc (a component) or theme.xml (a theme package),
// stopping at a folder that holds .git (a repository's root holds many projects, or none) or at the
// drive's root. The disk is reached through `ProjectFs`, so the unit tests give their own.
import * as path from 'path';

export type ProjectKind = 'component' | 'theme';

export interface Project {
  root: string;
  kind: ProjectKind;
  /** The project's own file: component.alc or theme.xml. */
  mainFile: string;
}

export interface ProjectFs {
  exists(absolute: string): boolean;
  isDirectory(absolute: string): boolean;
  /** The start of a file, as text; undefined when it cannot be read. */
  head(absolute: string): string | undefined;
}

// theme.xml is a common name. A folder holding one is taken for a theme package only when the file
// has a <theme> element, as AnimeLogon's do, so that another program's theme.xml is not checked
// (and covered in problems) as one.
export function looksLikeTheme(head: string | undefined): boolean {
  return head !== undefined && /<theme[\s>/]/.test(head);
}

/** The project `start` (a file or a folder) is in, or undefined when it is in none. */
export function findProject(start: string, fs: ProjectFs): Project | undefined {
  let dir = path.win32.normalize(start);
  if (!fs.isDirectory(dir)) dir = path.win32.dirname(dir);
  for (;;) {
    const component = path.win32.join(dir, 'component.alc');
    if (fs.exists(component)) return { root: dir, kind: 'component', mainFile: component };
    const theme = path.win32.join(dir, 'theme.xml');
    if (fs.exists(theme)) return looksLikeTheme(fs.head(theme)) ? { root: dir, kind: 'theme', mainFile: theme } : undefined;
    const parent = path.win32.dirname(dir);
    if (fs.exists(path.win32.join(dir, '.git')) || parent === dir) return undefined;
    dir = parent;
  }
}
