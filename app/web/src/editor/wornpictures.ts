// The pictures ready-made particles wear, drawn here: what the native side keeps is the picture, as it would be
// one the person picked.
const SIDE = 128;

// Blue, green, red and alpha of what is drawn, the colours not weighted by the alpha, as base64.
function pixelsOf(g: CanvasRenderingContext2D) {
  const { data, width, height } = g.getImageData(0, 0, SIDE, SIDE);
  const bytes = new Uint8Array(data.length);
  // Where nothing is drawn there is no colour either; a neighbour's keeps the picture's edge from darkening
  // where it is made smaller.
  for (let i = 0; i < data.length; i += 4) {
    const clear = !data[i + 3];
    bytes[i] = clear ? 226 : data[i + 2];
    bytes[i + 1] = clear ? 200 : data[i + 1];
    bytes[i + 2] = clear ? 255 : data[i];
    bytes[i + 3] = data[i + 3];
  }
  let text = '';
  for (let i = 0; i < bytes.length; i += 8192) text += String.fromCharCode(...bytes.subarray(i, i + 8192));
  return { width, height, bytes: btoa(text) };
}

let petal: ReturnType<typeof pixelsOf> | null = null;
// A cherry petal seen a little from the side: broad and notched at its tip, drawn together at its root.
export function drawPetal() {
  if (petal) return petal;
  const canvas = document.createElement('canvas');
  canvas.width = canvas.height = SIDE;
  const g = canvas.getContext('2d', { willReadFrequently: true })!;
  g.translate(SIDE / 2, SIDE / 2);
  g.scale(0.78, 1);
  const shape = new Path2D('M 0 56 C -20 40 -46 14 -44 -18 C -43 -40 -24 -54 -8 -54 C -4 -54 -2 -48 0 -42 C 3 -48 6 -55 12 -54 C 30 -52 44 -38 44 -16 C 45 14 20 40 0 56 Z');
  const body = g.createLinearGradient(0, -56, 0, 58);
  body.addColorStop(0, '#FFE9F1');
  body.addColorStop(0.55, '#FFC9DC');
  body.addColorStop(1, '#F58FB4');
  g.fillStyle = body;
  g.fill(shape);
  g.clip(shape);
  // Light on one half, the fold down the middle.
  const light = g.createLinearGradient(-44, 0, 44, 0);
  light.addColorStop(0, 'rgba(255, 255, 255, .5)');
  light.addColorStop(0.5, 'rgba(255, 255, 255, 0)');
  light.addColorStop(1, 'rgba(226, 110, 156, .28)');
  g.fillStyle = light;
  g.fillRect(-64, -64, 128, 128);
  g.strokeStyle = 'rgba(226, 110, 156, .35)';
  g.lineWidth = 1.6;
  g.stroke(new Path2D('M 0 54 C 2 24 1 -8 0 -38 M 0 50 C -10 26 -18 4 -22 -24 M 0 50 C 11 26 19 4 23 -24'));
  petal = pixelsOf(g);
  return petal;
}
