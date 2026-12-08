/*
 * The desktop's culling rules, copied from Framespik desktop v5.0.3 so the phone shows
 * exactly what the desktop shows for the same cull. Generated, declaration by declaration, by
 * engine-tests/extract_rules.js from resources/react/src/screens/Addons/Tools/photoCulling/
 * (constants.js, helpers.js, cullStep/cullStepFilters.js). Do not edit by hand:
 * engine-tests/compare_rules.js checks this copy against the desktop's own files.
 */

export const SHOOT_TYPES = [
  { id: 'Wedding', label: 'Wedding' },
  { id: 'Engagement', label: 'Engagement' },
  { id: 'Reception', label: 'Reception' },
  { id: 'Pre Wedding', label: 'Pre Wedding' },
  { id: 'Sangeet', label: 'Sangeet' },
  { id: 'Haldi', label: 'Haldi' },
  { id: 'Mehendi', label: 'Mehendi' },
  { id: 'New Born Baby Photoshoot', label: 'Newborn' },
  { id: 'Cradling Ceremony', label: 'Cradling' },
  { id: 'Maternity Photoshoot', label: 'Maternity' },
  { id: 'Family Photoshoot', label: 'Family' },
  { id: 'Couple Shoot', label: 'Couple' },
  { id: 'Birthday', label: 'Birthday' },
  { id: 'Anniversary', label: 'Anniversary' },
  { id: 'Corporate', label: 'Corporate' },
  { id: 'Fashion Model Photoshoot', label: 'Fashion' },
  { id: 'Product Photoshoot', label: 'Product' },
  { id: 'Real-Estate Photoshoot', label: 'Real Estate' },
  { id: 'Restaurant Photoshoot', label: 'Restaurant' },
  { id: 'Half Saree Ceremony', label: 'Half Saree' },
  { id: 'Dhoti Ceremony', label: 'Dhoti' },
  { id: 'House Warming', label: 'House Warming' },
  { id: 'Seemantham', label: 'Seemantham' },
  { id: 'Other', label: 'Other' },
];

/**
 * Closed eyes are part of these shoots (a sleeping newborn, haldi, a product),
 * so the closed-eyes switch starts off for them. Turning it on is honoured: the
 * engine then checks eyes on that shoot too. Keep the list equal to the profiles
 * with closedEyesOk or eyeWeight 0 in culling/shoot_categories.py (a Django test
 * compares them).
 */
export const CLOSED_EYES_EXPECTED = [
  'Haldi',
  'Mehendi',
  'Seemantham',
  'Cradling Ceremony',
  'New Born Baby Photoshoot',
  'Product Photoshoot',
  'Real-Estate Photoshoot',
  'Restaurant Photoshoot',
];

/** H culls hardest. Engine levels: strict | moderate | lenient. */
export const STRENGTHS = [
  { id: 'H', label: 'High', engine: 'strict', note: 'Keeps only the strongest frames' },
  { id: 'M', label: 'Medium', engine: 'moderate', note: 'Balanced keepers for most shoots' },
  { id: 'L', label: 'Low', engine: 'lenient', note: 'Keeps more frames for your review' },
];

export const DETECTIONS = [
  {
    id: 'duplicates',
    label: 'Group duplicates',
    note: 'How tightly similar shots are stacked',
  },
  {
    id: 'blinks',
    label: 'Closed eyes',
    note: 'How hard blinks are flagged',
  },
  {
    id: 'focus',
    label: 'Blurry photos',
    note: 'How hard soft focus is flagged',
  },
];

/** Blur bar, left to right: only the worst blur, then softer photos too. */
export const STRICTNESS_STOPS = [
  { id: 'L', label: 'Only bad blur', hint: 'Marks a photo blurry only when it is badly out of focus. A slightly soft photo can still be kept.' },
  { id: 'M', label: 'Normal', hint: 'Marks clearly soft photos. A little softness is still kept. Start here.' },
  { id: 'H', label: 'Also soft', hint: 'Also marks photos that are a little soft, not only the very blurry ones.' },
];

/** How many photos Auto Selection keeps. Left keeps the least. */
export const SELECTION_STOPS = [
  { id: 'extreme', label: 'Only best', level: 'H', hint: 'Keeps a photo only when it is a clear top frame. You get the smallest set.' },
  { id: 'few', label: 'A few', level: 'H', hint: 'Keeps the strong photos from each group. A tight set for this category.' },
  { id: 'standard', label: 'Normal', level: 'M', hint: 'Keeps the best usable photo from each group. Start here.' },
  { id: 'more', label: 'Keep more', level: 'L', hint: 'Keeps extra photos from each group so you can choose.' },
];

