// The mesh of the layer the bone tool works on, over the stage: its triangles' edges as thin lines, and the vertices near
// the pointer as dots, so that how close together they lie where a face is to move is seen before it is bent. The mesh
// is the rig's (app/src/rigpaint.cpp WriteWeights), read again whenever the rig is another file. While a shape is
// edited it is drawn where that shape takes it at its whole weight, as the stage shows it then.
import { useEffect, useLayoutEffect, useRef, useSyncExternalStore } from 'react';
import type { SceneLayer } from '../types';
import { useBoneTool, type BoneTool } from './bonetool';
import { areaTool } from './areatool';
import { penAt, penRadius } from './brush';
import { rigFileOf } from './weightbrush';
import { askWeights } from './scene';
import { boxOf, onPlaces, tell, type Size } from './scenepointer';
import type { Quad } from './scenesnap';

/* --- the mesh --- */
// Places as parts of the layer's box, the triangles' corners, and each edge once; the box in the units the shapes' moves
// are in, and what each shape moves: the vertex, then how far across and down, one after the other.
export interface MeshShape {
  layer: string; rig: string; points: Float32Array; triangles: number[]; edges: Uint32Array;
  width: number; height: number; shapes: Record<string, number[]>;
}
let shown: MeshShape | null = null, wanted = '';
const listeners = new Set<() => void>();
const changed = () => listeners.forEach(f => f());
export const meshShown = () => shown;
export const useMeshShown = () => useSyncExternalStore(f => { listeners.add(f); return () => { listeners.delete(f); }; }, meshShown);

// What a shape moves while a stroke of it is drawn, before the rig has it (shapepointer.ts): it is shown over what the
// mesh came with until the mesh is read again.
let sculpted: { layer: string; shape: string; moves: number[] } | null = null;
export function showSculpted(layer: string, shape: string, moves: number[] | null) {
  sculpted = moves ? { layer, shape, moves } : null;
  tell();
}
// Where the vertices are with a shape at its whole weight, as parts of the box: at rest without one.
export function placesOf(mesh: MeshShape, shape: string | null): Float32Array {
  const moves = !shape ? null : sculpted?.layer === mesh.layer && sculpted.shape === shape ? sculpted.moves : mesh.shapes[shape];
  if (!moves?.length) return mesh.points;
  const out = Float32Array.from(mesh.points);
  for (let i = 0; i + 2 < moves.length; i += 3) {
    out[moves[i] * 2] += moves[i + 1] / mesh.width;
    out[moves[i] * 2 + 1] += moves[i + 2] / mesh.height;
  }
  return out;
}
// The shape that is edited, which the mesh is shown as: none while the tool only views.
export const shapeShown = (t: BoneTool) => (t.mode === 'shapes' && t.shaping !== 'view' && t.shaping !== 'eyes' ? t.shape : null);

function edgesOf(triangles: number[]): Uint32Array {
  const seen = new Set<number>(), out: number[] = [];
  for (let t = 0; t + 2 < triangles.length; t += 3)
    for (let k = 0; k < 3; k++) {
      const a = triangles[t + k], b = triangles[t + ((k + 1) % 3)], key = Math.min(a, b) * 65536 + Math.max(a, b);
      if (seen.has(key)) continue;
      seen.add(key);
      out.push(a, b);
    }
  return Uint32Array.from(out);
}
export async function showMesh(layer: string, rig: string) {
  const key = wanted = `${layer}|${rig}`;
  if (!layer || !rig) {
    shown = null;
    return changed();
  }
  if (shown?.layer === layer && shown.rig === rig) return;
  const a = await askWeights(layer, '', true);
  if (wanted !== key || !a.mesh) return;
  const { width, height, points, triangles } = a.mesh;
  shown = { layer, rig, points: Float32Array.from(points, (v, i) => v / (i % 2 ? height : width)), triangles, edges: edgesOf(triangles), width, height, shapes: a.mesh.shapes ?? {} };
  if (sculpted?.layer === layer) sculpted = null;
  changed();
}

