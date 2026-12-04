// Runs alc and collects what it prints. alc writes UTF-8; it runs without a window.
import { execFile } from 'child_process';
import { AlcProgram, invocation } from './locate';

export interface RunResult {
  /** alc's exit code; undefined when it did not run or was ended. */
  code?: number;
  stdout: string;
  stderr: string;
  /** Why alc did not run or did not finish: not found, could not start, took too long. */
  failure?: string;
}

/** alc's exit codes (alc/src/main.cpp). */
export const enum Exit {
  Ok = 0,
  Refused = 1,
  Usage = 2,
  NoParser = 3,
}

export function runAlc(program: AlcProgram, args: string[], cwd: string, timeoutMs: number): Promise<RunResult> {
  const call = invocation(program.path, args, process.env.ComSpec || 'cmd.exe');
  return new Promise((resolve) => {
    execFile(
      call.file,
      call.args,
      {
        cwd,
        encoding: 'utf8',
        windowsHide: true,
        windowsVerbatimArguments: call.verbatim,
        timeout: timeoutMs,
        maxBuffer: 16 * 1024 * 1024,
      },
      (error, stdout, stderr) => {
        const result: RunResult = { stdout: stdout ?? '', stderr: stderr ?? '' };
        if (!error) {
          result.code = 0;
        } else if (typeof error.code === 'number') {
          result.code = error.code;
        } else if (error.killed || error.signal) {
          result.failure = `${program.path} did not finish within ${Math.round(timeoutMs / 1000)} seconds`;
        } else if (error.code === 'ENOENT') {
          result.failure = `${program.path} is not there`;
        } else {
          result.failure = `${program.path} could not be started: ${error.message}`;
        }
        resolve(result);
      },
    );
  });
}
