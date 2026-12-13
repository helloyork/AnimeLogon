// The eyes of a layer's picture in the right column while they are framed (eyespointer.ts): each of them, picked by a
// press, with what can be done to it; which line is which; and the closing eyes made of them (eyeslids.ts): how they
// close, whether they look about, and the brush that repairs the skin over them.
import { useEffect } from 'react';
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { MoreHorizontal16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { select, useStore } from '../store';
import type { SceneLayer } from '../types';
import { Button, cx, IconButton, NumberInput, ResetButton, Segmented, Slider, Switch } from '../ui/controls';
import { leaveLids, lidsOf, lookPreview, lookTo, makeLids, makingLids, repairBrush, REPAIR_SIZES, setGaze, setRepairBrush, setStyle, shutAt, shutEyes, STYLE_RANGES, styleOf, tooSmall, tryStyle, useLids, type EyeStyle } from './eyeslids';
import { EYE_LINES, eyesOf, eyeSide, findAgain, irisesOf, lookingForEyes, pickedEye, pickEye, removeEye, useEyes } from './eyespointer';
import { Prop } from './fields';
import { scene } from './scene';
import { Head } from './SceneView';
import { layerName } from './scenewords';
import { Section, useSections, type Sections } from './sections';

export function EyesView({ layer }: { layer: SceneLayer }) {
  useStore();
  useEyes();
  const sections = useSections('eyes', ['list', 'lines', 'close', 'repair']), eyes = eyesOf(layer.id), picked = pickedEye(layer.id), busy = lookingForEyes();
  return (
    <>
      <Head title={tr('bones.shape.eyes')} path={[{ label: layerName(layer), go: () => select(layer.id) }]} />
      <Section value="list" title={tr('bones.shape.eyes')} sections={sections}>
        {eyes.length > 0 && (
          <div className="shape-list" role="listbox" aria-label={tr('bones.shape.eyes')}>
            {eyes.map((_, i) => {
              const name = tr(eyeSide(eyes, i) === 'left' ? 'eyes.left' : 'eyes.right');
              return (
                <div key={i} className={cx('shape-row', i === picked && 'on')} role="option" aria-selected={i === picked}>
                  <button type="button" className="shape-name" data-own-keys onClick={() => pickEye(layer.id, i)}
                    onKeyDown={e => {
                      if (e.key !== 'Delete') return;
                      e.preventDefault();
                      e.stopPropagation();
                      void removeEye(layer.id, i);
                    }}>
                    <span className="ellipsis">{name}</span>
                  </button>
                  <Menu positioning={{ position: 'below', align: 'end', offset: 4 }}>
                    <MenuTrigger disableButtonEnhancement>
                      <IconButton size="sm" quiet className="more" label={tr('layers.options', { name })} icon={<MoreHorizontal16Regular />} />
                    </MenuTrigger>
                    <MenuPopover className="menu">
                      <MenuList>
                        <MenuItem disabled={busy} onClick={() => void findAgain(layer.id, i)}>{tr('eyes.find_again')}</MenuItem>
                        <MenuItem secondaryContent="Delete" onClick={() => void removeEye(layer.id, i)}>{tr('layers.delete')}</MenuItem>
                      </MenuList>
                    </MenuPopover>
                  </Menu>
                </div>
              );
            })}
          </div>
        )}
      </Section>
      <Section value="lines" title={tr('eyes.lines')} sections={sections}>
        <ul className="eye-legend">
          {EYE_LINES.map(line => <li key={line}><span className={cx('swatch', line)} />{tr(line === 'upper' ? 'eyes.upper' : line === 'lash' ? 'eyes.lash' : 'eyes.lower')}</li>)}
          {irisesOf(layer.id) && eyes.some(e => e.iris) && <li><span className="swatch iris" />{tr('eyes.iris')}</li>}
        </ul>
      </Section>
      {eyes.length > 0 && <CloseSection layer={layer} sections={sections} />}
    </>
  );
}

type Amount = 'closed' | 'thickness' | 'curve' | 'reach';
type AmountWord = 'eyes.closed' | 'eyes.thickness' | 'eyes.curve' | 'eyes.reach';
const AMOUNTS: [Amount, AmountWord][] = [['closed', 'eyes.closed'], ['thickness', 'eyes.thickness'], ['curve', 'eyes.curve']];
const LOOKS = ['eyes.gaze_across', 'eyes.gaze_up'] as const;

function CloseSection({ layer, sections }: { layer: SceneLayer; sections: Sections }) {
  useLids();
  const id = layer.id, made = lidsOf(id), style = styleOf(id), busy = makingLids() || lookingForEyes(), small = tooSmall(layer, eyesOf(id)), shut = shutAt();
  // What is only for the eyes while they are worked on goes with them.
  useEffect(() => leaveLids, [id]);
  const whole = small || !!made?.whole, look = lookPreview();
  const amount = ([name, word]: [Amount, AmountWord]) => {
    const [least, most] = STYLE_RANGES[name], value = style[name], set = (v: number): Partial<EyeStyle> => ({ [name]: v });
    return (
      <Prop key={name} id={`eyes-${name}`} label={tr(word)} summary={`${Math.round(value * 100)} %`}>
        <Slider id={`eyes-${name}`} label={tr(word)} min={least} max={most} step={0.01} value={value} disabled={busy} onChange={v => tryStyle(id, set(v))} onDone={() => setStyle(id)} />
        <NumberInput label={tr(word)} value={Math.round(value * 100)} min={least * 100} max={most * 100} step={1} digits={0} unit="%" onCommit={v => setStyle(id, set(v / 100))} />
      </Prop>
    );
  };
  return (
    <>
      <Section value="close" title={tr('eyes.close')} sections={sections}>
        <div className="props">
          {made && (
            <Prop id="eyes-shut" label={tr('eyes.preview')} summary={shut === null ? null : `${Math.round(shut * 100)} %`}>
              <Slider id="eyes-shut" label={tr('eyes.preview')} min={0} max={1} step={0.01} value={shut ?? 0} disabled={repairBrush().on} onChange={shutEyes} onDone={() => {}} />
              {shut !== null && !repairBrush().on && <ResetButton label={tr('eyes.preview.stop')} onClick={() => shutEyes(null)} />}
            </Prop>
          )}
          {made?.gaze && LOOKS.map((word, i) => {
            // From -1, to the left or down, to 1; 0 is as the picture looks.
            const at = look ? look[i] * 2 - 1 : 0;
            return (
              <Prop key={word} id={`eyes-look-${i}`} label={tr(word)} summary={look ? `${Math.round(at * 100)} %` : null}>
                <Slider id={`eyes-look-${i}`} label={tr(word)} min={-1} max={1} step={0.01} value={at} onChange={v => lookTo((look ?? [0.5, 0.5]).map((p, j) => (j === i ? (v + 1) / 2 : p)) as [number, number])} onDone={() => {}} />
                {look && <ResetButton label={tr('eyes.preview.stop')} onClick={() => lookTo(null)} />}
              </Prop>
            );
          })}
          {AMOUNTS.map(amount)}
          {!whole && (
            <Prop id="eyes-fill" label={tr('eyes.fill')}>
              <Segmented id="eyes-fill" label={tr('eyes.fill')} value={style.strands ? 'strands' : 'smooth'} onChange={v => setStyle(id, { strands: v === 'strands' })}
                options={[{ value: 'strands', label: tr('eyes.fill.strands') }, { value: 'smooth', label: tr('eyes.fill.smooth') }]} />
            </Prop>
          )}
          {made && (
            <Prop id="eyes-whole" label={tr('eyes.whole')}>
              <Switch id="eyes-whole" checked={whole} disabled={busy || small} onChange={on => void makeLids(id, { whole: on })} />
            </Prop>
          )}
          <Prop id="eyes-gaze" label={tr('eyes.gaze')}>
            <Switch id="eyes-gaze" checked={style.gaze && !whole} disabled={busy || whole} onChange={on => setGaze(id, on)} />
          </Prop>
          {style.gaze && !whole && amount(['reach', 'eyes.reach'])}
        </div>
        <Button size="sm" className="in-section" variant={!made || made.old ? 'primary' : 'secondary'} disabled={busy} onClick={() => void makeLids(id)}>{tr(made ? 'eyes.remake' : 'eyes.make')}</Button>
      </Section>
      {made && !made.whole && <RepairSection layer={layer} sections={sections} />}
    </>
  );
}

function RepairSection({ layer, sections }: { layer: SceneLayer; sections: Sections }) {
  const brush = repairBrush(), made = lidsOf(layer.id), picture = scene()?.assets.find(x => x.id === layer.attributes.source);
  const long = Math.max(picture?.width ?? 1, picture?.height ?? 1, 1);
  return (
    <Section value="repair" title={tr('eyes.repair')} sections={sections}>
      <div className="props">
        <Prop id="repair-on" label={tr('bones.brush')}>
          <Switch id="repair-on" checked={brush.on} onChange={on => setRepairBrush({ on })} />
        </Prop>
        {brush.on && (
          <>
            <Prop id="repair-way" label={tr('eyes.repair.way')}>
              <Segmented id="repair-way" label={tr('eyes.repair.way')} value={brush.clone ? 'clone' : 'color'} onChange={v => setRepairBrush({ clone: v === 'clone' })}
                options={[{ value: 'clone', label: tr('eyes.repair.clone') }, { value: 'color', label: tr('eyes.repair.color') }]} />
            </Prop>
            <Prop id="repair-size" label={tr('area.size')} summary={`${Math.round(brush.size * long * 2)} px`}>
              <Slider id="repair-size" label={tr('area.size')} min={REPAIR_SIZES.least} max={REPAIR_SIZES.most} step={0.0001} proportional value={brush.size} onChange={size => setRepairBrush({ size })} onDone={() => {}} />
              <NumberInput label={tr('area.size')} value={Math.round(brush.size * long * 2)} min={Math.ceil(REPAIR_SIZES.least * long * 2)} max={Math.floor(REPAIR_SIZES.most * long * 2)} step={1} digits={0} unit="px"
                onCommit={v => setRepairBrush({ size: v / long / 2 })} />
            </Prop>
            {(['softness', 'strength'] as const).map(name => (
              <Prop key={name} id={`repair-${name}`} label={tr(`area.${name}`)} summary={`${Math.round(brush[name] * 100)} %`}>
                <Slider id={`repair-${name}`} label={tr(`area.${name}`)} min={name === 'strength' ? 0.05 : 0} max={1} step={0.01} value={brush[name]} onChange={v => setRepairBrush({ [name]: v })} onDone={() => {}} />
                <NumberInput label={tr(`area.${name}`)} value={Math.round(brush[name] * 100)} min={name === 'strength' ? 5 : 0} max={100} step={1} digits={0} unit="%" onCommit={v => setRepairBrush({ [name]: v / 100 })} />
              </Prop>
            ))}
          </>
        )}
      </div>
      <Button size="sm" className="in-section" disabled={!made?.repaired || makingLids()} onClick={() => void makeLids(layer.id, { clear: true })}>{tr('eyes.repair.clear')}</Button>
    </Section>
  );
}
