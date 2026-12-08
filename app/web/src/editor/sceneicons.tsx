// The pictures beside the names of layers, effects and particles.
import type { ReactElement } from 'react';
import {
  ArrowBounce16Regular,
  ArrowRight16Regular,
  Blur16Regular,
  Camera16Regular,
  CircleMultipleConcentric16Regular,
  Cloud16Regular,
  Color16Regular,
  Drop16Regular,
  Filter16Regular,
  Fire16Regular,
  Flash16Regular,
  Flow16Regular,
  Folder16Regular,
  GridDots16Regular,
  Image16Regular,
  LeafOne16Regular,
  LeafThree16Regular,
  LightbulbFilament16Regular,
  PaintBucket16Regular,
  Person16Regular,
  ShapeIntersect16Regular,
  SineWaveDots16Regular,
  Sparkle16Regular,
  Star16Regular,
  StarEmphasis16Regular,
  Water16Regular,
  WeatherHumidity16Regular,
  WeatherSunny16Regular,
} from '@fluentui/react-icons';
import { ORIGIN } from '../native';
import type { SceneLayer } from '../types';
import { scene } from './scene';

const EFFECTS: Record<string, ReactElement> = {
  hair: <LeafOne16Regular />,
  water: <Water16Regular />,
  breathing: <Person16Regular />,
  clouds: <Cloud16Regular />,
  bend: <LeafOne16Regular />,
  breathe: <Person16Regular />,
  wave: <SineWaveDots16Regular />,
  rings: <CircleMultipleConcentric16Regular />,
  flow: <Flow16Regular />,
  pan: <ArrowRight16Regular />,
  jitter: <ArrowBounce16Regular />,
  glow: <LightbulbFilament16Regular />,
  rays: <WeatherSunny16Regular />,
  sheen: <StarEmphasis16Regular />,
  flicker: <Flash16Regular />,
  grade: <Color16Regular />,
  tint: <Filter16Regular />,
  blur: <Blur16Regular />,
  haze: <Fire16Regular />,
  split: <ShapeIntersect16Regular />,
  grain: <GridDots16Regular />,
};
// By what it was added as (ready.ts), or its type.
export const effectIcon = (as: string, type = as) => EFFECTS[as] ?? EFFECTS[type] ?? <SineWaveDots16Regular />;

const PARTICLES: Record<string, ReactElement> = {
  petals: <LeafThree16Regular />,
  snow: <GridDots16Regular />,
  rain: <Drop16Regular />,
  fireflies: <Sparkle16Regular />,
  stars: <Star16Regular />,
  dust: <WeatherHumidity16Regular />,
};
export const particleIcon = (preset: string) => PARTICLES[preset] ?? <Sparkle16Regular />;
export const cameraIcon = <Camera16Regular />;
export const pictureIcon = <Image16Regular />;
export const fillIcon = <PaintBucket16Regular />;

// A layer as the list shows it: its picture small, a fill's colour, or what it is.
export function LayerPicture({ layer }: { layer: SceneLayer }) {
  const a = layer.attributes;
  if (layer.kind === 'layer') {
    const pixels = scene()?.assets.find(x => x.id === a.source)?.pixels;
    return pixels ? <img src={`${ORIGIN}pixels/${pixels}.png`} alt="" draggable={false} /> : pictureIcon;
  }
  if (layer.kind === 'fill') {
    const plain = a.color?.startsWith('#') ? a.color : '#000';
    const stops = a.colors?.startsWith('#') ? (a.colors.includes(',') ? a.colors : `${a.colors}, ${a.colors}`) : '';
    return <span className="swatch" style={{ background: stops ? `linear-gradient(${a.gradient === 'horizontal' ? 'to right' : 'to bottom'}, ${stops})` : plain }} />;
  }
  return layer.kind === 'group' ? <Folder16Regular /> : particleIcon(a.preset ?? '');
}
