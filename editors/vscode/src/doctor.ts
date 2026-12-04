// What `alc doctor --json` printed, turned into the status bar's words. alc prints one line:
//   {"alc","arch","protocol":{"oldest","newest"},
//    "animelogon":{"installed","folder","version"},
//    "parser":{"path","from","animelogon","oldest","newest","protocol","problem"},
//    "webview2":{"version"},"project":{"root","kind"},"ok"}
// Plain Node: the unit tests run it.

export interface Doctor {
  alc?: string;
  arch?: string;
  animelogon?: { installed?: boolean; folder?: string; version?: string };
  parser?: { path?: string; from?: string; animelogon?: string; protocol?: number; problem?: string };
  webview2?: { version?: string };
  ok?: boolean;
}

export function parseDoctor(stdout: string): Doctor | undefined {
  for (const line of stdout.split(/\r?\n/)) {
    const text = line.trim();
    if (!text.startsWith('{')) continue;
    try {
      const v: unknown = JSON.parse(text);
      if (v && typeof v === 'object' && 'parser' in v && 'ok' in v) return v as Doctor;
    } catch {
      // Not the doctor's line.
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
 * The status for what `alc doctor --json` printed, or for alc not running at all (`doctor`
 * undefined, `why` saying what went wrong).
 */
export function statusOf(doctor: Doctor | undefined, why = ''): Status {
  if (!doctor)
    return {
      state: 'no-alc',
      text: 'alc not found',
      tooltip: why || 'The extension found no alc to run. Set animelogon.alcPath, or install alc.',
    };
  const parser = doctor.parser ?? {};
  const installed = doctor.animelogon ?? {};
  const alc = doctor.alc ? `alc ${doctor.alc}` : 'alc';
  if (doctor.ok) {
    const version = parser.animelogon || installed.version || '';
    const from = parser.from && parser.from !== 'AnimeLogon' ? ` (from ${parser.from})` : '';
    return {
      state: 'ok',
      text: version ? `AnimeLogon ${version}` : 'AnimeLogon',
      tooltip: `${alc} checks with ${parser.path ?? 'the parser'}${from}. Select for alc doctor.`,
    };
  }
  const problem = parser.problem || 'alc found no parser it can work with.';
  if (!installed.installed && !parser.from)
    return { state: 'not-installed', text: 'AnimeLogon not installed', tooltip: `${problem}\nSelect for alc doctor.` };
  let text = 'AnimeLogon: no parser';
  if (/alc is too old/i.test(problem)) text = 'alc too old';
  else if (/is too old for this alc/i.test(problem)) text = `AnimeLogon ${parser.animelogon || installed.version || ''} too old`.replace('  ', ' ');
  else if (/has no parser/i.test(problem)) text = `AnimeLogon ${installed.version || ''} has no parser`.replace('  ', ' ');
  return { state: 'unusable', text, tooltip: `${problem}\nSelect for alc doctor.` };
}
