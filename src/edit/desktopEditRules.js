/*
 * The desktop's edit-panel rules, copied from Framespik desktop v5.0.3 so the phone sends
 * exactly what the desktop sends for the same sliders. Generated, declaration by declaration, by
 * engine-tests/extract_edit_rules.js from resources/react/src/screens/Addons/Tools/photoCulling/
 * (constants.js, helpers.js, editCopy.js, editSliders/editSlidersConfig.js). Do not edit by hand:
 * engine-tests/compare_edit_rules.js checks this copy against the desktop's own files.
 */

export const COLOR_STRENGTHS = [
  { id: 'H', label: 'High', engine: 'high', note: 'Full white balance and levels fix' },
  { id: 'M', label: 'Medium', engine: 'medium', note: 'Natural fix that keeps the mood' },
  { id: 'L', label: 'Low', engine: 'low', note: 'Gentle nudge toward neutral' },
];

export const EDIT_PROFILES = [
  { id: 'color', label: 'Color' },
  { id: 'standard', label: 'Standard' },
  { id: 'neutral', label: 'Neutral' },
  { id: 'portrait', label: 'Portrait' },
  { id: 'vivid', label: 'Vivid' },
  { id: 'landscape', label: 'Landscape' },
  { id: 'monochrome', label: 'Monochrome' },
];

/**
 * Added on top of the sliders while the profile eye is on. Adobe Raw looks
 * (Adobe Color, Vivid, …) move no slider: the server develops a raw file
 * through the real look (`base=` in the develop payload).
 */
export const EDIT_PROFILE_BIAS = {
  monochrome: { saturation: -100, contrast: 16 },
};

/** Raw looks a raw file can start from; anything else starts from the camera's rendering, like its JPEG. */
export const EDIT_BASE_PROFILES = [
  'color',
  'adobe-color',
  'standard',
  'adobe-standard',
  'embedded',
  'neutral',
  'portrait',
  'vivid',
  'landscape',
];

export const EDIT_LIGHT = [
  { id: 'exposure', label: 'Exposure' },
  { id: 'contrast', label: 'Contrast' },
  { id: 'highlights', label: 'Highlights' },
  { id: 'shadows', label: 'Shadows' },
  { id: 'whites', label: 'Whites' },
  { id: 'blacks', label: 'Blacks' },
];

export const EDIT_PRESENCE = [
  { id: 'texture', label: 'Texture' },
  { id: 'clarity', label: 'Clarity' },
  { id: 'dehaze', label: 'Dehaze' },
  { id: 'vibrance', label: 'Vibrance' },
  { id: 'saturation', label: 'Saturation' },
];

export const EDIT_WB_SLIDERS = [
  { id: 'warmth', label: 'Temperature', track: 'temp' },
  { id: 'tint', label: 'Tint', track: 'tint' },
];

export const EDIT_CARRIED = ['fade', 'vignette', 'grain', 'highlightTone', 'shadowTone'];

// Lightroom's crop presets. `value` is width / height in pixels; null is free.
export const CROP_ASPECTS = [
  { id: 'original', label: 'Original', value: 'original' },
  { id: 'free', label: 'Free', value: null },
  { id: '1:1', label: '1 : 1', value: 1 },
  { id: '4:5', label: '4 : 5 / 8 : 10', value: 5 / 4 },
  { id: '5:7', label: '5 : 7', value: 7 / 5 },
  { id: '2:3', label: '2 : 3 / 4 : 6', value: 3 / 2 },
  { id: '16:9', label: '16 : 9', value: 16 / 9 },
];

// Hue centres of the eight HSL bands, the same table grade.py uses.
export const HSL_CENTERS = {
  red: 0,
  orange: 30,
  yellow: 60,
  green: 120,
  aqua: 180,
  blue: 240,
  purple: 275,
  magenta: 315,
};

export const EDIT_GROUP_KEYS = {
  wbOn: EDIT_WB_SLIDERS.map((row) => row.id),
  lightOn: EDIT_LIGHT.map((row) => row.id),
  presenceOn: EDIT_PRESENCE.map((row) => row.id),
};