export const TARGET_MIN = 10;

export const TARGET_MAX = 60;

export const DEFAULT_PLAN = {
  shootType: '',
  mode: 'auto',
  strength: 'standard',
  duplicates: 'M',
  blinks: 'M',
  focus: 'M',
  detectDuplicates: true,
  detectHighlights: true,
  detectBlur: true,
  // 'on' | 'off' once the photographer touches the switch; '' follows the category.
  eyesChoice: '',
  targetPercent: 30,
};

/** Same tone on the filter dot, the top mark, and the filmstrip. */
export const BUCKETS = {
  highlight: { label: 'Highlights', tone: 'blue' },
  selected: { label: 'Selected', tone: 'green' },
  maybe: { label: 'Maybe', tone: 'yellow' },
  duplicate: { label: 'Duplicates', tone: 'pink' },
  blurry: { label: 'Blurred', tone: 'red' },
  closedEyes: { label: 'Closed eyes', tone: 'orange' },
};

export const FILTER_GROUPS = [
  { id: 'ai', label: 'AI selections', buckets: ['selected', 'highlight'] },
  { id: 'review', label: 'For review', buckets: ['blurry', 'closedEyes'] },
  { id: 'duplicate', label: 'Duplicates', buckets: ['duplicate'] },
  { id: 'maybe', label: 'Maybe', buckets: ['maybe'] },
];

export const ALL_BUCKETS = Object.keys(BUCKETS);

export const SORTS = [
  { id: 'capture', label: 'Capture time' },
  { id: 'name', label: 'File name' },
  { id: 'duplicates', label: 'Duplicate count' },
  { id: 'rank', label: 'AI rank' },
];

export const RESULT_ORDER = [
  'highlight',
  'selected',
  'maybe',
  'duplicate',
  'blurry',
  'closedEyes',
];

export const ORIENTATION_FILTERS = [
  ['all', 'All', 'orient'],
  ['landscape', 'Landscape', 'landscape'],
  ['portrait', 'Portrait', 'portrait'],
];

export const COMPOSITION_FILTERS = [
  ['all', 'All', 'people'],
  ['single', 'Single', 'person'],
  ['duo', 'Duo', 'duo'],
  ['group', 'Group', 'people'],
];

export function faceTotal(row) {
  const count = Number(row?.faceCount);
  if (Number.isFinite(count)) return count;
  return Array.isArray(row?.faces) ? row.faces.length : 0;
}

// People the Single / Duo / Group filter counts. Only this filter reads it; the
// cull itself still uses faceCount.
// faceCount drops faces below a fixed size, so a couple shot wide against the
// decor reads as nobody and a row of seven reads as two. Here every face box
// is compared with the largest face in the same photo instead. Kept: faces at
// least a tenth its size. Dropped: soft faces under a quarter its size, and
// smaller faces at the frame edge, which are guests standing behind the subject.
export function peopleInFrame(row) {
  const boxes = (Array.isArray(row?.faces) ? row.faces : []).filter(
    (box) => Number(box?.w) > 0 && Number(box?.h) > 0
  );
  if (!boxes.length) return faceTotal(row);
  const area = (box) => Number(box.w) * Number(box.h);
  const top = Math.max(...boxes.map(area));
  let people = 0;
  boxes.forEach((box) => {
    const share = area(box) / top;
    const centre = Number(box.x || 0) + Number(box.w) / 2;
    const edge = centre < 0.08 || centre > 0.92;
    if (share >= 1) people += 1;
    else if (share < 0.1 || (edge && share < 0.6)) return;
    else if (box.blur && (edge || share < 0.25)) return;
    else people += 1;
  });
  return people;
}

export function compositionKind(row) {
  const count = peopleInFrame(row);
  if (count === 1) return 'single';
  if (count === 2) return 'duo';
  if (count >= 3) return 'group';
  return '';
}

export function orientationKind(row, knownRatio) {
  const width = Number(row?.width) || 0;
  const height = Number(row?.height) || 0;
  const ratio =
    width > 0 && height > 0
      ? width / height
      : Number(knownRatio) || Number(row?.ratio) || 0;
  if (!(ratio > 0)) return '';
  return ratio < 1 ? 'portrait' : 'landscape';
}

/** Match a stored id or label to the dropdown row, so the check stays on it. */
export function resolveShootType(...values) {
  for (const value of values) {
    const text = String(value || '').trim().toLowerCase();
    if (!text) continue;
    const found = SHOOT_TYPES.find(
      (type) => type.id.toLowerCase() === text || type.label.toLowerCase() === text
    );
    if (found) return found.id;
  }
  return '';
}

