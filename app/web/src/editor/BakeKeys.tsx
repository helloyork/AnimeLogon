// What moves a value by itself, a chain's sway, a wave, a wander, a breath, made key frames (app/src/sceneedit.h Bake): a
// button that opens where they are to go. Into an additive track, unless the author says otherwise: what the value is set
// to stays as it is and free to be set, the weight then says how much of the motion there is, and muted it is gone; or the
// track that sets the value, where nothing sets it yet. On a clip as long as the motion takes to come round, where the main
// timeline is no whole number of times as long, since on that its period would change to fit; a wander never comes round.
// What can be is in bakeable.ts.
import { Popover, PopoverSurface, PopoverTrigger } from '@fluentui/react-components';
import { Diamond16Regular } from '@fluentui/react-icons';
import { useState } from 'react';
import { t as tr } from '../i18n';
import { useStore } from '../store';
import { Button, Segmented } from '../ui/controls';
import { divides, type Bakeable } from './bakeable';
import { Prop } from './fields';
import { edit } from './scene';
import { bake, type Baking } from './tracks';

// `name`: what the tracks and the clip made are called.
export function BakeKeys({ what, name }: { what: Bakeable | null; name: string }) {
  const s = useStore().project?.scene, [open, setOpen] = useState(false);
  const [into, setInto] = useState('added'), [time, setTime] = useState('');
  if (!s || !what) return null;
  const length = s.length || 12, clip = what.period > 0 && (time || (divides(what.period, length) ? 'main' : 'clip')) === 'clip', added = what.set || into === 'added';
  const go = () => {
    setOpen(false);
    const how: Baking = { add: added, ...(clip ? { clip } : {}), name };
    void edit(what.of.map(r => bake(r.id, r.property, how)), what.of.length > 1 ? { step: tr('step.bake_all', { name }) } : {});
  };
  return (
    <Popover open={open} onOpenChange={(_, d) => setOpen(d.open)} positioning={{ position: 'before', align: 'top', offset: 8 }} trapFocus>
      <PopoverTrigger disableButtonEnhancement><Button size="sm" className="in-section bake-keys" icon={<Diamond16Regular />}>{tr('bake.title')}</Button></PopoverTrigger>
      <PopoverSurface className="pop bind-pop" aria-label={tr('bake.title')}>
        <h3>{tr('bake.title')}</h3>
        <div className="props">
          <Prop label={tr('bake.into')}>
            <Segmented label={tr('bake.into')} value={added ? 'added' : 'main'} onChange={setInto} options={[{ value: 'added', label: tr('bake.into.added') }, { value: 'main', label: tr('bake.into.main'), disabled: what.set }]} />
          </Prop>
          <Prop label={tr('bake.time')}>
            <Segmented label={tr('bake.time')} value={clip ? 'clip' : 'main'} onChange={setTime} options={[{ value: 'clip', label: tr('bake.time.clip'), disabled: !what.period }, { value: 'main', label: tr('bake.time.main') }]} />
          </Prop>
        </div>
        <div className="clip-foot"><Button size="sm" variant="primary" onClick={go}>{tr('bake.go')}</Button></div>
      </PopoverSurface>
    </Popover>
  );
}
