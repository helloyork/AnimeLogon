// What the panel beside the stage is built of: cards that fold, and the rows in them that open something.
import { useCallback, useRef, useState, type ReactNode } from 'react';
import { ChevronDown12Regular, ChevronRight12Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { cx, Switch } from '../ui/controls';
import { SummaryContext, summarise, useSummary, type Report, type Said } from './summary';

/* --- sections that fold --- */
// Which sections are open stays as the person left it while the window is open, so going from one
// component to another does not fold and unfold them again.
const openSections = new Map<string, Set<string>>();
export function useSections(scope: string, initial: string[]) {
  const [open, setOpen] = useState<Set<string>>(() => openSections.get(scope) ?? new Set(initial));
  return {
    isOpen: (v: string) => open.has(v),
    toggle: (v: string) => {
      const next = new Set(open);
      if (!next.delete(v)) next.add(v);
      openSections.set(scope, next);
      setOpen(next);
    },
  };
}
export type Sections = ReturnType<typeof useSections>;

// A card: its heading folds it. Folded, the fields inside are still drawn, hidden, so that the
// heading can say the values they show (summary.ts). What the whole card is about may be turned on and off by a
// switch in the heading; off, there is nothing to unfold.
export function Section({ value, title, sections, turn, children }: { value: string; title: string; sections?: Sections; turn?: { on: boolean; set: (on: boolean) => void }; children: ReactNode }) {
  const open = (sections ? sections.isOpen(value) : true) && turn?.on !== false;
  const said = useRef(new Map<string, Said>());
  const [summary, setSummary] = useState('');
  const report = useCallback<Report>((id, s) => {
    const all = said.current;
    if (s) all.set(id, s);
    else if (!all.delete(id)) return;
    const text = summarise(all.values());
    setSummary(was => (was === text ? was : text));
  }, []);
  return (
    <section className={cx('sec', !open && 'closed', turn && 'turned')}>
      {turn && <span className="sec-turn"><Switch checked={turn.on} label={title} onChange={on => { turn.set(on); if (on && sections && !sections.isOpen(value)) sections.toggle(value); }} /></span>}
      <button type="button" className="sec-h" aria-expanded={open} disabled={turn?.on === false} onClick={() => sections?.toggle(value)}>
        <span className="tt">{title}</span>
        {!open && summary && <span className="sec-sum ellipsis num" title={summary}>{summary}</span>}
        <ChevronDown12Regular />
      </button>
      <div className="sec-b" hidden={!open}>
        <SummaryContext.Provider value={report}>{children}</SummaryContext.Provider>
      </div>
    </section>
  );
}

// Says `text` on the heading of the section it is in, where no field does: the wallpaper's name, a
// component in the list.
export function Says({ text }: { text: string | null }) {
  const ref = useSummary<HTMLSpanElement>(text);
  return <span ref={ref} hidden />;
}

// A row that opens something: a part, a layer. A part that can be left out has its switch near the
// row's end, as a component has in the list of components; the chevron after it still says that
// the row opens, and opens it too.
export function OpenRow({ title, detail, onOpen, shown, onShow }: { title: string; detail?: string; onOpen: () => void; shown?: boolean; onShow?: (on: boolean) => void }) {
  const said = useSummary<HTMLDivElement>(onShow && !shown ? null : title);
  return (
    <div ref={said} className="item">
      <button type="button" className="go" onClick={onOpen}>
        <span className="tx">
          <span className="ellipsis">{title}</span>
          {detail && <small className="ellipsis">{detail}</small>}
        </span>
        {!onShow && <ChevronRight12Regular className="chev" />}
      </button>
      {onShow && (
        <>
          <Switch checked={!!shown} label={tr('inspector.show_named', { name: title })} onChange={onShow} />
          {/* Only for the pointer: the name before it is the row's button for the keyboard. */}
          <span className="chev-after" aria-hidden="true" onClick={onOpen}><ChevronRight12Regular className="chev" /></span>
        </>
      )}
    </div>
  );
}
