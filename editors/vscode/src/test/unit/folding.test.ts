// Folding component.alc by its elements, blocks and comments.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { foldingRanges } from '../../folding';

const component = [
  '<meta format="2" name="Today" author="A"/>', // 0
  '<!-- A comment', // 1
  '     over two lines. -->', // 2
  '<settings>', // 3
  '  <color id="ink" label="Colour" default="#FFFFFF"/>', // 4
  '  <choice id="look" label="Style" default="a">', // 5
  '    <option value="a" label="A"/>', // 6
  '  </choice>', // 7
  '</settings>', // 8
  '<script lang="lua" context="service">', // 9
  '  function Service.finish(i)', // 10
  '    if x < 3 then return "</div>" end', // 11
  '  end', // 12
  '</script>', // 13
  '<div anchor="top-left" size="4" style="--a: {Settings.ink}; --b: {1 > 0 and "x" or "y"}"', // 14
  '     class="list">', // 15
  '  {#if Session.state == "locked"}', // 16
  '    <p>{"}"} a</p>', // 17
  '    {#each Feed.tasks as t, i}', // 18
  '      <span class:done={t.done}>{t.title}</span>', // 19
  '    {:else}', // 20
  '      <p>Nothing</p>', // 21
  '    {/each}', // 22
  '  {:else if Store.left}', // 23
  '    <p>{Store.left}</p>', // 24
  '  {/if}', // 25
  '</div>', // 26
  '<style>', // 27
  '  .list { display: flex; }', // 28
  '  .x::before { content: "<p>"; }', // 29
  '</style>', // 30
].join('\r\n');

test('elements, blocks, branches, scripts, styles and comments fold', () => {
  assert.deepEqual(foldingRanges(component), [
    { start: 1, end: 2, comment: true },
    { start: 3, end: 7 },
    { start: 5, end: 6 },
    { start: 9, end: 12 },
    { start: 14, end: 25 },
    { start: 16, end: 22 },
    { start: 18, end: 19 },
    { start: 20, end: 21 },
    { start: 23, end: 24 },
    { start: 27, end: 29 },
  ]);
});

test('what is left open or closed twice folds what it can', () => {
  const text = ['<div>', '  <p>', '  <span>a</span>', '</div>', '</div>', '{/if}'].join('\n');
  assert.deepEqual(foldingRanges(text), [{ start: 0, end: 2 }]);
  assert.deepEqual(foldingRanges(''), []);
  assert.deepEqual(foldingRanges('<div'), []);
});
