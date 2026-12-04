// What New Project needs to know before it runs `alc new`: the templates `alc templates --json`
// lists, and whether a folder name is one alc new would make. alc prints one line:
//   {"templates":[{"name","kind":"component"|"theme","about","files":[...]}...]}
// alc new refuses a folder that is there already and not empty; Windows refuses names with
// < > : " / \ | ? *, control characters, a dot or space at the end, and the names it keeps for
// devices. Nothing here touches VS Code or the disk (what is there is asked of the caller), so the
// unit tests run it with plain Node.
import { ProjectKind } from './project';

export interface Template {
  name: string;
  kind: ProjectKind;
  about: string;
  files: string[];
}

/** The templates `alc templates --json` printed, or undefined when it printed none. */
export function parseTemplates(stdout: string): Template[] | undefined {
  for (const line of stdout.split(/\r?\n/)) {
    const text = line.trim();
    if (!text.startsWith('{')) continue;
    try {
      const v = JSON.parse(text) as { templates?: unknown };
      if (!v || !Array.isArray(v.templates)) continue;
      return (v.templates as Array<Record<string, unknown>>)
        .filter((t) => t && typeof t.name === 'string' && t.name)
        .map((t) => ({
          name: t.name as string,
          kind: t.kind === 'theme' || t.kind === 'plugin' ? t.kind : 'component',
          about: typeof t.about === 'string' ? t.about : '',
          files: Array.isArray(t.files) ? t.files.filter((f): f is string => typeof f === 'string') : [],
        }));
    } catch {
      // Not the line alc templates prints.
    }
  }
  return undefined;
}

// CON, PRN, AUX, NUL, COM1-9 and LPT1-9 (and the superscript ¹²³ forms Windows also keeps), alone or
// before an extension.
const DEVICE = /^(con|prn|aux|nul|com[1-9¹²³]|lpt[1-9¹²³])(\..*)?$/i;

/** Why `name` cannot be a new project's folder on Windows, or undefined when it can. */
export function folderNameProblem(name: string): string | undefined {
  if (!name.trim()) return 'Type a name for the new folder.';
  if (/[<>:"/\\|?*\x00-\x1f]/.test(name)) return 'A folder name cannot hold < > : " / \\ | ? * or control characters: Windows does not allow them.';
  if (/[. ]$/.test(name)) return 'A folder name cannot end with a dot or a space on Windows.';
  if (DEVICE.test(name)) return `Windows keeps the name ${name.split('.')[0].toUpperCase()} for a device: pick another.`;
  if (name.length > 255) return 'A folder name is at most 255 characters long on Windows.';
  return undefined;
}

/** What is at a path, as far as alc new cares. */
export type PathState = 'none' | 'file' | 'empty-folder' | 'folder';

/** Why alc new would refuse to make its project at a path in `state`, or undefined when it would not. */
export function targetProblem(name: string, state: PathState): string | undefined {
  if (state === 'file') return `There is a file named ${name} there already.`;
  if (state === 'folder') return `${name} is there already, and not empty.`;
  return undefined;
}

/** "my-clock": the name New Project offers for a template, one not taken when `taken` says so. */
export function suggestedName(template: string, taken: (name: string) => boolean): string {
  const base = `my-${template}`;
  if (!taken(base)) return base;
  for (let n = 2; n < 100; ++n) if (!taken(`${base}-${n}`)) return `${base}-${n}`;
  return base;
}
