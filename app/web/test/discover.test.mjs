// The Discover page without Steam shows discover.json's line in the page's language (src/steam/language.ts).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { inLanguage } from '../src/steam/language.ts';

test('the line of the page\'s language, else the other Chinese, the one for all, English, any', () => {
  const all = { 'zh-Hans': '简', 'zh-Hant': '繁', en: 'en', ja: 'ja' };
  assert.equal(inLanguage(all, 'zh-Hant'), '繁');
  assert.equal(inLanguage(all, 'ja'), 'ja');
  assert.equal(inLanguage({ 'zh-Hans': '简', en: 'en' }, 'zh-Hant'), '简');
  assert.equal(inLanguage({ 'zh-Hant': '繁', en: 'en' }, 'zh-Hans'), '繁');
  assert.equal(inLanguage({ '': 'one', en: 'en' }, 'ja'), 'one');
  assert.equal(inLanguage({ en: 'en', 'zh-Hans': '简' }, 'ja'), 'en');
  assert.equal(inLanguage({ 'zh-Hans': '简' }, 'en'), '简');
  assert.equal(inLanguage({}, 'en'), undefined);
});
