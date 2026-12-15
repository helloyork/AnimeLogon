// The outline of a layer on the stage, while the list of them points at it or has it selected: its shape
// laid where the wallpaper is, and of that only the edge, white with a dark line outside it, so that it shows
// on any picture.
import { useId } from 'react';
import { place } from '../focus';
import { ORIGIN } from '../native';
import { useStore } from '../store';
import type { ThemeLayer } from '../types';

export function LayerMark({ layer, width, height }: { layer: ThemeLayer; width: number; height: number }) {
  const t = useStore().open!, wp = t.wallpaper;
  const id = 'edge' + useId().replace(/[^a-zA-Z0-9]/g, '');
  // A web page's shape has the display's proportions, as the page has.
  // One of a scene's has no shape that stays.
  if (!layer.picture) return null;
  const at = place(wp.width, wp.height, width, height, t.fit, t.focus) ?? { left: 0, top: 0, width, height };
  const px = Math.min(1080, Math.max(96, Math.round(at.height * (window.devicePixelRatio || 1))));
  return (
    <div className="layer-mark" aria-hidden="true">
      <svg width="0" height="0">
        <filter id={id} x="0" y="0" width="100%" height="100%" colorInterpolationFilters="sRGB">
          {/* The shape with its soft edge made hard, then the rings one and two pixels outside it. */}
          <feComponentTransfer in="SourceAlpha" result="solid"><feFuncA type="linear" slope="4" intercept="-1.5" /></feComponentTransfer>
          <feMorphology in="solid" operator="dilate" radius="1" result="near" />
          <feMorphology in="solid" operator="dilate" radius="2" result="far" />
          <feFlood floodColor="#fff" result="white" />
          <feFlood floodColor="#000" floodOpacity=".5" result="dark" />
          <feComposite in="dark" in2="far" operator="in" result="darkFar" />
          <feComposite in="white" in2="near" operator="in" result="whiteNear" />
          <feMerge result="both"><feMergeNode in="darkFar" /><feMergeNode in="whiteNear" /></feMerge>
          <feComposite in="both" in2="solid" operator="out" />
        </filter>
      </svg>
      <img src={`${ORIGIN}${layer.picture}?h=${px}`} alt="" draggable={false} style={{ ...at, filter: `url(#${id})` }} />
    </div>
  );
}