export const PORTRAIT_GROUPS = [
  { id: 'spots', label: 'Face Spots' },
  { id: 'faceEnhance', label: 'Face Enhance' },
  { id: 'eyes', label: 'Eyes' },
  { id: 'teeth', label: 'Teeth' },
  { id: 'neck', label: 'Neck Enhance' },
];

/** Every control here is a real region the engine can reach from the face box. */
export const PORTRAIT_CONTROLS = [
  {
    id: 'blemishes',
    group: 'spots',
    label: 'Blemishes',
    hint: 'Replaces small dark or red specks with the skin around them',
  },
  {
    id: 'faceSmoothen',
    group: 'faceEnhance',
    label: 'Smoothen',
    hint: 'Evens skin texture while keeping edges crisp',
  },
  { id: 'faceBrighten', group: 'faceEnhance', label: 'Brighten', hint: 'Lifts the whole face' },
  {
    id: 'removeShine',
    group: 'faceEnhance',
    label: 'Remove Shine',
    hint: 'Calms bright colourless hot spots on skin',
  },
  {
    id: 'eyeBrighten',
    group: 'eyes',
    label: 'Eye Brighten',
    hint: 'Opens up the whites without touching the iris colour',
  },
  {
    id: 'eyeBags',
    group: 'eyes',
    label: 'Eye Bags',
    hint: 'Lifts only what sits darker than the face under each eye',
  },
  { id: 'teethBrighten', group: 'teeth', label: 'Brighten', hint: 'Lightens the teeth' },
  { id: 'teethWhiten', group: 'teeth', label: 'Whiten', hint: 'Pulls yellow out of the teeth' },
  { id: 'neckBrighten', group: 'neck', label: 'Brighten', hint: 'Matches the neck to the face' },
  { id: 'neckSmoothen', group: 'neck', label: 'Smoothen', hint: 'Evens the skin below the jaw' },
];

/**
 * Copy and paste of edits between photos, like Lightroom's Copy / Paste Settings.
 *
 * Framing belongs to each photo, so crop and orientation stay with the photo pasted onto.
 * An edit that is still a preset pastes as that preset, resolved for each photo: a raw gets
 * the preset's Kelvin as its own warmth, and a JPEG keeps its white balance.
 */

export const SLIDER_KEYS = [
  'warmth',
  'tint',
  'exposure',
  'contrast',
  'highlights',
  'shadows',
  'whites',
  'blacks',
  'texture',
  'clarity',
  'dehaze',
  'vibrance',
  'saturation',
  'fade',
  'vignette',
  'grain',
  'highlightTone',
  'shadowTone',
];

export const BASE_GRADE = { strength: 100, whiteBalance: 'custom', profile: 'color' };

const OWN_FRAMING = ['crop', 'cropOn', 'orientation'];

// Auto's notes describe the photo it read, not the photo the edit lands on.
const NOT_COPIED = [...OWN_FRAMING, 'showMasks', 'autoStyle', 'autoSeen', 'autoScene'];

export function sliderZeros() {
  return Object.fromEntries(SLIDER_KEYS.map((key) => [key, 0]));
}

/** What a preset clears before its own values land, so nothing of the old edit shows through. */
export function presetBase() {
  return {
    ...sliderZeros(),
    hsl: {},
    curves: { channel: 'luma' },
    grading: { blending: 50, balance: 0 },
    parametric: {},
    grayMixer: {},
    masks: [],
    maskAmount: 100,
    whiteBalance: 'asShot',
    profile: 'color',
    autoStyle: '',
    autoScene: '',
  };
}

export function copyEdit(grade) {
  const copied = { ...BASE_GRADE, ...(grade || {}) };
  NOT_COPIED.forEach((key) => {
    delete copied[key];
  });
  return copied;
}

function framingOf(target) {
  return Object.fromEntries(OWN_FRAMING.filter((key) => target && key in target).map((key) => [key, target[key]]));
}

