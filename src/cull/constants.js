// The phone's own cull and edit constants. The desktop's culling rules live in desktopRules.js.
import { ALL_BUCKETS, BUCKETS } from './desktopRules';
import { colors } from '../styles/tokens';

export { ALL_BUCKETS, BUCKETS };

// The desktop's bucket tones, in this app's tokens (the desktop's pink Duplicates dot has no
// token here, so it stays neutral as before).
export const BUCKET_COLORS = {
  highlight: { dot: colors.cold, bg: colors.coldSubtle, text: 'cold' },
  selected: { dot: colors.success, bg: colors.successSubtle, text: 'success' },
  maybe: { dot: colors.warning, bg: colors.warningSubtle, text: 'secondary' },
  duplicate: { dot: colors.borderStrong, bg: colors.bgMuted, text: 'secondary' },
  blurry: { dot: colors.danger, bg: colors.dangerSubtle, text: 'danger' },
  closedEyes: { dot: colors.accent, bg: colors.accentSubtle, text: 'accent' },
};

export const COLOR_STRENGTH = [
  { id: 'H', labelKey: 'editStrengthHigh', engine: 'high' },
  { id: 'M', labelKey: 'editStrengthMedium', engine: 'medium' },
  { id: 'L', labelKey: 'editStrengthLow', engine: 'low' },
];

// The desktop's KEEP: highlights and selected go on to Edit.
export const KEEP_BUCKETS = new Set(['highlight', 'selected']);
