// The publish dialog's form (src/steam/publish.ts).
import test from 'node:test';
import assert from 'node:assert/strict';
import { formOf, itemFor, newForm, ratingOf, startForm, wrongIn } from '../src/steam/publish.ts';

const item = (patch = {}) => ({
  id: '700', kind: 'theme', title: 'Night', description: 'Rain.', visibility: 'unlisted', rating: 'Everyone',
  tags: ['Theme', 'Video', 'Landscape', '4K', 'Everyone'], descriptors: [], preview: 'https://example.invalid/p.jpg', ...patch,
});

test('a new item asks for what only its author knows', () => {
  const f = newForm('Night');
  assert.equal(f.title, 'Night');
  assert.deepEqual(Object.keys(wrongIn(f)).sort(), ['genre', 'rights', 'sexual', 'violence']);
  assert.deepEqual(wrongIn({ ...f, genre: 'Anime', sexual: 'none', violence: 'none', rights: true }), {});
});

test('an update starts from the item as Steam has it, and the rights are confirmed again', () => {
  const f = formOf(item(), 'Theme');
  assert.deepEqual([f.item, f.title, f.description, f.visibility, f.genre, f.sexual, f.violence], ['700', 'Night', 'Rain.', 'unlisted', 'Landscape', 'none', 'none']);
  assert.equal(formOf(item({ title: '' }), 'Theme').title, 'Theme');
  assert.deepEqual(wrongIn(f), { rights: 'required' });
});

test('an update keeps the preview the item has, if it has one', () => {
  assert.equal(formOf(item(), 'Theme').preview, 'kept');
  assert.equal(formOf(item({ preview: '' }), 'Theme').preview, 'drawn');
  assert.equal(newForm('Theme').preview, 'drawn');
});

test('changing only the details keeps the rating unless it is rated again', () => {
  const f = formOf(item({ rating: 'Questionable' }), 'Theme');
  assert.deepEqual(wrongIn(f, true), {});
  assert.deepEqual(wrongIn({ ...f, rerate: true }, true), { sexual: 'required', violence: 'required' });
  assert.deepEqual(wrongIn({ ...f, rerate: true, sexual: 'none', violence: 'mild' }, true), {});
});

test('a component has no genre, and its new version goes to the item with its name', () => {
  assert.deepEqual(wrongIn({ ...newForm('Dial', 'A dial.'), sexual: 'none', violence: 'none', rights: true }, false, 'component'), {});
  const own = [item({ id: '1', kind: 'component', title: 'Dial' }), item({ id: '2', title: 'Dial' }), item({ id: '3', kind: 'component', title: 'Ring' })];
  assert.equal(itemFor(own, 'component', '', 'Dial').id, '1');
  assert.equal(itemFor(own, 'component', '3', 'Dial').id, '3');
  assert.equal(itemFor(own, 'component', '2', 'Other'), undefined);
  assert.equal(itemFor(own, 'theme', '', 'Dial'), undefined);
  assert.equal(itemFor([...own, item({ id: '4', kind: 'component', title: 'Dial' })], 'component', '', 'Dial'), undefined);
});

test('a copied project is asked once whether it is another item', () => {
  const own = [item()], p = { kind: 'theme', item: '700', name: 'Dusk', description: '' };
  assert.equal(startForm(own, p).item, '700');
  assert.equal(startForm(own, p).undecided, undefined);
  const asked = startForm(own, { ...p, copied: true });
  assert.deepEqual([asked.item, asked.title, asked.undecided], ['', 'Dusk', true]);
  assert.equal(wrongIn({ ...asked, genre: 'Anime', sexual: 'none', violence: 'none', rights: true }).item, 'required');
  assert.equal(startForm([], { ...p, copied: true }).undecided, undefined);
  assert.equal(startForm([item({ id: '9' })], { ...p, copied: true }).undecided, undefined);
});

test('only the answers Steam keeps are read back from a rating', () => {
  const answers = patch => { const f = formOf(item(patch), 'Theme'); return [f.sexual, f.violence]; };
  assert.deepEqual(answers({ rating: 'Questionable' }), ['', '']);
  assert.deepEqual(answers({ rating: 'Mature', descriptors: ['nuditySexual'] }), ['nudity', '']);
  assert.deepEqual(answers({ rating: 'Mature', descriptors: ['adultOnlySexual', 'violenceGore'] }), ['explicit', 'severe']);
  assert.deepEqual(answers({ rating: 'Mature' }), ['', '']);
});

test('the stricter answer decides the rating', () => {
  assert.equal(ratingOf({ sexual: 'none', violence: '' }), '');
  assert.equal(ratingOf({ sexual: 'none', violence: 'none' }), 'Everyone');
  assert.equal(ratingOf({ sexual: 'suggestive', violence: 'none' }), 'Questionable');
  assert.equal(ratingOf({ sexual: 'none', violence: 'mild' }), 'Questionable');
  assert.equal(ratingOf({ sexual: 'nudity', violence: 'none' }), 'Mature');
  assert.equal(ratingOf({ sexual: 'suggestive', violence: 'severe' }), 'Mature');
});

test('lengths count in bytes of UTF-8, as Steam counts them', () => {
  const f = { ...formOf(item(), 'Theme'), rights: true };
  assert.deepEqual(wrongIn({ ...f, title: '夜'.repeat(42) }), {});
  assert.deepEqual(wrongIn({ ...f, title: '夜'.repeat(43) }), { title: 'too_long' });
  assert.deepEqual(wrongIn({ ...f, title: '  ' }), { title: 'required' });
  assert.deepEqual(wrongIn({ ...f, description: 'a'.repeat(8000) }), { description: 'too_long' });
  assert.deepEqual(wrongIn({ ...f, changeNote: 'a'.repeat(8000) }), { changeNote: 'too_long' });
});
