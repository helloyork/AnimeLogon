// Every key of the Editor, in one table: what it does, the keys themselves, and the group it is listed under. The help
// (dialogs/Shortcuts.tsx), the tips of the buttons and the menus all say a key from here, and the keys that are one
// command wherever they are pressed (commands.ts) are told from here too, so that none is written twice.
import { t as tr, type Key } from '../i18n';

export type Group = 'general' | 'panels' | 'tools' | 'brush' | 'time' | 'keys' | 'stage' | 'layers';
// `keys`: each a way to press it, or the two ways it goes. `drag` and `wheel` are the pointer's, with a key held.
interface Entry { group: Group; keys: string[]; says: Key }

const TABLE = {
  'undo': { group: 'general', keys: ['Ctrl+Z'], says: 'edit.undo' },
  'redo': { group: 'general', keys: ['Ctrl+Y', 'Ctrl+Shift+Z'], says: 'edit.redo' },
  'preview': { group: 'general', keys: ['F5'], says: 'theme.lock_preview' },
  'escape': { group: 'general', keys: ['Esc'], says: 'shortcuts.escape' },
  'back': { group: 'general', keys: ['Alt+←'], says: 'shortcuts.back' },
  'help': { group: 'general', keys: ['F1'], says: 'shortcuts.title' },

  'panel.left': { group: 'panels', keys: ['Ctrl+B'], says: 'shortcuts.panel.left' },
  'panel.bottom': { group: 'panels', keys: ['Ctrl+J'], says: 'shortcuts.panel.bottom' },
  'panel.right': { group: 'panels', keys: ['Ctrl+Alt+B'], says: 'shortcuts.panel.right' },

  'tool.select': { group: 'tools', keys: ['V'], says: 'tools.select' },
  'tool.cut': { group: 'tools', keys: ['W'], says: 'tools.cut' },
  'tool.bones': { group: 'tools', keys: ['B'], says: 'tools.bones' },
  'tool.mask': { group: 'tools', keys: ['M'], says: 'scene.area' },
  'bones.mode': { group: 'tools', keys: ['1–6'], says: 'shortcuts.bones.mode' },

  'brush.smaller': { group: 'brush', keys: ['['], says: 'shortcuts.brush.smaller' },
  'brush.larger': { group: 'brush', keys: [']'], says: 'shortcuts.brush.larger' },
  'brush.swap': { group: 'brush', keys: ['X'], says: 'shortcuts.brush.swap' },

  'play': { group: 'time', keys: ['Space'], says: 'shortcuts.play' },
  'time.start': { group: 'time', keys: ['Home'], says: 'canvas.time.start' },
  'time.end': { group: 'time', keys: ['End'], says: 'shortcuts.time.end' },
  'time.back': { group: 'time', keys: [','], says: 'canvas.time.back' },
  'time.on': { group: 'time', keys: ['.'], says: 'canvas.time.forward' },
  'time.second': { group: 'time', keys: ['Shift+,', 'Shift+.'], says: 'shortcuts.time.second' },
  'key.before': { group: 'time', keys: ['Alt+,'], says: 'shortcuts.before' },
  'key.after': { group: 'time', keys: ['Alt+.'], says: 'shortcuts.after' },

  'key.add': { group: 'keys', keys: ['K'], says: 'shortcuts.add' },
  'key.move': { group: 'keys', keys: ['←', '→'], says: 'shortcuts.move' },
  'key.move.far': { group: 'keys', keys: ['Shift+←', 'Shift+→'], says: 'shortcuts.move_far' },
  'key.copy': { group: 'keys', keys: ['Ctrl+C', 'Ctrl+V'], says: 'shortcuts.copy' },
  'key.all': { group: 'keys', keys: ['Ctrl+A'], says: 'shortcuts.all' },
  'key.remove': { group: 'keys', keys: ['Delete'], says: 'shortcuts.remove' },
  'timeline.view': { group: 'keys', keys: ['Ctrl+Tab'], says: 'shortcuts.view' },
  'curves.fit': { group: 'keys', keys: ['F', 'A'], says: 'shortcuts.fit' },

  'stage.zoom': { group: 'stage', keys: ['Ctrl+wheel', 'Ctrl++', 'Ctrl+−'], says: 'shortcuts.stage.zoom' },
  'stage.fit': { group: 'stage', keys: ['Ctrl+0'], says: 'shortcuts.stage.fit' },
  'stage.pan': { group: 'stage', keys: ['Space+drag'], says: 'shortcuts.stage.pan' },

  'layer.move': { group: 'layers', keys: ['Arrows'], says: 'shortcuts.layer.move' },
  'layer.move.far': { group: 'layers', keys: ['Shift+Arrows'], says: 'shortcuts.layer.move_far' },
  'layer.all': { group: 'layers', keys: ['Ctrl+A'], says: 'shortcuts.layer.all' },
  'layer.copy': { group: 'layers', keys: ['Ctrl+C', 'Ctrl+V'], says: 'shortcuts.layer.copy' },
  'layer.duplicate': { group: 'layers', keys: ['Ctrl+D'], says: 'layers.duplicate' },
  'layer.group': { group: 'layers', keys: ['Ctrl+G'], says: 'layers.group' },
  'layer.ungroup': { group: 'layers', keys: ['Ctrl+Shift+G'], says: 'layers.ungroup' },
  'layer.forward': { group: 'layers', keys: ['Ctrl+]'], says: 'inspector.order.forward' },
  'layer.backward': { group: 'layers', keys: ['Ctrl+['], says: 'inspector.order.backward' },
  'layer.front': { group: 'layers', keys: ['Ctrl+Shift+]'], says: 'inspector.order.front' },
  'layer.back': { group: 'layers', keys: ['Ctrl+Shift+['], says: 'inspector.order.back' },
  'layer.hide': { group: 'layers', keys: ['H'], says: 'shortcuts.layer.hide' },
  'layer.rename': { group: 'layers', keys: ['F2'], says: 'layers.rename' },
  'layer.remove': { group: 'layers', keys: ['Delete'], says: 'layers.delete' },
} as const satisfies Record<string, Entry>;
export type Shortcut = keyof typeof TABLE;
export const SHORTCUTS: Record<Shortcut, Entry> = TABLE;

