// Who a key is for on the Editor's page (src/editor/keyplace.ts, keys.ts, timelinekeys.ts): the part pressed last, also
// where that left the focus nowhere. Delete after the timeline deletes the keys selected and never the layer; after the
// panel, the bars and the list of exposed properties, nothing; Escape closes the clip open on the timeline. And what is typed
// into, which keeps its keys: no slider and no switch.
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
const { keyboardTo, keyPlace, movePlace, typedInto, watchKeyboard } = await import('../src/editor/keyplace.ts');
const { pv } = await import('../src/preview.ts');
const { sheetKey, timelineKey, viewKeys } = await import('../src/editor/timelinekeys.ts');
const { keying, selectSheet } = await import('../src/editor/keying.ts');
const { openClip, openedClip } = await import('../src/editor/clipview.ts');
const { playStage, stageHeld } = await import('../src/editor/stageclock.ts');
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

const { key } = pageKeys();
watchKeyboard();
viewKeys(e => sheetKey(e, { rows: [], s: scene, step: 1 / 30 }));
const press = el => listeners.get('pointerdown')({ target: el });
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
  setState({ view: 'theme', themePage: 'lock', dialogs: [], lock: null, project: { id: 'p', name: 'p', scene }, open: { instances: [], wakeSeconds: 2 }, sel: { inst, part: null }, also: [], inGroup: null });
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

test('Space plays and pauses for the timeline, unless a button of it has the focus', () => {
  fresh();
  playStage(false);
  press(name);
  assert.ok(hit(' '));
  assert.ok(!stageHeld());
  assert.ok(timelineKey({ key: ' ', repeat: true }));
  assert.ok(!stageHeld());
  assert.ok(!timelineKey({ key: ' ' }, true));
  assert.ok(timelineKey({ key: 'Delete' }, true));
  playStage(false);
});

test('what is typed into is a field of text or numbers, and no slider, switch, list or button', () => {
  const el = (tag, type = '', more = {}) => Object.assign(new El('', panel, tag), { type }, more);
  for (const field of [el('INPUT', 'text'), el('INPUT', 'search'), el('INPUT', 'number'), el('INPUT'), el('TEXTAREA'), el('DIV', '', { isContentEditable: true })]) assert.ok(typedInto(field), field.tagName + field.type);
  for (const other of [el('INPUT', 'range'), el('INPUT', 'checkbox'), el('INPUT', 'color'), el('BUTTON', 'button'), el('CANVAS'), body, {}, null]) assert.ok(!typedInto(other), JSON.stringify(other));
});

test('on a slider and a switch undo and the frames have their keys, and Home is the slider\'s', () => {
  fresh();
  const field = type => Object.assign(new El('', panel, 'INPUT'), { type }), z = { ctrlKey: true }, was = pv.animated;
  for (const type of ['range', 'checkbox']) assert.ok(hit('z', field(type), z), type);
  assert.ok(!hit('z', field('text'), z));
  pv.animated = true;
  for (const k of [',', '.']) assert.deepEqual(['range', 'checkbox', 'text'].map(type => hit(k, field(type))), [true, true, false]);
  assert.deepEqual(['range', 'checkbox', 'text'].map(type => hit('Home', field(type))), [false, true, false]);
  pv.animated = was;
});
