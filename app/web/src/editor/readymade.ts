// The ready-made groups of a format 2 component (Group.preset) on its page: the units their settings are
// shown in, and which of them mean something as the others are now.
import type { Group, Setting } from '../types';

const nameOf = (g: Group, st: Setting) => st.id.slice(g.id.length + 1);

// Whether a ready-made group's settings are rows of the Appearance card, after the component's own, instead of a
// card or a page: how it blends, and the format and language of its dates.
export const inLook = (g: Group) => g.preset === 'blend' || g.preset === 'datetime';

// A ready-made group's setting in the units the same value has on a format 1 panel: a shadow's and a
// backdrop's lengths in em, an animation's times in seconds.
export function presetViewKey(g: Group, st: Setting) {
  const name = nameOf(g, st);
  if (g.preset === 'shadow') return 'p1.s1.' + name;
  if (g.preset === 'backdrop') return 'p1.b.' + name.replace('_', '-');
  if (g.preset === 'animation') return 'p1.enter-' + name;
  return undefined;
}

// Whether one of the component's reflections stays upright on the screen as the component turns, leaning the
// other way, instead of turning with it: a picture of the component turned is then not how it looks turned.
export const mirrorsUpright = (groups: Group[] = [], list: Setting[] = []) => groups.some(g => {
  const value = (name: string) => list.find(st => st.id === g.id + '.' + name)?.value;
  return g.preset === 'reflection' && value('edge') !== 'none' && !['true', 'on'].includes(value('turn') ?? '');
});

// What a plate has; a glow has none of it.
const PLATE = ['fill', 'radius', 'padding_x', 'padding_y', 'blur', 'saturation', 'outline', 'outline_color', 'outline_width', 'outline_glow', 'drop'];

// A backdrop's setting `name` as its others are. Of the settings materials share, those its own does not use
// are hidden. One a component adds to the list is drawn as a plate of one color, as AnimeLogon draws what it
// does not know; a choice left off the page has no value here, and hides nothing.
function backdropHides(g: Group, name: string, value: (name: string) => string | undefined) {
  if (value('shape') === 'glow') return PLATE.includes(name);
  const all = g.materials ?? {}, made = value('fill');
  const used = made === undefined ? undefined : all[made] ?? all.color;
  if (used && !used.includes(name) && Object.values(all).some(uses => uses.includes(name))) return true;
  if (name === 'saturation') return !Number(value('blur') ?? 1);
  return ['outline_color', 'outline_width', 'outline_glow'].includes(name) && !Number(value('outline') ?? 1);
}

// The settings of the group `g` in `list` that mean something now: a reflection's values once it has an edge
// (its perspective once it is folded, and neither that, its angle nor its skew once its far corners lay it,
// `laid`), a glow's once it has a strength, a plate's while the backdrop is one, with those its material uses, an
// animation's length while it has an effect (and its delay only once changed), an outline's or a glow's color
// and the rest once there is one.
export function shownIn(g: Group, list: Setting[], laid = false) {
  const value = (name: string) => list.find(st => st.id === g.id + '.' + name)?.value;
  return list.filter(st => {
    const name = nameOf(g, st);
    if (laid && ['angle', 'perspective', 'skew'].includes(name)) return false;
    if (g.preset === 'reflection') return name === 'edge' || (value('edge') !== 'none' && (name !== 'perspective' || !!Number(value('angle') ?? 1)));
    if (g.preset === 'glow') return name === 'strength' || !!Number(value('strength') ?? 1);
    if (g.preset === 'backdrop') return !backdropHides(g, name, value);
    // Its delay is the component's: the person's own wait is a panel's (p<n>.delay), offered in its
    // place, unless the delay was changed here before, when it stays to be seen and put back.
    if (g.preset === 'animation') return name === 'delay' ? st.modified : name !== 'duration' || value('effect') !== 'none';
    if (g.preset === 'texteffects') {
      const of = name.startsWith('outline_') ? 'outline' : name.startsWith('glow_') ? 'glow' : '';
      return !of || !!Number(value(of));
    }
    return true;
  });
}
