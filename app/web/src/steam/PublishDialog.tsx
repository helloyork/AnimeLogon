// Publishing a theme or component to the Steam Workshop, as a new item or as an update of one of the account's, or
// changing what Steam says about an item that keeps its files (its details, opened from the Editor's list), the
// way Wallpaper Engine's own dialog does it: what the Workshop shows (its preview picture, title,
// description, genre), who sees it, and two questions its age rating follows from. The native side
// opens it (app/src/host_publish.cpp) and does the rest: closed with Publish, the busy bar shows how far
// the upload is, and an upload that fails opens the dialog again as it was, saying why.
import { useEffect, useId, useRef, useState, type ReactNode } from 'react';
import { Checkbox, Dialog, DialogActions, DialogBody, DialogContent, DialogSurface, DialogTitle } from '@fluentui/react-components';
import { Warning16Regular } from '@fluentui/react-icons';
import { t, tn, type Key } from '../i18n';
import { coverUrl, ownPreviewUrl } from '../native';
import { closeDialog, toast, type Dialog as DialogState } from '../store';
import { Button, cx, Progress, Segmented, Select, Switch, TextInput } from '../ui/controls';
import { Preview as Picture } from './DiscoverPage';
import { OwnProblem } from './OwnProblem';
import { formOf, itemFor, newForm, ratingOf, SEXUAL, VIOLENCE, VISIBILITIES, wrongIn, type Preview, type PublishForm, type Wrong } from './publish';
import { askCover, closePublish, GENRE_TAGS, openInSteam, pickPreview, publish, useSteam } from './state';
import { tagLabel } from './tags';

export function PublishDialog({ d }: { d: Extract<DialogState, { kind: 'publish' }> }) {
  const s = useSteam();
  const p = s.publish;
  const details = !d.source;
  const own = s.own.asking || s.own.error ? null : s.own.items;
  const [form, setForm] = useState<PublishForm | null>(null);
  const [tried, setTried] = useState(false);
  const body = useRef<HTMLDivElement>(null);
  const cancel = () => {
    closeDialog(d.id);
    closePublish();
  };

  // Once Steam has said what the account published: as it was filled in before an upload failed, from
  // the item this theme was published as, or new.
  useEffect(() => {
    if (form || !p || !own) return;
    const known = (id: string) => own.find(i => i.id === id);
    if (details) {
      const item = known(p.item);
      if (!item) {
        // Deleted since the list was shown.
        cancel();
        toast(t('publish.error.gone'));
        return;
      }
      setForm(d.form ? { ...d.form, preview: d.form.preview === 'own' && p.picture ? 'own' : 'kept' } : { ...formOf(item, p.name), preview: 'kept' });
    } else if (d.form) {
      const item = known(d.form.item);
      const { preview } = d.form;
      setForm({ ...d.form, item: item ? item.id : '', preview: (preview === 'own' && !p.picture) || (preview === 'kept' && !item?.preview) ? 'drawn' : preview });
    }
    else {
      const item = itemFor(own, p.kind, p.item, p.name);
      setForm(item ? formOf(item, p.name) : newForm(p.name, p.description));
    }
  }, [form, p, own, d.form]);

  // A picture just picked is the one it gets. One taken again after a failed upload is what the form
  // says already.
  const picture = p?.picture ?? 0;
  const had = useRef<number | null>(null);
  useEffect(() => {
    if (!form) return;
    if (had.current !== null && picture !== had.current) setForm({ ...form, preview: 'own' });
    had.current = picture;
  }, [picture, !form]);
  const pictures = !!form?.pictures;
  const cover = p?.covers[pictures ? 1 : 0];
  useEffect(() => {
    if (p && !details && !cover) askCover(pictures);
  }, [pictures]);

  const wrong = form ? wrongIn(form, details, p?.kind) : {};
  const go = () => {
    if (!form) return;
    setTried(true);
    if (Object.keys(wrong).length) {
      // The first answer still missing, once it is marked.
      window.setTimeout(() => body.current?.querySelector<HTMLElement>('.pub-wrong :is(input, textarea, button)')?.focus(), 0);
      return;
    }
    closeDialog(d.id);
    publish(d.source, form);
  };
  return (
    <Dialog open modalType="alert" onOpenChange={(_, data) => !data.open && cancel()}>
      <DialogSurface className="dialog" style={{ maxWidth: '860px' }}>
        <DialogBody>
          <DialogTitle>{t(details ? 'publish.details.title' : 'publish.title', { name: p?.name ?? '' })}</DialogTitle>
          <DialogContent>
            <div ref={body}>
              {!form && s.own.error ? <OwnProblem />
                : !form || !p ? <div className="pub-wait" role="status"><Progress value={null} label={t('publish.connecting')} /><span className="t-cap">{t('publish.connecting')}</span></div>
                : <Form form={form} set={patch => setForm({ ...form, ...patch })} replace={setForm} wrong={tried ? wrong : {}} error={d.error} />}
            </div>
          </DialogContent>
          <DialogActions>
            <Button onClick={cancel}>{t('button.cancel')}</Button>
            <Button variant="primary" disabled={!form || (form.preview === 'drawn' ? !cover || !!cover.error : form.preview === 'own' && !picture)} onClick={go}>{t(details ? 'publish.save' : form?.item ? 'publish.update' : 'publish.publish')}</Button>
          </DialogActions>
        </DialogBody>
      </DialogSurface>
    </Dialog>
  );
}