// The groups as the help lists them, in three columns.
export const GROUPS: [Group, Key][][] = [
  [['general', 'shortcuts.group.general'], ['panels', 'shortcuts.group.panels'], ['tools', 'shortcuts.group.tools'], ['brush', 'bones.brush']],
  [['time', 'shortcuts.group.time'], ['keys', 'shortcuts.group.keys']],
  [['layers', 'layers.title'], ['stage', 'shortcuts.group.stage']],
];
export const listed = (group: Group) => (Object.keys(SHORTCUTS) as Shortcut[]).filter(k => SHORTCUTS[k].group === group);

// The parts of a press, as they are printed on the keys; those that are words in the person's language.
const WORDS: Record<string, Key> = { Space: 'shortcuts.space', wheel: 'shortcuts.wheel', drag: 'shortcuts.drag', Arrows: 'shortcuts.arrows' };
export const partsOf = (keys: string) => (keys.endsWith('++') ? [...keys.slice(0, -2).split('+'), '+'] : keys.split('+'));
export const keysText = (keys: string) => partsOf(keys).map(p => (WORDS[p] ? tr(WORDS[p]) : p)).join('+');
export const keyOf = (id: Shortcut) => keysText(SHORTCUTS[id].keys[0]);
// What a button does with its key after it.
export const withKey = (text: string, id: Shortcut) => `${text} (${keyOf(id)})`;

export interface Press { key: string; code: string; ctrlKey: boolean; metaKey: boolean; altKey: boolean; shiftKey: boolean }
const CODES: Record<string, string> = { ',': 'Comma', '.': 'Period', '[': 'BracketLeft', ']': 'BracketRight' };
// Whether this is that press, with those modifiers and no others. A letter is the one the keyboard's layout has there;
// where that has none of the alphabet (and for marks, which Shift and Alt turn into others), the key in its place.
export function pressed(e: Press, keys: string): boolean {
  const parts = partsOf(keys), key = parts.pop()!, has = (m: string) => parts.includes(m);
  if ((e.ctrlKey || e.metaKey) !== has('Ctrl') || e.altKey !== has('Alt') || e.shiftKey !== has('Shift')) return false;
  if (/^[A-Z]$/.test(key)) return /^[a-z]$/i.test(e.key) ? e.key.toUpperCase() === key : e.code === 'Key' + key;
  if (/^\d$/.test(key)) return e.key === key || e.code === 'Digit' + key;
  return key === 'Space' ? e.code === 'Space' || e.key === ' ' : CODES[key] ? e.code === CODES[key] : e.key === key;
}
export const isPress = (e: Press, id: Shortcut) => SHORTCUTS[id].keys.some(k => pressed(e, k));
