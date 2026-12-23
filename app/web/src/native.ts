// The page talks to animelogon.exe through WebView2's message channel; pictures and the page's
// own files come from a host name only the program answers (host.cpp OnResource).
import type { FromNative } from './types';

export const ORIGIN = 'https://animelogon.invalid/';
export const MEDIA = 'https://wallpapers.animelogon.invalid/';  // the wallpaper store, for playing videos

interface WebView {
  postMessage(message: unknown): void;
  addEventListener(type: 'message', listener: (e: { data: FromNative }) => void): void;
  addEventListener(type: 'sharedbufferreceived', listener: (e: { additionalData?: { body?: number }; getBuffer(): ArrayBuffer }) => void): void;
  releaseBuffer(buffer: ArrayBuffer): void;
}
const webview: WebView | undefined = (window as unknown as { chrome?: { webview?: WebView } }).chrome?.webview;

// Gives up a response's body where only its headers, or nothing of it, are wanted. Until its body is read or
// given up, an answer from the program stays held, in the page and in WebView2's own process alike, even once
// nothing in the page refers to it: a panel's frames, sixty a second, whose bodies were never read, held some
// 50 KB each, gigabytes in an hour. Wherever a response may be left unread, it is handed here.
export function discard(response: Response | null | undefined) {
  if (response && !response.bodyUsed && response.body) void response.body.cancel().catch(() => {});
}

// This page in the Editor, the app's second window, where an author works on projects (host.h); the
// first window has the themes installed. Each has its own state; what one saves the other is told.
export const EDITOR = new URLSearchParams(globalThis.location?.search ?? '').get('window') === 'editor';

// What a message that changes the project is called, for undo and redo to say (editor/steps.ts); set by the
// Editor, empty for the rest. A message that says itself what it is called (`step`) is called that.
let stepOf: (op: string, args: Record<string, unknown>) => string = () => '';
export const nameSteps = (f: typeof stepOf) => { stepOf = f; };

export function send(op: string, args?: Record<string, unknown>) {
  let step = '';
  try { step = !EDITOR ? '' : typeof args?.step === 'string' ? args.step : stepOf(op, args ?? {}); } catch { step = ''; }
  webview?.postMessage({ op, ...args, ...(step ? { step } : {}) });
}

export function listen(handler: (m: FromNative) => void) {
  webview?.addEventListener('message', e => handler(e.data));
}

// A video wallpaper's file that the page plays, which the native side names (types.ts wallpaperVideo).
export const videoUrl = (ref: string, file: string) => `${MEDIA}${ref}/${file}`;
export const thumbUrl = (id: string, revision: number, width: number, tick: number) => `${ORIGIN}thumb/${id}.bmp?w=${width}&r=${revision}.${tick}`;
export const layerUrl = (id: string, revision: number, width: number, tick: number, height = 0) =>
  `${ORIGIN}layer/${id}.png?w=${width}${height ? '&h=' + height : ''}&r=${revision}.${tick}`;
export const wallpaperUrl = (ref: string) => `${ORIGIN}wallpaper/${ref}.bmp`;
// The component library's pictures of a component (host.cpp OnResource component/): it alone with
// its samples, cut to what it draws; the picture its author gave; and it alone where it places itself
// on a display of the stage's size, to lay over the stage before it is added. `rev` changes when it
// is installed again.
export const componentUrl = (id: string, rev: number) => `${ORIGIN}component/${id}.bmp?w=1280&r=${rev}`;
export const componentPreviewUrl = (id: string, rev: number) => `${ORIGIN}component/${id}/preview.bmp?r=${rev}`;
export const componentLayerUrl = (id: string, width: number, height: number, tick: number) =>
  `${ORIGIN}component/${id}/layer.png?w=${width}&h=${height}&r=${tick}`;