/** The copied edit in place of the target's own, keeping the target's framing. */
export function pastedEdit(target, copied) {
  return { ...BASE_GRADE, ...copied, ...framingOf(target) };
}

/** The target with `presetId` applied, from the values the preset resolved to on that photo. */
export function presetEdit(target, values, presetId) {
  return { ...BASE_GRADE, ...(target || {}), ...presetBase(), ...(values || {}), preset: presetId };
}

/**
 * Edit panel configuration: HSL colours, curve channels, colour-grade regions, preset
 * group names, mask slider rows and other fixed values used by EditSliders.
 */
export const AUTO_FAILED = "Auto couldn't finish on this photo. Try again.";

export const OPEN_AT_START = [
  'histogram',
  'presets',
  'profile',
  'whiteBalance',
  'light',
];

export const HSL_COLORS = [
  { id: 'red', label: 'Red', hue: '#e23b86, #f0a04a', sat: '#9a9aa0, #e23b4a' },
  {
    id: 'orange',
    label: 'Orange',
    hue: '#e23b3b, #e6d04a',
    sat: '#9a9aa0, #e07a2a',
  },
  {
    id: 'yellow',
    label: 'Yellow',
    hue: '#e6a03a, #7ed24a',
    sat: '#9a9aa0, #d6c43a',
  },
  {
    id: 'green',
    label: 'Green',
    hue: '#d6e24a, #3ad2c4',
    sat: '#9a9aa0, #3aaa4a',
  },
  {
    id: 'aqua',
    label: 'Aqua',
    hue: '#3ad24a, #3a6ad2',
    sat: '#9a9aa0, #2aabb8',
  },
  {
    id: 'blue',
    label: 'Blue',
    hue: '#3ad2a4, #6a3ad2',
    sat: '#9a9aa0, #3a62d2',
  },
  {
    id: 'purple',
    label: 'Purple',
    hue: '#3a6ad2, #e23b86',
    sat: '#9a9aa0, #8a3ad2',
  },
  {
    id: 'magenta',
    label: 'Magenta',
    hue: '#6a3ad2, #e23b3b',
    sat: '#9a9aa0, #d23a8a',
  },
];

export const GRADE_REGIONS = [
  { id: 'shadows', label: 'Shadows' },
  { id: 'midtones', label: 'Midtones' },
  { id: 'highlights', label: 'Highlights' },
  { id: 'global', label: 'Global' },
];

export const RAINBOW =
  '#e23b3b, #e6c43a, #3aaa4a, #2aabb8, #3a62d2, #8a3ad2, #e23b3b';

export const PRESET_USER_GROUP_NAMES = new Set(['Your presets', 'My imports']);

export const CURVE_PAD = 7;

// Each mask's sliders, in Lightroom's order. Rows starting with '—' are headings.
// Hue, the colour swatch, Moiré and Defringe are left out until the renderer draws them and their
// XMP scale is confirmed from Lightroom's own files.
export const MASK_SLIDER_ROWS = [
  ['warmth', 'Temp'],
  ['tint', 'Tint'],
  ['—light', 'Light'],
  ['contrast', 'Contrast'],
  ['highlights', 'Highlights'],
  ['shadows', 'Shadows'],
  ['whites', 'Whites'],
  ['blacks', 'Blacks'],
  ['—presence', 'Presence'],
  ['texture', 'Texture'],
  ['clarity', 'Clarity'],
  ['dehaze', 'Dehaze'],
  ['saturation', 'Saturation'],
  ['—detail', 'Detail'],
  ['sharpness', 'Sharpness'],
  ['noise', 'Noise', 0],
];

export function lookLabel(item) {
  return item?.name || item?.label || '';
}

export function flattenGroups(groups) {
  return (groups || []).flatMap((group) =>
    (group.items || []).map((item) => ({
      ...item,
      group: group.group || item.group || '',
    }))
  );
}

