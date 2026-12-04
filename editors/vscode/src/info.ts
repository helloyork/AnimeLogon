// What `alc info --json` printed, turned into the status bar's words. alc prints one line:
//   {"alc","arch","protocol":{"oldest","newest"},
//    "animelogon":{"installed","folder","version"},
//    "parser":{"path","from","animelogon","oldest","newest","protocol","problem"},
//    "webview2":{"version"},"project":{"root","kind"},"ok"}
// Plain Node: the unit tests run it.

export interface Info {
  alc?: string;
  arch?: string;
  animelogon?: { installed?: boolean; folder?: string; version?: string };
  parser?: { path?: string; from?: string; animelogon?: string; protocol?: number; problem?: string };
  webview2?: { version?: string };
  ok?: boolean;
}

export function parseInfo(stdout: string): Info | undefined {
  for (const line of stdout.split(/\r?\n/)) {
    const text = line.trim();
    if (!text.startsWith('{')) continue;
    try {
      const v: unknown = JSON.parse(text);
      if (v && typeof v === 'object' && 'parser' in v && 'ok' in v) return v as Info;
    } catch {
      // Not the line alc info prints.
    }
  }
  return undefined;
}

export type StatusState = 'ok' | 'not-installed' | 'unusable' | 'no-alc';

export interface Status {
  state: StatusState;
  /** The status bar's words. */
  text: string;
  /** What hovering over it says. */
  tooltip: string;
}

/**
 * The status for what `alc info --json` printed, or for alc not running at all (`info`
 * undefined, `why` saying what went wrong).
 */
export function statusOf(info: Info | undefined, why = ''): Status {
  if (!info)
    return {
      state: 'no-alc',
      text: 'alc not installed',
      tooltip: `${why || 'The extension found no alc to run.'}\nSelect to install alc.`,
    };
  const parser = info.parser ?? {};
  const installed = info.animelogon ?? {};
  const alc = info.alc ? `alc ${info.alc}` : 'alc';
  if (info.ok) {
    const version = parser.animelogon || installed.version || '';
    const from = parser.from && parser.from !== 'AnimeLogon' ? ` (from ${parser.from})` : '';
    return {
      state: 'ok',
      text: version ? `AnimeLogon ${version}` : 'AnimeLogon',
      tooltip: `${alc} checks with ${parser.path ?? 'the parser'}${from}. Select for alc info.`,
    };
  }
  const problem = parser.problem || 'alc found no parser it can work with.';
  if (!installed.installed && !parser.from)
    return { state: 'not-installed', text: 'AnimeLogon not installed', tooltip: `${problem}\nSelect for alc info.` };
  let text = 'AnimeLogon: no parser';
  if (/alc is too old/i.test(problem)) text = 'alc too old';
  else if (/is too old for this alc/i.test(problem)) text = `AnimeLogon ${parser.animelogon || installed.version || ''} too old`.replace('  ', ' ');
  else if (/has no parser/i.test(problem)) text = `AnimeLogon ${installed.version || ''} has no parser`.replace('  ', ' ');
  return { state: 'unusable', text, tooltip: `${problem}\nSelect for alc info.` };
}

/**
 * Whether alc refused because the parser reads no plugins (AnimeLogon 1.1.0's): it exits 3 and says
 * "The parser of AnimeLogon 1.1.0 reads no plugins: update AnimeLogon to check and pack them."
 */
export function readsNoPlugins(code: number | undefined, stderr: string): boolean {
  return code === 3 && /reads no plugins/i.test(stderr);
}

/** The project the active editor is in, as the status bar names it. */
export interface ActiveProject {
  kind: 'component' | 'theme' | 'plugin';
  name: string;
  root: string;
}

/** The codicon each kind of project is shown with, in the status bar and the Projects view. */
export const KIND_ICON: Readonly<Record<ActiveProject['kind'], string>> = {
  component: 'layout',
  theme: 'symbol-color',
  plugin: 'plug',
};

/** Each kind's name at the start of a sentence. */
export const KIND_WORD: Readonly<Record<ActiveProject['kind'], string>> = { component: 'Component', theme: 'Theme package', plugin: 'Plugin' };

/**
 * The status bar item: the AnimeLogon alc works with (or what is missing), after the active editor's
 * project when there is one, shown by its kind's icon and its name ("clock · AnimeLogon 1.1.0").
 * A warning icon takes the kind's place when alc cannot work, or when the project is a plugin and
 * the parser reads none (`noPlugins` says so in alc's words).
 */
export function statusDisplay(status: Status, project?: ActiveProject, noPlugins?: string): { text: string; tooltip: string } {
  const pluginsMissing = project?.kind === 'plugin' && !!noPlugins && status.state === 'ok';
  const words = pluginsMissing ? `${status.text} reads no plugins` : status.text;
  const tooltip = pluginsMissing ? `${noPlugins}\n${status.tooltip}` : status.tooltip;
  if (!project) return { text: `$(${status.state === 'ok' ? 'check' : 'warning'}) ${words}`, tooltip };
  const icon = status.state === 'ok' && !pluginsMissing ? KIND_ICON[project.kind] : 'warning';
  return {
    text: `$(${icon}) ${project.name} · ${words}`,
    tooltip: `${KIND_WORD[project.kind]} ${project.name}: ${project.root}\n${tooltip}`,
  };
}
