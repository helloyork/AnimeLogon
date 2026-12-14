// Who a key is for on the Editor's page (src/editor/keyplace.ts, keys.ts, timelinekeys.ts): the part pressed last, also
// where that left the focus nowhere. Delete after the timeline deletes the keys selected and never the layer; after the
// panel, the bars and the list of exposed properties, nothing; Escape closes the clip open on the timeline. And what is typed
// into, which keeps its keys: no slider and no switch. Then the commands that are the page's wherever the last click was
// (commands.ts, shortcuts.ts), and the space bar (spacebar.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';

// The page without a browser: elements that know what they are in, and the native side, which hears the edits.
class El {
  constructor(what, parent = null, tag = 'DIV') { Object.assign(this, { what: what.split(' '), parent, tagName: tag, isConnected: true, isContentEditable: false, type: '' }); }
  matches(one) { return one.split('.').filter(Boolean).every(w => this.what.includes(w) || this.tagName.toLowerCase() === w); }
  closest(selector) {
    const any = selector.split(',').map(x => x.trim().split(' ').at(-1)).filter(x => !x.startsWith('['));
    const own = selector.includes('[data-own-keys]');
    for (let el = this; el; el = el.parent) if (any.some(x => el.matches(x)) || (own && el.what.includes('own'))) return el;
    return null;
  }
  querySelector() { return null; }
}
const listeners = new Map(), sent = [];
const every = setInterval;
globalThis.setInterval = (...a) => every(...a).unref();
const media = { matches: false, addEventListener() {}, addListener() {} };
const body = new El('', null, 'BODY');
Object.assign(globalThis, {
  window: globalThis,
  addEventListener: (type, f) => listeners.set(type, f),
  removeEventListener() {},
  matchMedia: () => media,
  location: { search: '?window=editor', href: 'https://app/' },
  document: {
    body, activeElement: body, addEventListener() {}, removeEventListener() {}, documentElement: { dataset: {}, style: {}, classList: { toggle() {} }, setAttribute() {} },
    querySelector: () => null, querySelectorAll: () => [], hidden: false, createElement: () => ({ style: {} }),
  },
  localStorage: { getItem: () => null, setItem() {}, removeItem() {} },
  requestAnimationFrame: f => setTimeout(f, 0),
  cancelAnimationFrame: clearTimeout,
  chrome: { webview: { postMessage: m => sent.push(m), addEventListener() {} } },
});
const { getState, setState } = await import('../src/store.ts');
const { pageKeys } = await import('../src/editor/keys.ts');
const { controlHas, keyboardTo, keyPlace, movePlace, typedInto, watchKeyboard } = await import('../src/editor/keyplace.ts');
const { spacebar } = await import('../src/editor/spacebar.ts');
const { partsOf, pressed, SHORTCUTS } = await import('../src/editor/shortcuts.ts');
const { setPanels } = await import('../src/editor/commands.ts');
const { pv } = await import('../src/preview.ts');
const { sheetKey, timelineKey, viewKeys } = await import('../src/editor/timelinekeys.ts');
const { keying, selectSheet, setShownTracks } = await import('../src/editor/keying.ts');
const { openClip, openedClip } = await import('../src/editor/clipview.ts');
const { playStage, seekStage, stageTime } = await import('../src/editor/stageclock.ts');
const { openExposed } = await import('../src/editor/exposed.ts');

const x = (at, more = {}) => ({ kind: 'keys', property: 'x', keys: at.map(a => ({ at: String(a), value: '1', ease: 'linear' })), ...more });
const scene = {
  name: 's', width: 1920, height: 1080, length: 12, still: 0, clips: [{ id: 'clip-1', name: '', length: '4' }], camera: { motions: [] }, assets: [], settings: [], chosen: null, clicks: null,
  layers: [{ id: 'hair', kind: 'layer', name: 'Hair', named: true, attributes: {}, mask: '', effects: [], motions: [x([0, 2, 4])] }, { id: 'sky', kind: 'layer', name: 'Sky', named: true, attributes: {}, mask: '', effects: [], motions: [x([0, 1], { clip: 'clip-1' })] }],
};
// The page's parts, and things in them.
const project = new El('project'), timeline = new El('timeline', project), panel = new El('inspector', project, 'ASIDE'), list = new El('layers', project), stage = new El('well', project);
const name = new El('time-name', new El('time-names', timeline)), play = new El('', new El('time-line own', timeline), 'BUTTON');
const label = new El('plabel', panel), row = new El('lrow', list), picture = new El('stage', stage), tool = new El('', new El('toolstrip own', project), 'BUTTON');
const exposedRow = new El('lrow', new El('layers exposed own', project)), preview = new El('props', new El('timeline exposed-preview', project));
const menu = new El('menu');