/* --- over the stage --- */
// How far from the pointer the vertices are shown, in pixels of the stage, where no brush says; how large they are; and how
// long an edge is drawn as clearly as any, in as many steps of faintness.
const NEAR = 44, DOT = 1.75, CLEAR = 12, SHADES = 4;
export function MeshMarks({ layer, size }: { layer: SceneLayer; size: Size }) {
  const tool = useBoneTool(), rig = rigFileOf(layer), mesh = useMeshShown();
  const canvas = useRef<HTMLCanvasElement>(null);
  const scale = Math.min(2, window.devicePixelRatio || 1);
  useEffect(() => { void showMesh(layer.id, rig); }, [layer.id, rig]);
  useEffect(() => () => { void showMesh('', ''); }, []);
  const draw = () => {
    const c = canvas.current, g = c?.getContext('2d');
    if (!c || !g) return;
    g.setTransform(1, 0, 0, 1, 0, 0);
    g.clearRect(0, 0, c.width, c.height);
    const q: Quad | null = boxOf(layer.id, size, true);
    if (!q || !mesh || mesh.layer !== layer.id) return;
    g.setTransform(scale, 0, 0, scale, 0, 0);
    const ox = q[0].x, oy = q[0].y, ax = q[1].x - ox, ay = q[1].y - oy, dx = q[3].x - ox, dy = q[3].y - oy, p = placesOf(mesh, shapeShown(tool));
    const x = (v: number) => ox + ax * p[v * 2] + dx * p[v * 2 + 1], y = (v: number) => oy + ay * p[v * 2] + dy * p[v * 2 + 1];
    // An edge only a few pixels long is drawn fainter: where the mesh is fine its lines would hide the picture and the
    // area painted under them.
    const paths = Array.from({ length: SHADES }, () => new Path2D());
    for (let e = 0; e < mesh.edges.length; e += 2) {
      const x0 = x(mesh.edges[e]), y0 = y(mesh.edges[e]), x1 = x(mesh.edges[e + 1]), y1 = y(mesh.edges[e + 1]);
      const path = paths[Math.min(SHADES - 1, Math.floor(Math.hypot(x1 - x0, y1 - y0) / CLEAR * SHADES))];
      path.moveTo(x0, y0);
      path.lineTo(x1, y1);
    }
    paths.forEach((path, i) => {
      const f = (i + 1) / SHADES;
      g.strokeStyle = `rgba(0, 0, 0, ${(0.4 * f).toFixed(3)})`;
      g.lineWidth = 1.75;
      g.stroke(path);
      g.strokeStyle = `rgba(255, 255, 255, ${(0.7 * f).toFixed(3)})`;
      g.lineWidth = 0.75;
      g.stroke(path);
    });
    // The vertices under the brush, or near the pointer.
    const pen = penAt();
    if (!pen) return;
    const brush = tool.mode === 'mesh' ? areaTool().size : tool.mode === 'shapes' ? tool.sculpt.size : 0;
    const near = brush ? Math.max(NEAR / 2, penRadius(layer.id, size, brush)) : NEAR, near2 = near * near;
    g.beginPath();
    for (let v = 0; v < p.length / 2; v++) {
      const vx = x(v), vy = y(v);
      if ((vx - pen.x) ** 2 + (vy - pen.y) ** 2 > near2) continue;
      g.moveTo(vx + DOT, vy);
      g.arc(vx, vy, DOT, 0, Math.PI * 2);
    }
    g.fillStyle = '#fff';
    g.strokeStyle = 'rgba(0, 0, 0, .7)';
    g.lineWidth = 0.75;
    g.fill();
    g.stroke();
  };
  const latest = useRef(draw);
  latest.current = draw;
  useLayoutEffect(draw);
  useEffect(() => onPlaces(() => latest.current()), []);
  return <canvas ref={canvas} className="mesh" width={Math.round(size.width * scale)} height={Math.round(size.height * scale)} aria-hidden="true" />;
}