function Field({ label, htmlFor, wrong, children }: { label: string; htmlFor?: string; wrong?: Wrong; children: ReactNode }) {
  return (
    <div className={cx('dlg-field', wrong && 'pub-wrong')}>
      <div className="dlg-label">
        <label htmlFor={htmlFor}>{label}</label>
        {wrong && <span className="pub-hint" role="alert">{t(`publish.${wrong}` as Key)}</span>}
      </div>
      {children}
    </div>
  );
}

function Area({ id, value, rows, onChange }: { id: string; value: string; rows: number; onChange: (v: string) => void }) {
  return <label className="field area"><textarea id={id} rows={rows} value={value} spellCheck={false} onChange={e => onChange(e.currentTarget.value)} /></label>;
}

function Form({ form: f, set, replace, wrong, error }: {
  form: PublishForm;
  set: (patch: Partial<PublishForm>) => void;
  replace: (form: PublishForm) => void;
  wrong: Partial<Record<keyof PublishForm, Wrong>>;
  error?: string;
}) {
  const s = useSteam();
  const p = s.publish!;
  const details = !p.source;
  // An item stays what it is: a component's is updated with a component.
  const own = (s.own.items ?? []).filter(i => i.kind === p.kind);
  const id = useId();
  const choose = { value: '', label: t('publish.choose') };
  const options = (values: readonly string[], key: string) => values.map(v => ({ value: v, label: t(`publish.${key}.${v}` as Key) }));
  const rating = ratingOf(f);
  const cover = p.covers[f.pictures ? 1 : 0];
  const item = own.find(i => i.id === f.item);
  // Another item, or a new one: the form starts again from that, but for what is not the item's.
  const target = (item: string) => {
    const chosen = own.find(i => i.id === item);
    const next = chosen ? formOf(chosen, p.name) : newForm(p.name, p.description);
    replace({ ...next, preview: f.preview === 'own' ? 'own' : next.preview, pictures: f.pictures, rights: f.rights });
  };
  const previews: Preview[] = details ? ['kept', 'own'] : item?.preview ? ['kept', 'drawn', 'own'] : ['drawn', 'own'];
  return (
    <div className="pub">
      {error && <p className="pub-error selectable" role="alert"><Warning16Regular />{t(details ? 'publish.details.failed' : 'publish.failed', { why: error })}</p>}
      <div className="pub-side">
        <div className="pub-cover" aria-busy={(f.preview === 'drawn' && !cover) || undefined}>
          {f.preview === 'own' ? <img src={ownPreviewUrl(p.picture)} alt={t('publish.cover')} draggable={false} />
            : f.preview === 'kept' ? <Picture key={item?.preview} url={item?.preview ?? ''} alt={t('publish.cover')} />
            : cover && !cover.error ? <img src={coverUrl(f.pictures, cover.rev)} alt={t('publish.cover')} draggable={false} />
            : cover ? (
              <div className="pub-wait">
                <span className="t-cap">{cover.error}</span>
                <Button size="sm" onClick={() => askCover(f.pictures)}>{t('discover.retry')}</Button>
              </div>
            ) : <div className="pub-wait"><span className="t-cap">{t('publish.cover.drawing')}</span></div>}
        </div>
        <div className="pub-preview">
          <Segmented label={t('publish.cover')} value={f.preview} options={previews.map(v => ({ value: v, label: t(`publish.preview.${v}`) }))}
            onChange={v => (v === 'own' && !p.picture ? pickPreview() : set({ preview: v as Preview }))} />
          {f.preview === 'own' && <button type="button" className="link" onClick={pickPreview}>{t('publish.preview.change')}</button>}
          <p className="t-cap">{t('publish.preview.detail')}</p>
        </div>
        {p.pictures > 0 && (
          <div className="pub-pictures">
            <div className="pub-switch">
              <label id={id + 'pictures'} htmlFor={id + 'picturesOn'}>{t('publish.pictures')}</label>
              <Switch id={id + 'picturesOn'} labelledBy={id + 'pictures'} checked={f.pictures} onChange={pictures => set({ pictures })} />
            </div>
            <p className="t-cap">{tn('publish.pictures.detail', p.pictures)}</p>
          </div>
        )}
      </div>
      <div className="pub-fields dlg-stack">
        {!details && own.length > 0 && (
          <Field label={t('publish.target')} htmlFor={id + 'target'}>
            <Select id={id + 'target'} label={t('publish.target')} value={f.item} onChange={target}
              options={[{ value: '', label: t('publish.target.new') }, ...own.map(i => ({ value: i.id, label: t('publish.target.update', { name: i.title || p.name }) }))]} />
          </Field>
        )}
        <Field label={t('publish.name')} htmlFor={id + 'title'} wrong={wrong.title}>
          <TextInput id={id + 'title'} value={f.title} maxLength={128} live={title => set({ title })} />
        </Field>
        <Field label={t('publish.description')} htmlFor={id + 'text'} wrong={wrong.description}>
          <Area id={id + 'text'} rows={4} value={f.description} onChange={description => set({ description })} />
        </Field>
        {!details && f.item && (
          <Field label={t('publish.change_note')} htmlFor={id + 'note'} wrong={wrong.changeNote}>
            <Area id={id + 'note'} rows={2} value={f.changeNote} onChange={changeNote => set({ changeNote })} />
          </Field>
        )}
        <div className="pub-pair">
          {p.kind === 'theme' && (
            <Field label={t('discover.genre')} htmlFor={id + 'genre'} wrong={wrong.genre}>
              <Select id={id + 'genre'} label={t('discover.genre')} value={f.genre} onChange={genre => set({ genre })}
                options={[choose, ...GENRE_TAGS.map(g => ({ value: g, label: tagLabel(g) }))]} />
            </Field>
          )}
          <Field label={t('publish.visibility')} htmlFor={id + 'visibility'}>
            <Select id={id + 'visibility'} label={t('publish.visibility')} value={f.visibility} onChange={visibility => set({ visibility })}
              options={options(VISIBILITIES, 'visibility')} />
          </Field>
        </div>
        {details && !f.rerate ? (
          <p className="pub-rated">
            <span className="t-cap">{t('publish.rating', { rating: tagLabel(item?.rating || 'Mature') })}</span>
            <button type="button" className="link" onClick={() => set({ rerate: true })}>{t('publish.rerate')}</button>
          </p>
        ) : <div className="dlg-field">
          <div className="pub-pair">
            <Field label={t('publish.sexual')} htmlFor={id + 'sexual'} wrong={wrong.sexual}>
              <Select id={id + 'sexual'} label={t('publish.sexual')} value={f.sexual} onChange={sexual => set({ sexual })}
                options={[choose, ...options(SEXUAL, 'sexual')]} />
            </Field>
            <Field label={t('publish.violence')} htmlFor={id + 'violence'} wrong={wrong.violence}>
              <Select id={id + 'violence'} label={t('publish.violence')} value={f.violence} onChange={violence => set({ violence })}
                options={[choose, ...options(VIOLENCE, 'violence')]} />
            </Field>
          </div>
          <p className="t-cap" aria-live="polite">{rating ? t('publish.rating', { rating: tagLabel(rating) }) : t('publish.rating.unknown')}</p>
        </div>}
        {!details && <div className={cx('pub-rights', wrong.rights && 'pub-wrong')}>
          <Checkbox checked={f.rights} onChange={(_, data) => set({ rights: data.checked === true })} label={t('publish.rights')} />
          {wrong.rights && <p className="pub-hint" role="alert">{t('publish.rights.required')}</p>}
          <p className="t-cap">
            {t('publish.terms')}{' '}
            <button type="button" className="link" onClick={() => openInSteam('agreement')}>{t('publish.terms.open')}</button>
          </p>
        </div>}
      </div>
    </div>
  );
}