const { look, key } = pageKeys();
watchKeyboard();
viewKeys(e => sheetKey(e, { rows: [], s: scene, step: 1 / 30 }));
const hold = el => listeners.get('pointerdown')({ target: el });
const press = el => { hold(el); listeners.get('pointerup')({ target: el }); };
const focused = el => { document.activeElement = el; el.blur = () => { document.activeElement = body; }; };
const focus = el => listeners.get('focusin')({ target: el });
const hit = (k, target = body, more = {}) => {
  let took = false;
  sent.length = 0;
  key({ key: k, code: k, target, shiftKey: false, ctrlKey: false, metaKey: false, altKey: false, defaultPrevented: false, preventDefault() { took = true; }, ...more });
  return took;
};
const did = () => sent.filter(m => m.op === 'projectEdit').flatMap(m => m.edits.map(e => e.do));
const chosen = () => selectSheet(new Map([['hair|x|', { ref: { id: 'hair', property: 'x' }, at: [2] }]]));
function fresh(inst = 'hair') {
  keyboardTo('');
  selectSheet(new Map());
  setState({ view: 'theme', themePage: 'lock', dialogs: [], lock: null, project: { id: 'p', name: 'p', scene }, open: { id: 'p', instances: [], wakeSeconds: 2 }, sel: { inst, part: null }, also: [], inGroup: null });
}

test('Delete after a track\'s name deletes the keys selected, and the layer never', () => {
  fresh();
  press(name);
  assert.equal(keyPlace(), 'timeline');
  chosen();
  hit('Delete');
  assert.deepEqual(did(), ['keyRemove']);
  // Held down it does no more, and the keys are let go of once they are gone.
  assert.ok(hit('Delete', body, { repeat: true }));
  assert.deepEqual(did(), []);
  assert.equal(keying().selected.size, 1);
  selectSheet(new Map());
  for (const k of ['Delete', 'Backspace']) {
    assert.ok(hit(k));
    assert.deepEqual(did(), []);
  }
  assert.equal(getState().sel.inst, 'hair');
});

test('Delete after the list of layers or the stage deletes the layer, also with keys selected', () => {
  for (const at of [row, picture]) {
    fresh();
    press(name);
    chosen();
    press(at);
    hit('Delete');
    assert.deepEqual(did(), ['remove'], at.what.join());
  }
});

test('Delete after the panel, a bar or the exposed properties deletes nothing', () => {
  for (const at of [label, tool, exposedRow, preview]) {
    fresh();
    press(row);
    press(at);
    hit('Delete');
    assert.deepEqual(did(), [], at.what.join());
  }
  // Opened by its row in the list, they have it before anything in them is pressed.
  fresh();
  press(row);
  openExposed(true);
  hit('Delete');
  assert.deepEqual(did(), []);
  openExposed(false);
});

test('a menu leaves the keyboard where it was, and a part that is gone has it no more', () => {
  fresh();
  press(name);
  press(menu);
  assert.equal(keyPlace(), 'timeline');
  const adding = new El('inspector addpanel', project, 'ASIDE');
  press(new El('card', adding));
  hit('Delete');
  assert.deepEqual(did(), []);
  adding.isConnected = false;
  hit('Delete');
  assert.deepEqual(did(), ['remove']);
});

