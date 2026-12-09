/*
 * Tone-curve maths from desktop v5.0.3 editSliders/editCurve.js and the
 * pointer handling in EditSliderControls.jsx CurveBoard (269-335).
 */
import { CURVE_PAD, clamp01 } from '../../../edit/desktopEditRules';

export const CURVE_CHANNELS = [
  { id: 'luma', label: 'RGB' },
  { id: 'red', label: 'Red' },
  { id: 'green', label: 'Green' },
  { id: 'blue', label: 'Blue' },
];

export const PARAMETRIC_ROWS = [
  ['Highlights', 'highlights'],
  ['Lights', 'lights'],
  ['Darks', 'darks'],
  ['Shadows', 'shadows'],
];

export function curveOf(grade, channel) {
  const stored = grade.curves?.[channel];
  return Array.isArray(stored) && stored.length > 1
    ? stored
    : [
        [0, 0],
        [1, 1],
      ];
}

export function curveX(amount) {
  return CURVE_PAD + amount * (100 - CURVE_PAD * 2);
}

export function curveY(amount) {
  return CURVE_PAD + (1 - amount) * (100 - CURVE_PAD * 2);
}

/** EditSliders.jsx:867. */
export function curveStroke(channel) {
  if (channel === 'red') return '#e24a4a';
  if (channel === 'green') return '#3ecf62';
  if (channel === 'blue') return '#4a78e8';
  return '#121212';
}

export function curveSpline(points) {
  if (!points.length) return '';
  const pts = points.map(([x, y]) => [curveX(x), curveY(y)]);
  if (pts.length === 1) return `M${pts[0][0].toFixed(2)} ${pts[0][1].toFixed(2)}`;
  if (pts.length === 2) {
    return `M${pts[0][0].toFixed(2)} ${pts[0][1].toFixed(2)} L${pts[1][0].toFixed(2)} ${pts[1][1].toFixed(2)}`;
  }
  let d = `M${pts[0][0].toFixed(2)} ${pts[0][1].toFixed(2)}`;
  for (let index = 0; index < pts.length - 1; index += 1) {
    const p0 = pts[Math.max(0, index - 1)];
    const p1 = pts[index];
    const p2 = pts[index + 1];
    const p3 = pts[Math.min(pts.length - 1, index + 2)];
    const c1x = p1[0] + (p2[0] - p0[0]) / 6;
    const c1y = p1[1] + (p2[1] - p0[1]) / 6;
    const c2x = p2[0] - (p3[0] - p1[0]) / 6;
    const c2y = p2[1] - (p3[1] - p1[1]) / 6;
    d += ` C${c1x.toFixed(2)} ${c1y.toFixed(2)}, ${c2x.toFixed(2)} ${c2y.toFixed(2)}, ${p2[0].toFixed(2)} ${p2[1].toFixed(2)}`;
  }
  return d;
}

export function curvePointer(across, up) {
  const span = 1 - (CURVE_PAD * 2) / 100;
  const origin = CURVE_PAD / 100;
  return [clamp01((across - origin) / span), clamp01((up - origin) / span)];
}

export function placeCurvePoint(list, index, x, y) {
  return list.map((point, atIndex) => {
    if (atIndex !== index) return point;
    if (atIndex === 0) return [0, y];
    if (atIndex === list.length - 1) return [1, y];
    const left = list[atIndex - 1][0] + 0.02;
    const right = list[atIndex + 1][0] - 0.02;
    return [Math.max(left, Math.min(right, x)), y];
  });
}

/** CurveBoard begin(): grab a point within 0.08, or insert one. */
export function beginCurve(sorted, x, y) {
  let list = sorted.map(point => [...point]);
  let index = -1;
  let nearest = 0.08;
  list.forEach((point, atIndex) => {
    const distance = Math.hypot(point[0] - x, point[1] - y);
    if (distance < nearest) {
      nearest = distance;
      index = atIndex;
    }
  });
  if (index < 0) {
    const added = [x, y];
    list = [...list, added].sort((a, b) => a[0] - b[0]);
    index = list.indexOf(added);
  }
  list = placeCurvePoint(list, index, x, y);
  return { list, index };
}
