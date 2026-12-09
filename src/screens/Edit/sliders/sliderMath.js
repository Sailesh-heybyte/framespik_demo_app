/*
 * Panel merges from desktop v5.0.3 EditSliders.jsx (patch 174, setKey 180,
 * setHsl 231, setRegion 236, parametric 842, gray mixer 901).
 */

export function mergeGrade(source, next) {
  return { strength: 100, whiteBalance: 'custom', profile: 'color', ...source, ...next };
}

export function setKeyPatch(id, amount) {
  return { [id]: amount, preset: '' };
}

export function wbSliderPatch(id, amount) {
  return { [id]: amount, whiteBalance: 'custom', preset: '' };
}

export function hslPatch(hsl, color, channel, amount) {
  return {
    hsl: { ...hsl, [color]: { hue: 0, sat: 0, lum: 0, ...hsl[color], [channel]: amount } },
    preset: '',
  };
}

export function grayMixerPatch(grayMixer, id, amount) {
  return { grayMixer: { ...grayMixer, [id]: amount }, preset: '' };
}

export function gradingPatch(grading, next) {
  return { grading: { blending: 50, balance: 0, ...grading, ...next } };
}

export function parametricPatch(parametric, key, amount) {
  return {
    parametric: { shadowSplit: 25, midtoneSplit: 50, highlightSplit: 75, ...parametric, [key]: amount },
    preset: '',
  };
}

export function sliderAmount(value, min) {
  const number = Number(value);
  if (Number.isFinite(number)) return number;
  return min < 0 ? 0 : min;
}

/** EditSliderControls.jsx:187, the range double-click. */
export function sliderReset(min, max) {
  return min < 0 && max > 0 ? 0 : min;
}

export function sliderFromRatio(ratio, min, max, step) {
  const span = max - min || 1;
  const clamped = Math.max(0, Math.min(1, ratio));
  const raw = min + clamped * span;
  const snapped = min + Math.round((raw - min) / step) * step;
  const next = Math.max(min, Math.min(max, snapped));
  return next === 0 ? 0 : next;
}

export function sliderText(amount) {
  return String(Math.round(amount));
}

/** CSS hsl() as rgb(), for the grading saturation track (EditSliders.jsx:459). */
export function cssHsl(hue, satPercent, ligPercent) {
  const h = ((hue % 360) + 360) % 360;
  const s = satPercent / 100;
  const l = ligPercent / 100;
  const a = s * Math.min(l, 1 - l);
  const tone = n => {
    const k = (n + h / 30) % 12;
    const color = l - a * Math.max(Math.min(k - 3, 9 - k, 1), -1);
    return Math.round(255 * color)
      .toString(16)
      .padStart(2, '0');
  };
  return `#${tone(0)}${tone(8)}${tone(4)}`;
}

function splitStops(body) {
  const parts = [];
  let current = '';
  let depth = 0;
  for (const ch of body) {
    if (ch === '(') depth += 1;
    if (ch === ')') depth -= 1;
    if (ch === ',' && depth === 0) {
      parts.push(current);
      current = '';
    } else current += ch;
  }
  if (current.trim()) parts.push(current);
  return parts;
}

function parseStop(part) {
  const trimmed = part.trim();
  if (!trimmed || trimmed.endsWith('deg')) return null;
  const percent = trimmed.match(/^(.*)\s+(\d+(?:\.\d+)?)%$/);
  if (percent) return { color: percent[1].trim(), offset: parseFloat(percent[2]) / 100 };
  return { color: trimmed, offset: null };
}

/** Turns a desktop `linear-gradient(90deg, ...)` track into offset stops. */
export function gradientStops(track) {
  if (!track) return null;
  const open = track.indexOf('(');
  const close = track.lastIndexOf(')');
  const body = open >= 0 && close > open ? track.slice(open + 1, close) : track;
  const colors = [];
  for (const part of splitStops(body)) {
    const stop = parseStop(part);
    if (stop) colors.push(stop);
  }
  if (!colors.length) return null;
  const anyOffset = colors.some(stop => stop.offset != null);
  if (!anyOffset) {
    colors.forEach((stop, index) => {
      stop.offset = colors.length === 1 ? 0 : index / (colors.length - 1);
    });
    return colors;
  }
  colors.forEach((stop, index) => {
    if (stop.offset != null) return;
    if (index === 0) stop.offset = 0;
    else if (index === colors.length - 1) stop.offset = 1;
  });
  return colors;
}
