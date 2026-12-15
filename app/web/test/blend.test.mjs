// When a component can be dragged as a picture of its own under the others (src/blend.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { blendedOver } from '../src/blend.ts';

const stack = [{ id: 'a', visible: true }, { id: 'b', visible: true }, { id: 'c', visible: true }];

test('a component under one that blends is not taken out of the picture', () => {
  assert.equal(blendedOver('a', stack, { b: 'screen' }, []), true);
  assert.equal(blendedOver('a', stack, {}, []), false);
  // Itself, and what is under it, blend with what stays in the picture.
  assert.equal(blendedOver('b', stack, { a: 'screen', b: 'screen' }, []), false);
  assert.equal(blendedOver('a', [stack[0], { id: 'b', visible: false }], { b: 'screen' }, []), false);
});

test('one the page draws from frames stays blended over it', () => {
  assert.equal(blendedOver('a', stack, { b: 'screen' }, ['b.p1']), false);
  assert.equal(blendedOver('a', stack, { b: 'screen', c: 'overlay' }, ['b.p1']), true);
});