export function orderPresetGroups(groups) {
  const list = Array.isArray(groups)
    ? groups.map((group) => ({
        ...group,
        items: Array.isArray(group.items) ? group.items : [],
      }))
    : [];
  const user = [];
  const rest = [];
  list.forEach((group) => {
    if (PRESET_USER_GROUP_NAMES.has(group.group)) user.push(group);
    else rest.push(group);
  });
  const head = user.filter((group) => (group.items || []).length);
  return [...head, ...rest];
}

export function clamp01(value) {
  return Math.max(0, Math.min(1, value));
}

export function formatExposure(value) {
  return (Number(value || 0) / 20).toFixed(2);
}

export function formatFixed(value, digits) {
  return Number(value || 0).toFixed(digits);
}

export function formatIso(value) {
  const amount = Number(value);
  if (!Number.isFinite(amount) || amount <= 0) return '—';
  return `ISO ${Math.round(amount)}`;
}

export function formatFocal(value) {
  const amount = Number(value);
  if (!Number.isFinite(amount) || amount <= 0) return '—';
  return `${Math.round(amount)} mm`;
}

export function formatAperture(value) {
  const amount = Number(value);
  if (!Number.isFinite(amount) || amount <= 0) return '—';
  const text =
    amount >= 10
      ? String(Math.round(amount))
      : String(Math.round(amount * 10) / 10);
  return `f/${text}`;
}

export function formatShutter(value) {
  const amount = Number(value);
  if (!Number.isFinite(amount) || amount <= 0) return '—';
  if (amount >= 1) return `${Math.round(amount * 10) / 10} sec`;
  return `1/${Math.max(1, Math.round(1 / amount))} sec`;
}

function clampGrade(value) {
  return Math.max(-100, Math.min(100, Math.round(Number(value) || 0)));
}

const HSL_NAMES = ['red', 'orange', 'yellow', 'green', 'aqua', 'blue', 'purple', 'magenta'];

function developNumber(value, fallback = 0) {
  const amount = Number(value);
  return Number.isFinite(amount) ? Math.round(amount) : fallback;
}

export function colorEngineStrength(strengthId) {
  return COLOR_STRENGTHS.find((row) => row.id === strengthId)?.engine || 'medium';
}

/**
 * Slider positions stay in the panel state. The engine receives them with the
 * colour profile added on, and with any group whose eye is closed left out.
 */
export function engineGrade(grade) {
  const source = grade || {};
  const out = { strength: clampGrade(source.strength ?? 100) };
  if (out.strength < 0) out.strength = 0;
  const add = (key, value) => {
    out[key] = clampGrade((out[key] || 0) + value);
  };
  if (source.profileOn !== false) {
    for (const [key, value] of Object.entries(EDIT_PROFILE_BIAS[source.profile] || {})) {
      add(key, value);
    }
  }
  for (const [flag, keys] of Object.entries(EDIT_GROUP_KEYS)) {
    if (source[flag] === false) continue;
    for (const key of keys) if (source[key]) add(key, source[key]);
  }
  for (const key of EDIT_CARRIED) {
    if (key === 'vignette' || key === 'grain') continue;
    if (source[key]) add(key, source[key]);
  }
  if (source.effectsOn !== false) {
    if (source.vignette) add('vignette', source.vignette);
    if (source.grain > 0) add('grain', source.grain);
  }
  return out;
}

/**
 * Groups whose amount is not one -100..100 slider: HSL, colour wheels,
 * sharpening, calibration, vignette shape, grain size, lens toggles.
 * A closed eye leaves that group out, so the photo follows the switch.
 */
