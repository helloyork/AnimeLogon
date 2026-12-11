// Which of the lines discover.json wrote, by language tag, the Discover page shows without Steam
// (DiscoverElsewhere.tsx): the page's own language, the other Chinese, the one written for every
// language (tag ""), English, then whichever there is.
export function inLanguage(of: Record<string, string>, lang: string): string | undefined {
  const sibling = lang === 'zh-Hans' ? 'zh-Hant' : lang === 'zh-Hant' ? 'zh-Hans' : lang;
  for (const tag of [lang, sibling, '', 'en']) if (of[tag]) return of[tag];
  return Object.values(of)[0];
}
