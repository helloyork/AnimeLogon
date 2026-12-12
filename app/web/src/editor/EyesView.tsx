// The eyes of a layer's picture in the right column while they are framed (eyespointer.ts): each of them, picked by a
// press, with what can be done to it; and which line is which.
import { Menu, MenuItem, MenuList, MenuPopover, MenuTrigger } from '@fluentui/react-components';
import { MoreHorizontal16Regular } from '@fluentui/react-icons';
import { t as tr } from '../i18n';
import { select, useStore } from '../store';
import type { SceneLayer } from '../types';
import { cx, IconButton } from '../ui/controls';
import { EYE_LINES, eyesOf, eyeSide, findAgain, lookingForEyes, pickedEye, pickEye, removeEye, useEyes } from './eyespointer';
import { Head } from './SceneView';
import { layerName } from './scenewords';
import { Section, useSections } from './sections';

export function EyesView({ layer }: { layer: SceneLayer }) {
  useStore();
  useEyes();
  const sections = useSections('eyes', ['list', 'lines']), eyes = eyesOf(layer.id), picked = pickedEye(layer.id), busy = lookingForEyes();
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
        </ul>
      </Section>
    </>
  );
}
