// Which tools hold the stage's clock while they are in use (stageclock.ts holdStageFor): those that paint on the
// picture or move its points, where a picture moving under the pointer would put the stroke or the point somewhere
// else than where it was aimed. The brush of a mask or of where particles are born, cutting out, the mesh's masks,
// weights, and a shape's deform brush and vertices. Bones are drawn and moved with the layer at rest, and a shape
// only looked at shows the scene as it plays: those leave the clock alone. So does the pose mode, which is for seeing
// the picture move, but while a bone is held: what is set then belongs to one moment.
//
// The one place this is decided: each tool only says it is in use, and the clock is held from here.
import type { Key } from '../i18n';
import { areaRef, areaTool, onArea } from './areatool';
import { boneTool, onBones } from './bonetool';
import { onPosing, poseHeld } from './posing';
import { EMIT } from './scene';
import { holdStageFor } from './stageclock';

// The tool in use that holds the clock, by the key of its name among the page's strings; '' for none.
export function holdingTool(): Key | '' {
  const area = areaTool(), bones = boneTool();
  if (area.on === 'cut') return 'tools.cut';
  if (area.on === 'brush') return areaRef('brush')?.on.endsWith(EMIT) ? 'scene.born' : 'scene.area';
  if (!bones.on) return '';
  if (poseHeld()) return 'bones.pose';
  if (bones.mode === 'mesh') return 'bones.mesh';
  if (bones.mode === 'weights') return 'bones.weights';
  if (bones.mode === 'shapes' && bones.shaping !== 'view') return 'bones.shapes';
  return '';
}

// A tool can pass through none on its way to another, as the bone tool does when a mode is chosen that changes the
// selection: the clock is let go only once that has settled, so that it does not play on for an instant between them.
let settling = false;
function follow() {
  const tool = holdingTool();
  if (tool) holdStageFor(tool);
  else if (!settling) {
    settling = true;
    queueMicrotask(() => {
      settling = false;
      holdStageFor(holdingTool());
    });
  }
}
onArea(follow);
onBones(follow);
onPosing(follow);