test('the focus taken somewhere by the keyboard takes the keys with it', () => {
  fresh();
  press(row);
  focus(name);
  assert.equal(keyPlace(), 'timeline');
  hit('Delete');
  assert.deepEqual(did(), []);
});

test('pressed in another part, what has the focus lets go of it', () => {
  fresh();
  focused(name);
  press(new El('menuitem', menu));
  press(play);
  assert.equal(document.activeElement, name);
  press(picture);
  assert.equal(document.activeElement, body);
  focused(menu);
  press(name);
  assert.equal(document.activeElement, menu);
  document.activeElement = body;
});

test('play pressed keeps Delete off the layer and leaves the arrow keys with it', () => {
  fresh();
  press(picture);
  press(play);
  assert.deepEqual([keyPlace(), movePlace()], ['timeline', 'stage']);
  hit('Delete');
  assert.deepEqual(did(), []);
  hit('ArrowLeft');
  assert.deepEqual(did().filter(x => x.startsWith('key')), []);
  // Pressed with the tracks, they are the keys'.
  press(name);
  press(play);
  chosen();
  hit('ArrowLeft');
  assert.ok(did().every(x => x === 'keysMove') && did().length === 1, did().join());
  // With none selected the layer is not moved.
  selectSheet(new Map());
  assert.ok(!hit('ArrowLeft'));
  assert.deepEqual(did(), []);
});

test('Escape closes the clip open on the timeline, whatever is selected in it', () => {
  fresh('sky');
  openClip('clip-1');
  press(name);
  selectSheet(new Map([['sky|x|', { ref: { id: 'sky', property: 'x' }, at: [1] }]]), ['sky|x|']);
  assert.ok(hit('Escape'));
  assert.equal(openedClip(), '');
  assert.equal(getState().sel.inst, 'sky');
  // Without one, the keys selected are let go of, and the layer stays selected.
  chosen();
  hit('Escape');
  assert.equal(keying().selected.size, 0);
  hit('Escape');
  assert.equal(getState().sel.inst, 'sky');
  // After the stage it is the stage's.
  press(picture);
  hit('Escape');
  assert.equal(getState().sel.inst, null);
});

// What a key does before anything else sees it (keys.ts look, commands.ts): true where it was taken.
const early = (k, target = body, more = {}) => {
  let took = false;
  sent.length = 0;
  look({ key: k, code: k.length === 1 && /[a-z]/i.test(k) ? 'Key' + k.toUpperCase() : /^\d$/.test(k) ? 'Digit' + k : ({ ',': 'Comma', '.': 'Period', ' ': 'Space' })[k] ?? k, target, shiftKey: false, ctrlKey: false, metaKey: false, altKey: false,
    preventDefault() { took = true; }, stopPropagation() {}, ...more });
  return took;
};
// Come to with the keyboard: Tab, and then the focus arrives.
const tabbed = el => { listeners.get('keydown')({ key: 'Tab' }); listeners.get('focusin')({ target: el }); };
const typed = new El('', panel, 'INPUT');
typed.type = 'text';

test('a control keeps the keys that press it only where the keyboard came to it', () => {
  fresh();
  press(play);
  assert.ok(!controlHas(play));
  tabbed(play);
  assert.ok(controlHas(play));
  press(picture);
  assert.ok(!controlHas(play));
  // Something that gives the focus back after Escape or Enter has not been come to.
  listeners.get('keydown')({ key: 'Escape' });
  listeners.get('focusin')({ target: play });
  assert.ok(!controlHas(play));
  assert.ok(controlHas(typed));
});

