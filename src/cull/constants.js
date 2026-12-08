// Bucket labels and filter chips match desktop photoCulling/constants.js.
export const BUCKETS = {
  highlight: { labelKey: 'cullBucketHighlight', tone: 'cold' },
  selected: { labelKey: 'cullBucketSelected', tone: 'success' },
  maybe: { labelKey: 'cullBucketMaybe', tone: 'warning' },
  duplicate: { labelKey: 'cullBucketDuplicate', tone: 'secondary' },
  blurry: { labelKey: 'cullBucketBlurry', tone: 'danger' },
  closedEyes: { labelKey: 'cullBucketClosedEyes', tone: 'accent' },
};

export const ALL_BUCKETS = Object.keys(BUCKETS);

/** H → strictest keep rate. Matches desktop STRENGTHS.engine mapping. */
export const STRICTNESS = [
  { id: 'H', labelKey: 'cullStrictHigh', engine: 'strict' },
  { id: 'M', labelKey: 'cullStrictMedium', engine: 'moderate' },
  { id: 'L', labelKey: 'cullStrictLow', engine: 'lenient' },
];

export const COLOR_STRENGTH = [
  { id: 'H', labelKey: 'editStrengthHigh', engine: 'high' },
  { id: 'M', labelKey: 'editStrengthMedium', engine: 'medium' },
  { id: 'L', labelKey: 'editStrengthLow', engine: 'low' },
];

export const KEEP_BUCKETS = new Set(['highlight', 'selected']);