export function developPayload(grade, options = {}) {
  const source = grade || {};
  const parts = [];
  const profile = String(source.profile || 'color').trim();
  const creative = source.profileOn !== false && /^[0-9A-F]{32}$/.test(profile);
  const base = source.profileOn !== false && EDIT_BASE_PROFILES.includes(profile) ? profile : 'color';
  parts.push(`base=${base}`);
  if (creative) {
    const amount =
      source.profileAmount != null
        ? Math.max(0, Math.min(200, Math.round(Number(source.profileAmount) || 100)))
        : 100;
    parts.push(`look=${profile}:${amount}`);
  }
  const mono =
    source.profileOn !== false && (profile === 'monochrome' || source.monochrome === true);
  if (mono) {
    const mixer = source.grayMixer && typeof source.grayMixer === 'object' ? source.grayMixer : {};
    parts.push(`mono=${HSL_NAMES.map((name) => developNumber(mixer[name])).join(',')}`);
  }
  if (source.curvesOn !== false && source.parametric && typeof source.parametric === 'object') {
    const parametric = source.parametric;
    const values = [
      developNumber(parametric.shadows),
      developNumber(parametric.darks),
      developNumber(parametric.lights),
      developNumber(parametric.highlights),
      parametric.shadowSplit != null ? developNumber(parametric.shadowSplit, 25) : 25,
      parametric.midtoneSplit != null ? developNumber(parametric.midtoneSplit, 50) : 50,
      parametric.highlightSplit != null ? developNumber(parametric.highlightSplit, 75) : 75,
    ];
    if (values[0] || values[1] || values[2] || values[3]) {
      parts.push(`para=${values.join(',')}`);
    }
  }
  const orientation = source.orientation && typeof source.orientation === 'object' ? source.orientation : {};
  const rotate = ((Math.round(Number(orientation.rotate || 0) / 90) * 90) % 360 + 360) % 360;
  const flip = orientation.flip ? 1 : 0;
  if (rotate || flip) parts.push(`orient=${rotate},${flip}`);
  const masks = masksPayload(source);
  if (masks) parts.push(masks);
  parts.push(...extraParts(source));
  if (source.hslOn !== false && !mono) {
    const rows = [];
    for (const id of HSL_NAMES) {
      const row = source.hsl?.[id] || {};
      const hue = developNumber(row.hue);
      const sat = developNumber(row.saturation ?? row.sat);
      const lum = developNumber(row.luminance ?? row.lum);
      if (hue || sat || lum) rows.push(`${id}:${hue},${sat},${lum}`);
    }
    if (rows.length) parts.push(`hsl=${rows.join(';')}`);
  }
  if (source.gradingOn !== false) {
    const grading = source.grading || {};
    const rows = [];
    for (const id of ['shadows', 'midtones', 'highlights', 'global']) {
      const row = grading[id] || {};
      if (row.on === false) continue;
      const hue = developNumber(row.hue);
      const sat = developNumber(row.sat);
      const lum = developNumber(row.lum);
      if (hue || sat || lum) rows.push(`${id}:${hue},${sat},${lum}`);
    }
    if (rows.length) {
      parts.push(
        `grade=${rows.join(';')};blend:${developNumber(grading.blending ?? 50)};balance:${developNumber(grading.balance)}`
      );
    }
  }
  if (source.detailOn !== false && (source.sharpen || source.noiseLuma || source.noiseColor)) {
    const radius = Math.round(Number(source.sharpenRadius ?? 1) * 10);
    parts.push(
      `detail=${developNumber(source.sharpen)},${radius},${developNumber(source.sharpenDetail ?? 25)},${developNumber(source.sharpenMask)},${developNumber(source.noiseLuma)},${developNumber(source.noiseColor)}`
    );
  }
  if (source.calibrationOn !== false) {
    const values = [
      'calShadowTint',
      'calRedHue',
      'calRedSat',
      'calGreenHue',
      'calGreenSat',
      'calBlueHue',
      'calBlueSat',
    ].map((key) => developNumber(source[key]));
    if (values.some(Boolean)) parts.push(`cal=${values.join(',')}`);
  }
  if (source.effectsOn !== false && (source.vignette || source.grain > 0)) {
    parts.push(
      `fx=${developNumber(source.vignetteMid ?? 50)},${developNumber(source.vignetteRound)},${developNumber(source.vignetteFeather ?? 50)},${developNumber(source.vignetteHighlights)},${developNumber(source.grainSize ?? 25)},${developNumber(source.grainRough ?? 50)}`
    );
  }
  if (source.lensOn !== false && (source.lensCa || source.lensProfile)) {
    parts.push(`lens=${source.lensCa ? 1 : 0},${source.lensProfile ? 1 : 0}`);
  }
  // The stage shows the whole frame with the crop drawn over it, so previews
  // leave the crop out; the export cuts the file.
  if (options.withCrop !== false) {
    const crop = cropPayload(source);
    if (crop) parts.push(crop);
  }
  return parts.join('|');
}