// A font file the library keeps, by its id.
export const fontUrl = (id: string) => `${ORIGIN}font/${id}`;
// A picture the library keeps for a component's <picture> setting, by its id, small (host.cpp photo/).
export const pictureUrl = (id: string) => `${ORIGIN}photo/${id}.png`;
// The preview picture a theme is to be published to the Workshop with; `rev` changes as it is drawn again.
export const coverUrl = (pictures: boolean, rev: number) => `${ORIGIN}publish/cover-${pictures ? 1 : 0}.jpg?r=${rev}`;
// The author's own picture for it instead.
export const ownPreviewUrl = (rev: number) => `${ORIGIN}publish/own?r=${rev}`;
// One of a theme's greeting sounds, to listen to on its page.
export const greetingUrl = (theme: string, ref: string) => `${ORIGIN}greeting/${theme}/${ref}.wav`;
// A theme's background music as it plays now, to listen to; `what` changes with it, so that the page
// loads it afresh.
export const musicUrl = (theme: string, what: string) => `${ORIGIN}music/${theme}.wav?m=${encodeURIComponent(what)}`;
export const lockUrl = (id: string, which: 'still' | 'full', query: string) => `${ORIGIN}lock/${id}/${which}.bmp?${query}`;

// A large picture comes through memory shared with the page when the request asks for it (host.cpp ShareBody):
// passed on as a response's body, it held the program's window for as long as that took. The response names
// the memory's token and the body's size and type (X-Shared-Body, X-Shared-Type); the memory is handed over
// with the token, before or after the response comes. Memory nobody takes is let go of after a while.
const bodies = new Map<number, { buffer: ArrayBuffer; timer: ReturnType<typeof setTimeout> }>();
const bodiesAwaited = new Map<number, (buffer: ArrayBuffer) => void>();
webview?.addEventListener('sharedbufferreceived', e => {
  const token = Number(e.additionalData?.body);
  if (!token) return;
  const buffer = e.getBuffer();
  const ok = bodiesAwaited.get(token);
  if (ok) {
    bodiesAwaited.delete(token);
    return ok(buffer);
  }
  const timer = setTimeout(() => {
    bodies.delete(token);
    webview?.releaseBuffer(buffer);
  }, 10000);
  bodies.set(token, { buffer, timer });
});
// The memory of `token`, once it has come; null if it does not come.
function sharedBody(token: number): Promise<ArrayBuffer | null> {
  const known = bodies.get(token);
  if (known) {
    bodies.delete(token);
    clearTimeout(known.timer);
    return Promise.resolve(known.buffer);
  }
  return new Promise(ok => {
    const timer = setTimeout(() => {
      bodiesAwaited.delete(token);
      ok(null);
    }, 3000);
    bodiesAwaited.set(token, buffer => {
      clearTimeout(timer);
      ok(buffer);
    });
  });
}

// Asks for a picture whose body may come either way, and takes that body from the answer; null if it is not there.
export const askBody = (url: string) => fetch(url, { cache: 'no-store', headers: webview ? { 'X-Share-Body': '1' } : undefined });
export async function bodyOf(response: Response): Promise<Blob | null> {
  if (!response.ok) {
    discard(response);
    return null;
  }
  const said = response.headers.get('X-Shared-Body')?.split(' ').map(Number);
  if (!said) return await response.blob();
  // Its body only names the memory.
  discard(response);
  const buffer = await sharedBody(said[0]);
  if (!buffer) return null;
  // A copy of its own, so that the memory goes at once.
  const blob = new Blob([new Uint8Array(buffer, 0, Math.min(said[1], buffer.byteLength))], { type: response.headers.get('X-Shared-Type') ?? '' });
  webview?.releaseBuffer(buffer);
  return blob;
}
export async function fetchBody(url: string): Promise<Blob | null> {
  try {
    return await bodyOf(await askBody(url));
  } catch {
    return null;
  }
}

// Every response says no-store, so a picture shown twice would be drawn twice. Pictures that are
// swapped in only once decoded are fetched once and kept as object URLs.
export async function fetchPicture(url: string): Promise<string | null> {
  try {
    const blob = await fetchBody(url);
    if (!blob) return null;
    const objectUrl = URL.createObjectURL(blob);
    const image = new Image();
    image.src = objectUrl;
    try {
      await image.decode();
    } catch {
      URL.revokeObjectURL(objectUrl);
      return null;
    }
    return objectUrl;
  } catch {
    return null;
  }
}
