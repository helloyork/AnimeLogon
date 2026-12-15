// The Editor's keys, as its table has them (editor/shortcuts.ts): a list for each group, in three columns.
import { Fragment } from 'react';
import { t as tr } from '../i18n';
import { GROUPS, keysText, listed, partsOf, SHORTCUTS } from '../editor/shortcuts';

export function Shortcuts() {
  return (
    <div className="shortcuts">
      {GROUPS.map((column, i) => (
        <div key={i}>
          {column.map(([group, name]) => (
            <section key={group}>
              <h3>{tr(name)}</h3>
              <dl>
                {listed(group).map(id => (
                  <div key={id}>
                    <dt>{tr(SHORTCUTS[id].says)}</dt>
                    <dd>{SHORTCUTS[id].keys.map(k => <Fragment key={k}>{partsOf(k).map(p => <kbd key={p}>{keysText(p)}</kbd>)}<i /></Fragment>)}</dd>
                  </div>
                ))}
              </dl>
            </section>
          ))}
        </div>
      ))}
    </div>
  );
}
