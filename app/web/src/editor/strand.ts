// How a strand moves by a preset of a sway or of physics (presetapply.ts), for its tile in the effect browser: the frames
// of a line that hangs, over and over. Of a picture only its own bones could be shown, and the tile is of any.
import type { PresetBody } from '../types';

// A tile's size in the units of its paths, the strand's length, and how many pieces it is drawn in.
export const STRAND = { width: 112, height: 70 } as const;
const LENGTH = 52, PIECES = 10, TOP = 9, FRAMES = 48;

const TURN = 2 * Math.PI, degrees = Math.PI / 180;
function line(x: number, direction: (s: number) => number): string {
  let px = x, py = TOP;
  const points = [`M${px.toFixed(2)} ${py.toFixed(2)}`];
  for (let i = 0; i < PIECES; i++) {
    const a = direction((i + 0.5) / PIECES);
    px += Math.sin(a) * LENGTH / PIECES;
    py += Math.cos(a) * LENGTH / PIECES;
    points.push(`L${px.toFixed(2)} ${py.toFixed(2)}`);
  }
  return points.join('');
}

// A value of the preset, or where keys set it, the farthest of theirs.
function valueOf(p: PresetBody, name: string, otherwise: number): number {
  const keys = p.motions.find(m => m.kind === 'keys' && m.property === name && m.add !== 'true')?.keys?.map(k => parseFloat(k.value)) ?? [];
  const n = keys.length ? keys.reduce((a, b) => (Math.abs(b) > Math.abs(a) ? b : a)) : parseFloat(p.values[name] ?? '');
  return Number.isFinite(n) ? n : otherwise;
}

// As rig_pose.cpp AddSway turns the bones: further down, later and farther.
function swaying(p: PresetBody): { paths: string[]; seconds: number } {
  const strength = valueOf(p, 'strength', 8), period = Math.max(0.2, valueOf(p, 'period', 6)), swings = Math.max(1, Math.round(valueOf(p, 'swings', 1)));
  const lag = valueOf(p, 'lag', 0.35), lean = valueOf(p, 'lean', 0), uneven = Math.min(1, Math.max(0, valueOf(p, 'irregularity', 0.3)));
  const waves = swings === 1 ? [[1, 1, 0], [2, uneven * 0.5, 0.2], [3, uneven * 0.3, 0.6], [5, uneven * 0.1, 0.4]]
    : [[swings, 1, 0], [swings - 1, uneven * 0.5, 0.2], [swings + 1, uneven * 0.4, 0.6], [swings * 2 + 1, uneven * 0.2, 0.4]];
  const most = waves.reduce((sum, w) => sum + w[1], 0);
  const paths = Array.from({ length: FRAMES }, (_, f) => line(STRAND.width / 2, s => {
    const sum = waves.reduce((all, [times, size, offset]) => all + size * (times > swings ? s : 1) * Math.sin(TURN * (times * f / FRAMES - (times / swings) * lag * s + offset)), 0);
    return (strength * s * Math.sqrt(s) * sum / most + lean * s) * degrees;
  }));
  return { paths, seconds: period };
}

// What carries it goes from side to side and rests between, and it follows: a chain of weights, each held in line with the
// one above (stiffness) and pulled down (gravity), slowed by the air, left behind by what carries it (inertia), and blown
// about (wind). One of these the preset does not say is as most hair has it.
const CARRIED = 4, STEPS = 240;
function hanging(p: PresetBody): { paths: string[]; seconds: number } {
  const stiff = valueOf(p, 'stiffness', 0.35) * 90, pull = valueOf(p, 'gravity', 0.5) * 60, slow = 3 + valueOf(p, 'air', 0.4) * 12, behind = valueOf(p, 'inertia', 1), wind = valueOf(p, 'wind', 0) * 25;
  const links = 5;
  const carried = (t: number) => {
    const part = ((t / CARRIED) % 1) * 4, ease = (u: number) => u * u * (3 - 2 * u);
    return (part < 0.5 ? ease(part * 2) : part < 2 ? 1 : part < 2.5 ? 1 - ease((part - 2) * 2) : 0) * 14 - 7;
  };
  const angle: number[] = new Array(links).fill(0), speed: number[] = new Array(links).fill(0), paths: string[] = [], dt = CARRIED / (FRAMES * (STEPS / FRAMES));
  // Round until it repeats, then once for the frames.
  for (let i = 0; i < STEPS * 4; i++) {
    const t = i * dt, push = (carried(t + dt) - 2 * carried(t) + carried(t - dt)) / (dt * dt);
    if (i >= STEPS * 3 && !(i % (STEPS / FRAMES))) {
      const now = [...angle];
      paths.push(line(STRAND.width / 2 + carried(t), s => {
        const at = Math.max(0, s * links - 0.5), k = Math.min(links - 1, Math.floor(at)), next = Math.min(links - 1, k + 1);
        return now[k] + (now[next] - now[k]) * (at - k);
      }));
    }
    for (let k = 0; k < links; k++) {
      const above = k ? angle[k - 1] : 0;
      speed[k] += (-stiff * (angle[k] - above) - pull * Math.sin(angle[k]) - slow * speed[k] - (behind * push * Math.cos(angle[k])) / 14 + wind * Math.sin(TURN * t / CARRIED - k * 0.6)) * dt;
      angle[k] = Math.min(2.6, Math.max(-2.6, angle[k] + speed[k] * dt));
    }
  }
  return { paths, seconds: CARRIED };
}

// The frames, and over how many seconds they go round once.
export const strandOf = (p: PresetBody) => (p.kind === 'physics' ? hanging(p) : swaying(p));