/** Whether this category judges closed eyes at all. */
export function closedEyesExpected(shootType) {
  return CLOSED_EYES_EXPECTED.includes(resolveShootType(shootType));
}

/**
 * The closed-eyes switch for this plan. The photographer's own choice wins;
 * until they make one, the category decides. Plans saved before the switch had
 * a choice carry detectEyes: only an explicit false from those is a choice.
 */
export function eyesChecked(plan) {
  if (plan?.eyesChoice === 'on') return true;
  if (plan?.eyesChoice === 'off' || plan?.detectEyes === false) return false;
  return !closedEyesExpected(plan?.shootType);
}

export function engineLevel(strengthId) {
  return STRENGTHS.find((row) => row.id === strengthId)?.engine || 'moderate';
}

export function clampTarget(percent) {
  const value = Math.round(Number(percent) || 0);
  return Math.min(TARGET_MAX, Math.max(TARGET_MIN, value));
}

export function targetCountFor(percent, total) {
  return Math.max(1, Math.round((clampTarget(percent) / 100) * (total || 0)));
}

const KEEPER_BUCKETS = new Set(['highlight', 'selected']);

function joinNotes(notes) {
  if (notes.length < 2) return notes[0] || '';
  return `${notes.slice(0, -1).join(', ')} and ${notes[notes.length - 1]}`;
}

/**
 * A keeper the engine promoted in spite of a defect: every frame in that moment
 * carried the same problem, so this is the best of a weak set, not a clean shot.
 */
export function warningFor(image, bucket) {
  if (!KEEPER_BUCKETS.has(bucket)) return '';
  const flags = image?.flags || [];
  const hard = image?.hardDefects || [];
  if (flags.includes('prayerClosedEyes')) {
    return 'Eyes closed during a ritual. Kept on purpose, since that is how the moment looked.';
  }

  if (image?.onlyTakeKept) {
    return 'Kept with closed eyes. This moment was shot only once, so the cull kept it instead of leaving the moment out.';
  }
  const notes = [];
  if (flags.includes('subjectBlink') || (image?.aiTags || []).includes('eyesClosed')) {
    notes.push('closed eyes');
  }
  if (flags.includes('missedFocus') || hard.includes('blur')) notes.push('soft focus');
  else if (flags.includes('softSubject')) notes.push('softer faces');
  if (hard.includes('dark') || hard.includes('dim')) notes.push('a very dark frame');
  if (hard.includes('walkIn')) notes.push('someone walking in');
  if (hard.includes('personInMiddle')) notes.push('a person blocking the middle');
  if (!notes.length) return '';
  return `Kept with ${joinNotes(notes)}. Every frame in this moment had the same problem, so the cull picked the strongest one instead of leaving the moment empty.`;
}

export function hasClosedFace(image) {
  if (!image) return false;
  // A scored photo already went through the engine's Blinks setting. The checks below are for live rows.
  if (image.bucket) return image.bucket === 'closedEyes';
  const flags = image.flags || [];
  if (flags.includes('prayerClosedEyes') || flags.includes('coolingGlasses') || image.coolingGlasses) {
    return false;
  }
  const tags = image.aiTags || [];
  const keywords = image.keywords || [];
  if (
    tags.includes('eyesClosed') ||
    keywords.includes('Closed Eyes') ||
    flags.includes('subjectBlink') ||
    image.basicStatus === 'rejectBlink' ||
    Number(image.vipClosedCount || 0) > 0
  ) {
    return true;
  }
  const faces = Number(image.faceCount || 0);
  if (faces > 0) {
    const mainEyes = Number(image.mainEyesOpen ?? 1);
    const weightedEyes = Number(image.eyesOpenWeighted ?? mainEyes);
    if (mainEyes < 0.45 || weightedEyes < 0.45) return true;
    const isRepeated =
      Boolean(image.importantPerson) ||
      Number(image.personAppearances || 0) >= 2 ||
      Boolean(image.personId);
    if (isRepeated && (mainEyes < 0.48 || weightedEyes < 0.48)) return true;
  }
  return false;
}

export function imageBucket(image) {
  if (hasClosedFace(image)) return 'closedEyes';
  if (image?.bucket) return image.bucket;
  if (image?.cullRole === 'Best') return 'selected';
  return 'maybe';
}

const HELD_BACK = new Set(['blurry', 'closedEyes', 'duplicate']);

export function imageKey(image) {
  return image?.imageId || image?.path || image?.fileName || image?.name || '';
}

