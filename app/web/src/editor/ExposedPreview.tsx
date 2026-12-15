// Under the stage while the list of what the theme leaves to whoever uses it is open, in place of the timeline: the
// settings as the theme's page in the library will show them, in the window's language, in their groups, those
// another hides left out. The native side writes them as it writes that page's (projectTry, Library::
// WriteSceneSettings), from the scene the project builds. What is set here is only tried out on the stage.
import { useEffect } from 'react';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import { ResetButton } from '../ui/controls';
import { askPreview, tryNone, tryValue, useExposed } from './exposed';
import { wallpaperFields, type OwnValues } from './wallpaper';

const own: OwnValues = {
  write: id => v => tryValue(id, String(v)),
  reset: id => tryValue(id, null),
};

export function ExposedPreview() {
  const s = useStore(), x = useExposed();
  const sc = s.project?.scene ?? null;
  // Asked again whenever the scene changes.
  useEffect(() => { askPreview(); }, [sc]);
  const settings = x.preview ?? [];
  const tried = Object.keys(x.trial).length > 0;
  return (
    <section className="timeline exposed-preview" aria-label={tr('exposed.preview')}>
      <div className="time-line xpreview-head">
        <span className="t-cap">{tr('exposed.preview')}</span>
        {tried && <ResetButton label={tr('exposed.try.reset')} onClick={tryNone} />}
      </div>
      <div className="xpreview-body" data-scrolls>
        {settings.some(st => st.shown !== false) ? (
          <div className="xpreview-page">
            <div className="props">{wallpaperFields(settings, true, own)}</div>
          </div>
        ) : (
          <p className="t-cap3 xnone">{tr('exposed.preview.none')}</p>
        )}
      </div>
    </section>
  );
}
