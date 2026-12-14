// What to import, asked before anything is opened. First a theme or a component. A theme then asks
// which kind: a video, a picture, a scene, a theme package, Wallpaper Engine's wallpapers, or a web wallpaper's
// folder -- which first asks whether it takes clicks on the logon screen; a component goes
// straight to the component library's own import (a file dialog, then the administrator's approval).
// Opened from a dialog that makes a theme (`from`), only the theme's kinds are asked about. Each
// kind says what it makes and which file types it takes; the types are the ones the native side's
// file dialog lists for that kind (environment `importable`). Wallpaper Engine stays in the list
// where it is not found, unavailable, saying why. While another import runs (the busy bar is up),
// none is available. Plugins are left out: they are installed from the settings page, or by a double
// click on the file.
import { useId, useLayoutEffect, useRef, useState, type ReactNode } from 'react';
import { Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import {
  ArrowLeft16Regular,
  Box20Regular,
  ChevronRight20Regular,
  Globe20Regular,
  Image20Regular,
  ImageMultiple20Regular,
  Layer20Regular,
  PuzzlePiece20Regular,
  Video20Regular,
  VideoClipMultiple20Regular,
} from '@fluentui/react-icons';
import { list, t as tr } from '../i18n';
import { UacShield } from '../icons';
import { send } from '../native';
import { closeDialog, importKind, importWebFolder, openDialog, useStore, type Dialog as DialogState } from '../store';
import type { ImportKind } from '../types';
import { Button, IconButton, Switch, cx } from '../ui/controls';

const ICONS: Record<ImportKind, ReactNode> = { video: <Video20Regular />, picture: <Image20Regular />, scene: <Layer20Regular />, package: <Box20Regular /> };
const KINDS: ImportKind[] = ['video', 'picture', 'scene', 'package'];

export function ImportDialog({ d }: { d: Extract<DialogState, { kind: 'import' }> }) {
  const s = useStore();
  const asked = d.from !== undefined;
  const [step, setStep] = useState<'what' | 'theme' | 'web'>(asked ? 'theme' : 'what');
  const [interactive, setInteractive] = useState(false);
  const close = () => closeDialog(d.id);
  // The button that changes the step goes away with the step it is on, and the focus would go with it: out of the dialog,
  // where Esc no longer closes it. It goes on to the first choice of the step shown or, back from one, to the kind that led
  // there.
  const content = useRef<HTMLDivElement>(null), was = useRef(step);
  useLayoutEffect(() => {
    if (was.current === step) return;
    const shown = content.current;
    (shown?.querySelector<HTMLElement>(`[data-opens="${was.current}"]`) ?? shown?.querySelector<HTMLElement>('.kind, input'))?.focus();
    was.current = step;
  }, [step]);
  const choose = (kind: ImportKind | 'workshop') => {
    close();
    importKind(kind, d.from);
  };
  const we = s.env.wallpaperEngine, busy = !!s.busy;
  const types = (kinds: string[]) => list(kinds.map(e => '.' + e));
  return (
    <Dialog open onOpenChange={(_, data) => !data.open && close()}>
      <DialogSurface className="dialog" style={{ maxWidth: '480px' }}>
        <DialogBody>
          <DialogTitle>
            {step === 'web' ? (
              <span className="kinds-title">
                <IconButton size="sm" label={tr('nav.back')} icon={<ArrowLeft16Regular />} onClick={() => setStep('theme')} />
                {tr('dialog.import.web.title')}
              </span>
            ) : step === 'theme' && !asked ? (
              <span className="kinds-title">
                <IconButton size="sm" label={tr('nav.back')} icon={<ArrowLeft16Regular />} onClick={() => setStep('what')} />
                {tr('dialog.import.theme.title')}
              </span>
            ) : step === 'theme' ? tr('dialog.import.theme.title') : tr('dialog.import.title')}
          </DialogTitle>
          <DialogContent ref={content}>
            {step === 'what' ? (
              <div className="kinds">
                <Kind icon={<ImageMultiple20Regular />} name={tr('dialog.import.theme')} detail={tr('dialog.import.theme.detail')}
                  unavailable={busy} opens="theme" onChoose={() => setStep('theme')} />
                {/* A file dialog follows, then the administrator's approval to install what is chosen. */}
                <Kind icon={<PuzzlePiece20Regular />} name={tr('dialog.import.component')} shield detail={tr('dialog.import.component.detail')}
                  types={types(s.env.importable.component ?? [])} unavailable={busy}
                  onChoose={() => { close(); send('importComponent', { add: false }); }} />
              </div>
            ) : step === 'web' ? (
              <div className="web-import">
                <p>{tr('dialog.import.web.about')}</p>
                <InteractiveSwitch value={interactive} onChange={setInteractive} />
              </div>
            ) : (
              <div className="kinds">
                {KINDS.filter(k => k !== 'scene' || s.env.scenes).map(k => (
                  // A file dialog follows, then the administrator's approval to install what is chosen.
                  <Kind key={k} icon={ICONS[k]} name={tr(`dialog.import.${k}`)} shield detail={tr(`dialog.import.${k}.detail`)}
                    types={types(s.env.importable[k])} unavailable={busy} onChoose={() => choose(k)} />
                ))}
                {/* A wallpaper brought in before, under a new theme: chosen in a dialog of its own, unless that
                    is where this was opened from. */}
                {!asked && (
                  <Kind icon={<ImageMultiple20Regular />} name={tr('dialog.import.library')} detail={tr('dialog.import.library.detail')}
                    onChoose={() => { close(); openDialog({ kind: 'newTheme' }); }} />
                )}
                {/* Its own dialog follows, whose Import asks for the approval. */}
                <Kind icon={<VideoClipMultiple20Regular />} name="Wallpaper Engine" detail={tr(we ? 'dialog.import.we.detail' : 'dialog.import.we.missing')}
                  types={tr('dialog.import.we.types')} unavailable={!we || busy} onChoose={() => choose('workshop')} />
                {/* Whether it takes clicks is asked first; the folder dialog follows, then the approval. */}
                {s.env.web && (
                  <Kind icon={<Globe20Regular />} name={tr('dialog.import.web')} detail={tr('dialog.import.web.detail')}
                    types={tr('dialog.import.web.types')} unavailable={busy} opens="web" onChoose={() => setStep('web')} />
                )}
              </div>
            )}
          </DialogContent>
          <DialogActions>
            <Button onClick={close}>{tr('button.cancel')}</Button>
            {step === 'web' && (
              <Button variant="primary" shield disabled={busy} onClick={() => {
                close();
                if (d.from !== undefined) closeDialog(d.from);
                importWebFolder(interactive);
              }}>{tr('dialog.import.web.pick')}</Button>
            )}
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}

// Whether a web wallpaper takes clicks on the logon screen, as importing one asks it: off unless the
// person turns it on, and saying what a click does either way -- or that no click goes to it while the
// lock screen's content takes no input. The theme page has the same switch.
export function InteractiveSwitch({ value, onChange }: { value: boolean; onChange: (on: boolean) => void }) {
  const id = useId();
  const blocked = !useStore().lib?.settings.componentInput;
  return (
    <div className="interactive">
      <div className="ptoggle">
        <label className="plabel" htmlFor={id}>{tr('web.interactive')}</label>
        <Switch id={id} checked={value} onChange={onChange} />
      </div>
      <p className="t-cap3">{tr(blocked ? 'web.interactive.blocked' : value ? 'web.interactive.on' : 'web.interactive.off')}</p>
    </div>
  );
}

// One kind: a button named by its name and described by what it makes and the types it takes; with
// `opens`, it leads to that step of the dialog, which a chevron shows. An unavailable one can still
// be reached by the keyboard, so its reason is read out, but does nothing.
function Kind({ icon, name, shield, detail, types, opens, unavailable, onChoose }: {
  icon: ReactNode;
  name: string;
  shield?: boolean;
  detail: string;
  types?: string;
  opens?: string;
  unavailable?: boolean;
  onChoose: () => void;
}) {
  const id = useId();
  return (
    <button type="button" className={cx('kind', unavailable && 'off')} aria-labelledby={id + 'n'} aria-describedby={types ? `${id}d ${id}t` : id + 'd'}
      aria-disabled={unavailable || undefined} data-opens={opens} onClick={() => !unavailable && onChoose()}>
      <span className="kind-icon" aria-hidden="true">{icon}</span>
      <span className="kind-text">
        <span className="kind-name" id={id + 'n'}>{shield && <UacShield />}{name}</span>
        <span className="t-cap" id={id + 'd'}>{detail}</span>
        {types && <span className="t-cap3" id={id + 't'}>{types}</span>}
      </span>
      {opens && <span className="kind-more" aria-hidden="true"><ChevronRight20Regular /></span>}
    </button>
  );
}