function rankOf(image) {
  const rank = Number(image?.keepRank) || 0;
  return rank > 0 ? rank : Number.MAX_SAFE_INTEGER;
}

/**
 * Cull to target: the engine ranks keepers (keepRank); we keep the top N and
 * send the rest of the eligible frames to Maybe. Rejects stay rejects.
 */
export function bucketsForPlan(images, plan) {
  const buckets = new Map();
  for (const image of images) buckets.set(imageKey(image), imageBucket(image));
  if (plan?.mode === 'auto') {
    const starFloor = {
      extreme: 5,
      few: 4,
      standard: 3,
      more: 2,
    }[plan.strength] || 3;
    for (const image of images) {
      const key = imageKey(image);
      if (hasClosedFace(image)) {
        buckets.set(key, 'closedEyes');
        continue;
      }
      const current = buckets.get(key);
      if (HELD_BACK.has(current)) continue;
      // A moment shot once with closed eyes: the engine kept it so the moment
      // is not missing. Only the two tight settings hold it back.
      if (image.onlyTakeKept && starFloor <= 3) {
        buckets.set(key, 'selected');
        continue;
      }
      const winner = image.isBurstWinner !== false;
      const keep = winner && (Number(image.starRating) || 0) >= starFloor;
      if (!keep) {
        buckets.set(key, 'maybe');
        continue;
      }
      const isBunch = (Number(image.burstSize) || 1) > 1;
      const highlight =
        plan.detectHighlights !== false &&
        (Number(image.starRating) >= 5 || (isBunch && current === 'highlight'));
      buckets.set(key, highlight ? 'highlight' : 'selected');
    }
    return ensureGroupKeeper(images, buckets);
  }
  if (plan?.mode !== 'target' || !plan.targetCount) return ensureGroupKeeper(images, buckets);

  const eligible = images
    .filter((image) => !hasClosedFace(image) && !HELD_BACK.has(buckets.get(imageKey(image))))
    .sort(
      (a, b) =>
        rankOf(a) - rankOf(b) ||
        (Number(b.qualityScore) || 0) - (Number(a.qualityScore) || 0)
    );
  eligible.forEach((image, index) => {
    const key = imageKey(image);
    const current = buckets.get(key);
    if (index < plan.targetCount) {
      const isBunch = (Number(image.burstSize) || 1) > 1;
      const highlight =
        (plan.detectHighlights !== false && Number(image.starRating) >= 5) ||
        (isBunch && current === 'highlight');
      buckets.set(key, highlight ? 'highlight' : 'selected');
    } else {
      buckets.set(key, 'maybe');
    }
  });
  return ensureGroupKeeper(images, buckets);
}

/** A group of weak photos still shows one Selected, so the moment is not empty. */
function ensureGroupKeeper(images, buckets) {
  const groups = new Map();
  for (const image of images) {
    const size = Number(image.burstSize) || 1;
    if (size < 2) continue;
    const id = image.burstId || '';
    if (!id) continue;
    if (!groups.has(id)) groups.set(id, []);
    groups.get(id).push(image);
  }
  for (const rows of groups.values()) {
    const hasKeeper = rows.some((row) => KEEPER_BUCKETS.has(buckets.get(imageKey(row))));
    if (hasKeeper) continue;
    const winner = rows.find((row) => row.isBurstWinner) || rows[0];
    buckets.set(imageKey(winner), 'selected');
  }
  return buckets;
}

function nameCompare(a, b) {
  return String(a.fileName || a.name || '').localeCompare(
    String(b.fileName || b.name || ''),
    undefined,
    { numeric: true, sensitivity: 'base' }
  );
}

export function sortPhotos(rows, sortId) {
  const list = [...rows];
  if (sortId === 'name') return list.sort(nameCompare);
  if (sortId === 'rank') {
    return list.sort((a, b) => rankOf(a) - rankOf(b) || nameCompare(a, b));
  }
  if (sortId === 'duplicates') {
    return list.sort(
      (a, b) =>
        (Number(b.burstSize) || 1) - (Number(a.burstSize) || 1) ||
        String(a.burstId || '').localeCompare(String(b.burstId || '')) ||
        (Number(a.burstIndex) || 0) - (Number(b.burstIndex) || 0)
    );
  }
  return list.sort((a, b) => {
    const left = a.capturedAt || '';
    const right = b.capturedAt || '';
    if (left && right && left !== right) return left < right ? -1 : 1;
    if (left && !right) return -1;
    if (!left && right) return 1;
    return nameCompare(a, b);
  });
}
