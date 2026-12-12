// Turning and moving a bone by where the pointer goes. A bone is turned about its head and moved in the frame of what
// it hangs from (common/include/animelogon/rig.h BonePose), which may itself be turned, stretched or mirrored in the
// frame shown: the pointer's way is taken back through that. Places are in the layer's box, 0 to 1 across and down;
// `box` is its shape, in which angles are true. Pure.
export type Matrix = [number, number, number, number];  // row by row: what it takes a step at rest to
export interface Lie { m: Matrix; head: [number, number] }
const STILL: Matrix = [1, 0, 0, 1];

// How the bones of a chain lie in a frame, from the six numbers of each that come with it (types.ts LayerPlace).
export const liesOf = (frames: number[] | undefined): Lie[] =>
  Array.from({ length: Math.floor((frames?.length ?? 0) / 6) }, (_, i) => {
    const f = frames!.slice(i * 6, i * 6 + 6);
    return { m: f.slice(0, 4) as Matrix, head: f.slice(4) as [number, number] };
  });
// A step in the frame shown as one in the frame of `m`; as it is where that is flat.
export function back(m: Matrix, [x, y]: [number, number]): [number, number] {
  const det = m[0] * m[3] - m[1] * m[2];
  return Math.abs(det) < 1e-6 ? [x, y] : [(m[3] * x - m[1] * y) / det, (m[0] * y - m[2] * x) / det];
}
export interface Box { width: number; height: number }

// The pointer taken round a bone's head: each place it comes to gives the degrees clockwise it has gone round since it
// began, counted on past a half turn. `parent` is how what the bone hangs from lies, null for nothing.
export function turning(head: number[], parent: Matrix | null, box: Box, from: number[]) {
  const angle = (at: number[]) => {
    const [x, y] = back(parent ?? STILL, [(at[0] - head[0]) * box.width, (at[1] - head[1]) * box.height]);
    return Math.abs(x) + Math.abs(y) < 1e-6 ? null : Math.atan2(y, x);
  };
  let last = angle(from), sum = 0;
  return (to: number[]) => {
    const now = angle(to);
    if (now !== null && last !== null) {
      const by = now - last;
      sum += by - Math.round(by / (2 * Math.PI)) * 2 * Math.PI;
    }
    last = now ?? last;
    return (sum * 180) / Math.PI;
  };
}
// How far a bone is moved, in widths and heights of the box, for the pointer to take it from one place to another.
export function moving(parent: Matrix | null, box: Box, from: number[], to: number[]): [number, number] {
  const [x, y] = back(parent ?? STILL, [(to[0] - from[0]) * box.width, (to[1] - from[1]) * box.height]);
  return [x / box.width, y / box.height];
}
