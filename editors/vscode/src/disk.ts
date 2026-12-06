// The disk as the extension reads it: whether a path is a file or a folder, the start of a file, and
// the project a file is in (project.ts, found as alc finds it).
import * as fs from 'fs';
import * as vscode from 'vscode';
import { findProject, Project, ProjectFs } from './project';
import { PathState } from './newProjectRules';

export function stat(p: string): fs.Stats | undefined {
  try {
    return fs.statSync(p);
  } catch {
    return undefined;
  }
}

export const isFile = (p: string) => !!stat(p)?.isFile();
export const isDirectory = (p: string) => !!stat(p)?.isDirectory();

export const projectFs: ProjectFs = {
  exists: (p) => !!stat(p),
  isDirectory,
  head: (p) => {
    try {
      const fd = fs.openSync(p, 'r');
      try {
        const buffer = Buffer.alloc(64 * 1024);
        return buffer.toString('utf8', 0, fs.readSync(fd, buffer, 0, buffer.length, 0));
      } finally {
        fs.closeSync(fd);
      }
    } catch {
      return undefined;
    }
  },
};

/** The project a file or folder on disk is in. */
export function projectOf(uri: vscode.Uri | undefined): Project | undefined {
  return uri && uri.scheme === 'file' ? findProject(uri.fsPath, projectFs) : undefined;
}

/** A project's root as a map's key: Windows paths differ only in case. */
export const key = (root: string) => root.toLowerCase();

/** What is at `p`, for New Project: nothing, a file, an empty folder or a folder with something in it. */
export function pathState(p: string): PathState {
  const s = stat(p);
  if (!s) return 'none';
  if (!s.isDirectory()) return 'file';
  try {
    return fs.readdirSync(p).length ? 'folder' : 'empty-folder';
  } catch {
    return 'folder';
  }
}