test('the space bar plays at once away from the stage, and over it as it is let go', () => {
  fresh();
  let over = false, busy = false, plays = 0, now = 0;
  const holds = [], bar = spacebar(() => ({ over: () => over, hold: v => holds.push(v), busy: () => busy, play: () => plays++ }), () => now);
  const e = (more = {}) => ({ code: 'Space', target: body, ctrlKey: false, altKey: false, metaKey: false, shiftKey: false, took: false, preventDefault() { this.took = true; }, stopPropagation() {}, ...more });
  const tap = (ms = 80, between = () => {}, target = body) => { const d = e({ target }); bar.down(d); between(); now += ms; bar.up(e({ target })); return d.took; };
  // After a click on a layer's row, a button of the timeline or a panel's switch.
  for (const el of [row, play, label, body]) {
    press(el);
    plays = 0;
    assert.ok(tap(80, () => assert.equal(plays, 1), el));
    assert.equal(plays, 1);
  }
  // Held down, it plays once.
  bar.down(e());
  bar.down(e({ repeat: true }));
  bar.up(e());
  assert.equal(plays, 2);
  assert.deepEqual(holds, []);
  // Over the stage it is held first: let go soon it plays, after a drag or a long hold it does not.
  over = true;
  plays = 0;
  tap(80, () => assert.equal(plays, 0));
  assert.equal(plays, 1);
  assert.deepEqual(holds, [true, false]);
  tap(80, () => bar.used());
  tap(900);
  busy = true;
  tap();
  assert.equal(plays, 1);
  busy = false;
  // Where something is typed, and on a button come to with the keyboard, it is theirs.
  over = false;
  assert.ok(!tap(80, undefined, typed));
  tabbed(play);
  assert.ok(!tap(80, undefined, play));
  assert.equal(plays, 1);
  // Nothing of it stays held where the window is left.
  press(picture);
  over = true;
  bar.down(e());
  bar.gone();
  assert.equal(holds.at(-1), false);
  bar.up(e());
  assert.equal(plays, 1);
});

test('the stage\'s time has its keys after a click anywhere, and not where something is typed', () => {
  fresh();
  const was = pv.animated;
  pv.animated = true;
  playStage(false);
  press(row);
  assert.ok(early('End', row));
  assert.equal(stageTime(), 12);
  assert.ok(early('Home', row));
  assert.equal(stageTime(), 0);
  assert.ok(early('<', row, { code: 'Period', shiftKey: true }));
  assert.equal(stageTime(), 1);
  assert.ok(early('.', row));
  assert.ok(Math.abs(stageTime() - 31 / 30) < 1e-6);
  assert.ok(!early('Home', typed));
  // The row come to with the keyboard has the list's first and last again.
  tabbed(row);
  row.what.push('[role="treeitem"]');
  assert.ok(!early('.', typed));
  pv.animated = was;
});

test('the next key frame and the one before, among the tracks that show or those with keys selected', () => {
  fresh();
  const was = pv.animated;
  pv.animated = true;
  setShownTracks([{ id: 'hair', property: 'x' }]);
  seekStage(1);
  assert.ok(early('.', body, { altKey: true }));
  assert.equal(stageTime(), 2);
  early('.', body, { altKey: true });
  assert.equal(stageTime(), 4);
  // Past the last it stays where it is.
  assert.ok(early('.', body, { altKey: true }));
  assert.equal(stageTime(), 4);
  early(',', body, { altKey: true });
  early(',', body, { altKey: true });
  assert.equal(stageTime(), 0);
  setShownTracks([]);
  pv.animated = was;
});

test('layers are shown and hidden, all selected, copied and pasted, but not from the timeline or a field', () => {
  fresh();
  press(picture);
  assert.ok(early('h'));
  assert.deepEqual(did(), ['set']);
  assert.ok(early('c', body, { ctrlKey: true }));
  assert.ok(early('v', body, { ctrlKey: true }));
  assert.deepEqual(did(), ['duplicate']);
  assert.ok(early('a', body, { ctrlKey: true }));
  assert.ok(!early('h', typed));
  assert.ok(!early('a', typed, { ctrlKey: true }));
  assert.ok(!early('v', typed, { ctrlKey: true }));
  press(name);
  for (const k of ['a', 'c', 'v']) assert.ok(!early(k, body, { ctrlKey: true }), k);
});