// Same order as panel.py MASK_ADJUST: the first six, then the rest of Lightroom's mask sliders.
const MASK_SLIDERS = [
  'saturation', 'warmth', 'tint', 'contrast', 'shadows', 'highlights',
  'whites', 'blacks', 'texture', 'clarity', 'dehaze', 'sharpness', 'noise',
];

/**
 * Local masks for the engine:
 * `masks=<amount>;kind,a,b,c,d,feather,inverted,exposure,<MASK_SLIDERS in order>;...`
 * kind 0 is a radial ellipse (left, top, right, bottom), kind 1 a linear gradient (zero x, zero y,
 * full x, full y), kind 2 the person, kind 3 a scene-map region (region id, then the same four
 * coordinates as its fallback shape). All in thousandths of the whole photo; exposure is
 * hundredths of a stop. The same encoding as panel.py masks_part, so the preview and the export agree.
 */
export function masksPayload(grade) {
  const source = grade || {};
  if (source.masksOn === false || !Array.isArray(source.masks)) return '';
  const amount = Math.max(0, Math.min(200, Math.round(Number(source.maskAmount ?? 100))));
  if (!amount) return '';
  const span = (value, fallback) => {
    const number = Number(value);
    return Math.round(Math.max(-0.5, Math.min(1.5, Number.isFinite(number) && value != null ? number : fallback)) * 1000);
  };
  const whole = (value, low, high) => Math.max(low, Math.min(high, Math.round(Number(value) || 0)));
  const rows = [];
  for (const row of source.masks.slice(0, 8)) {
    if (!row || typeof row !== 'object' || row.on === false) continue;
    const region = typeof row.kind === 'string' && row.kind.startsWith('region:') ? row.kind.slice(7) : '';
    const regionId = { sky: 1, foliage: 2, clothes: 3, whites: 4, other: 5 }[region] || 0;
    const linear = row.kind === 'linear' || region === 'sky';
    const box = linear
      ? [span(row.zeroX, 0.5), span(row.zeroY, 0), span(row.fullX, 0.5), span(row.fullY, 1)]
      : [span(row.left, 0), span(row.top, 0), span(row.right, 1), span(row.bottom, 1)];
    if (!region && (linear ? box[0] === box[2] && box[1] === box[3] : box[2] - box[0] < 20 || box[3] - box[1] < 20)) continue;
    const exposure = Math.round(Math.max(-4, Math.min(4, Number(row.exposure) || 0)) * 100);
    const sliders = MASK_SLIDERS.map((key) => whole(row[key], -100, 100));
    if (!exposure && !sliders.some(Boolean)) continue;
    const kind = regionId ? 3 : linear ? 1 : row.kind === 'subject' ? 2 : 0;
    const head = regionId ? [kind, regionId, ...box] : [kind, ...box];
    rows.push(
      [...head, whole(row.feather ?? 60, 0, 100), row.inverted ? 1 : 0, exposure, ...sliders].join(',')
    );
  }
  return rows.length ? `masks=${amount};${rows.join(';')}` : '';
}

function sliderOr(value, fallback, low, high) {
  if (value == null) return fallback;
  return Math.max(low, Math.min(high, Math.round(Number(value) || 0)));
}

