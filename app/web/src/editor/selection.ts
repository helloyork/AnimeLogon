// What a selection in the Editor is of, among the layers of the project's picture. Selecting the background's row
// in the list selects nothing else (LayerList.tsx): no id, or the plug-in wallpaper's, stands for it, while its
// effects are selected by its own id. Every place that asks which layer is meant asks here, so that none of them
// takes the background's row for nothing at all. Pure: scene.ts hands it the store's selection and scene.
import type { ProjectScene, SceneLayer } from '../types';

// The camera, which is no layer, is selected as this.
export const CAMERA = '#camera';

// The background: the lowest layer of all while it fills the picture.
export const groundIn = (s: ProjectScene | null) => (s?.layers[0]?.attributes.full === 'true' && !s.layers[0].attributes.attach ? s.layers[0] : undefined);

function layerIn(layers: SceneLayer[], id: string): SceneLayer | undefined {
  for (const l of layers) {
    if (l.id === id) return l;
    const inner = l.layers && layerIn(l.layers, id);
    if (inner) return inner;
  }
  return undefined;
}

// The layer selected, or the one whose effect or bones are; the background while its row is. None for a component,
// the camera or the theme's settings.
export function layerOfSelection(inst: string | null, s: ProjectScene | null): SceneLayer | undefined {
  if (!s) return undefined;
  return !inst || inst === 'wallpaper' ? groundIn(s) : layerIn(s.layers, inst);
}

// The layer an effect goes on: the one the selection is of, unless it is particles, which few effects do anything
// to; else the lowest.
export function effectTarget(inst: string | null, s: ProjectScene): SceneLayer {
  const at = layerOfSelection(inst, s);
  return at && at.kind !== 'particles' ? at : s.layers[0];
}

// Whose tracks the timeline shows for a selection: the camera's, the layers selected (`chosen`), or the layer the
// selection is of.
export function holdersOf(inst: string | null, chosen: string[], s: ProjectScene | null): string[] {
  if (inst === CAMERA) return [CAMERA];
  if (chosen.length) return chosen;
  const layer = layerOfSelection(inst, s);
  return layer ? [layer.id] : [];
}