test('the panels, the help and the lock preview have keys, also from a field', () => {
  fresh();
  const folded = [];
  setPanels({ left: () => folded.push('left'), bottom: () => folded.push('bottom'), right: () => folded.push('right') });
  assert.ok(early('b', typed, { ctrlKey: true }));
  assert.ok(early('j', typed, { ctrlKey: true }));
  assert.ok(early('b', body, { ctrlKey: true, altKey: true }));
  assert.deepEqual(folded, ['left', 'bottom', 'right']);
  early('j', body, { ctrlKey: true, repeat: true });
  assert.equal(folded.length, 3);
  setPanels(null);
  assert.ok(early('F1'));
  assert.equal(getState().dialogs.at(-1).kind, 'shortcuts');
  // While it is open the page has no keys.
  assert.ok(!early('F5'));
  setState({ dialogs: [] });
  assert.ok(early('F5'));
  assert.equal(getState().lock.theme, 'p');
  setState({ lock: null });
});

test('a tool is not changed while something is dragged', () => {
  fresh();
  press(picture);
  assert.ok(early('h'));
  hold(picture);
  assert.ok(!early('h'));
  assert.ok(!early('v'));
  listeners.get('pointerup')();
  assert.ok(early('h'));
});

test('a press is told by its modifiers and no others, whatever Shift and Alt make of the mark', () => {
  const p = (key, code, mods = '') => ({ key, code, ctrlKey: mods.includes('c'), altKey: mods.includes('a'), shiftKey: mods.includes('s'), metaKey: false });
  assert.ok(pressed(p('b', 'KeyB', 'c'), 'Ctrl+B'));
  assert.ok(!pressed(p('b', 'KeyB', 'ca'), 'Ctrl+B'));
  assert.ok(!pressed(p('b', 'KeyB'), 'Ctrl+B'));
  assert.ok(pressed(p('<', 'Comma', 's'), 'Shift+,'));
  assert.ok(pressed(p('н', 'KeyH'), 'H'));      // a layout without the alphabet: the key in its place
  assert.ok(!pressed(p('z', 'KeyY'), 'Y'));     // one with it: the letter
  assert.ok(pressed(p('+', 'Equal', 'cs'), 'Ctrl+Shift++'));
  assert.deepEqual(partsOf('Ctrl++'), ['Ctrl', '+']);
});

test('no two commands of the page have the same key', () => {
  const at = new Map();
  for (const [id, { group, keys }] of Object.entries(SHORTCUTS)) {
    // The timeline's and the layers' are told apart by what was pressed last (keys.ts).
    const where = group === 'keys' || group === 'layers' ? group : 'page';
    for (const k of keys) {
      assert.ok(!at.has(where + k), `${id} and ${at.get(where + k)}: ${k}`);
      at.set(where + k, id);
    }
  }
});

test('what is typed into is a field of text or numbers, and no slider, switch, list or button', () => {
  const el = (tag, type = '', more = {}) => Object.assign(new El('', panel, tag), { type }, more);
  for (const field of [el('INPUT', 'text'), el('INPUT', 'search'), el('INPUT', 'number'), el('INPUT'), el('TEXTAREA'), el('DIV', '', { isContentEditable: true })]) assert.ok(typedInto(field), field.tagName + field.type);
  for (const other of [el('INPUT', 'range'), el('INPUT', 'checkbox'), el('INPUT', 'color'), el('BUTTON', 'button'), el('CANVAS'), body, {}, null]) assert.ok(!typedInto(other), JSON.stringify(other));
});

test('on a slider and a switch undo and the stage\'s time have their keys, but for a slider come to with the keyboard, whose Home is its own', () => {
  fresh();
  const field = type => Object.assign(new El('', panel, 'INPUT'), { type, what: type === 'range' ? ['input', '[role="slider"]'] : ['input'] }), z = { ctrlKey: true }, was = pv.animated;
  for (const type of ['range', 'checkbox']) assert.ok(hit('z', field(type), z), type);
  assert.ok(!hit('z', field('text'), z));
  pv.animated = true;
  const slider = field('range');
  press(slider);
  for (const k of [',', '.', 'Home']) assert.deepEqual([slider, field('checkbox'), field('text')].map(f => early(k, f)), [true, true, false], k);
  tabbed(slider);
  assert.ok(!early('Home', slider));
  assert.ok(early(',', slider));
  pv.animated = was;
});
