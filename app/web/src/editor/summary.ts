// What a folded section of the theme page's panel says on its heading: the values inside it, as
// their fields show them, in the order they stand. Each field reports its value as text, with the
// element it is drawn in for the order; the section collects what is reported inside it. A field
// outside any section reports to no one.
import { createContext, useContext, useEffect, useId, useRef } from 'react';

export interface Said { text: string; el: Element }
export type Report = (id: string, said: Said | null) => void;

export const SummaryContext = createContext<Report | null>(null);

// Reports `text` (nothing when empty) for as long as the caller is drawn; the returned ref goes on
// the caller's own element, which places the text among the others.
export function useSummary<T extends Element>(text: string | null | undefined) {
  const report = useContext(SummaryContext);
  const id = useId();
  const ref = useRef<T>(null);
  useEffect(() => {
    if (report) report(id, text && ref.current ? { text, el: ref.current } : null);
  }, [report, id, text]);
  useEffect(() => () => report?.(id, null), [report, id]);
  return ref;
}

// The reported texts in the order their elements stand on the page, joined into one line.
export function summarise(said: Iterable<Said>) {
  return [...said]
    .sort((a, b) => (a.el.compareDocumentPosition(b.el) & Node.DOCUMENT_POSITION_PRECEDING ? 1 : -1))
    .map(s => s.text)
    .join(' · ');
}