/** Noise reduction shape, manual lens corrections and Transform: the same strings panel.py builds. */
function extraParts(source) {
  const parts = [];
  if (source.detailOn !== false && (source.noiseLuma || source.noiseColor)) {
    const values = [
      sliderOr(source.noiseLumaDetail, 50, 0, 100),
      sliderOr(source.noiseLumaContrast, 0, 0, 100),
      sliderOr(source.noiseColorDetail, 50, 0, 100),
      sliderOr(source.noiseColorSmooth, 50, 0, 100),
    ];
    if (values.join(',') !== '50,0,50,50') parts.push(`nr=${values.join(',')}`);
  }
  if (source.lensOn !== false) {
    const values = [
      sliderOr(source.lensVignette, 0, -100, 100),
      sliderOr(source.lensVignetteMid, 50, 0, 100),
      sliderOr(source.defringePurple, 0, 0, 20),
      sliderOr(source.defringeGreen, 0, 0, 20),
    ];
    if (values[0] || values[2] || values[3]) parts.push(`lensfx=${values.join(',')}`);
  }
  if (source.transformOn !== false) {
    const rotate = Math.round(Math.max(-10, Math.min(10, Number(source.perspRotate) || 0)) * 10);
    const values = [
      sliderOr(source.perspVertical, 0, -100, 100),
      sliderOr(source.perspHorizontal, 0, -100, 100),
      rotate,
      sliderOr(source.perspAspect, 0, -100, 100),
      sliderOr(source.perspScale, 100, 50, 150),
      sliderOr(source.perspX, 0, -100, 100),
      sliderOr(source.perspY, 0, -100, 100),
    ];
    if (values.join(',') !== '0,0,0,0,100,0,0') parts.push(`persp=${values.join(',')}`);
  }
  return parts;
}

function cropNumber(value, fallback) {
  const amount = Number(value);
  return Number.isFinite(amount) ? amount : fallback;
}

/** The crop rect clamped to the frame, with the straighten angle in degrees. */
export function cropOf(grade) {
  const crop = grade?.crop && typeof grade.crop === 'object' ? grade.crop : {};
  const left = Math.max(0, Math.min(1, cropNumber(crop.left, 0)));
  const top = Math.max(0, Math.min(1, cropNumber(crop.top, 0)));
  const right = Math.max(left, Math.min(1, cropNumber(crop.right, 1)));
  const bottom = Math.max(top, Math.min(1, cropNumber(crop.bottom, 1)));
  const angle = Math.max(-45, Math.min(45, cropNumber(crop.angle, 0)));
  return { left, top, right, bottom, angle, aspect: crop.aspect || 'original' };
}

export function cropIsWhole(crop) {
  return crop.left === 0 && crop.top === 0 && crop.right === 1 && crop.bottom === 1 && !crop.angle;
}

export function cropPayload(grade) {
  if (!grade || grade.cropOn === false) return '';
  const crop = cropOf(grade);
  if (cropIsWhole(crop)) return '';
  if (crop.right - crop.left < 0.02 || crop.bottom - crop.top < 0.02) return '';
  const parts = [crop.left, crop.top, crop.right, crop.bottom].map((v) => Math.round(v * 1000));
  return `crop=${parts.join(',')},${Math.round(crop.angle * 100)}`;
}

const CURVE_CHANNELS = ['luma', 'red', 'green', 'blue'];

/** Point curve for the grade engine. A straight diagonal is left out. */
export function curvePayload(grade) {
  if (!grade || grade.curvesOn === false) return '';
  const curves = grade.curves || {};
  const parts = [];
  for (const id of CURVE_CHANNELS) {
    const points = curves[id];
    if (!Array.isArray(points) || points.length < 2) continue;
    const moved = points.some((point) => Math.abs(Number(point[1]) - Number(point[0])) > 0.004);
    if (!moved) continue;
    const body = [...points]
      .sort((a, b) => a[0] - b[0])
      .map((point) => {
        const x = Math.max(0, Math.min(1, Number(point[0]) || 0));
        const y = Math.max(0, Math.min(1, Number(point[1]) || 0));
        return `${x.toFixed(4)},${y.toFixed(4)}`;
      })
      .join(',');
    parts.push(`${id}:${body}`);
  }
  return parts.join(';');
}
