import { useMemo } from 'react';
import { bucketsForPlan, imageKey, targetCountFor, warningFor } from './desktopRules';
import { KEEP_BUCKETS } from './constants';
import { useCullStore } from '../store/useCullStore';

/*
 * The rows the desktop's CullStep shows: the engine's bucket reshaped by the plan the cull ran
 * with (bucketsForPlan: Auto Selection star floor or Cull to Target), then the photographer's
 * own bucket, and the desktop's warning for a keeper kept with a defect.
 */
export function useCullRows() {
  const session = useCullStore(state => state.session);
  const decisions = useCullStore(state => state.decisions);

  const buckets = useMemo(() => {
    const images = session.images || [];
    const runPlan = session.plan || {};
    const targetCount = runPlan.mode === 'target' ? targetCountFor(runPlan.targetPercent, images.length) : 0;
    return bucketsForPlan(images, { ...runPlan, targetCount });
  }, [session.images, session.plan]);

  return useMemo(() => {
    const done = session.status === 'done';
    const rows = (session.images || []).map(image => {
      const id = imageKey(image);
      const metricBucket = buckets.get(id) || image.bucket || 'maybe';
      const stored = decisions[id];
      const override = stored && 'bucketOverride' in stored ? stored.bucketOverride : '';
      const shownBucket = override || metricBucket;
      return {
        ...image,
        id,
        metricBucket,
        shownBucket,
        stars: stored?.stars || image.starRating || 0,
        flag: stored?.flag || '',
        warning: done ? warningFor(image, shownBucket) : '',
      };
    });
    const counts = {};
    rows.forEach(row => {
      counts[row.shownBucket] = (counts[row.shownBucket] || 0) + 1;
    });
    const keepers = rows.filter(row => KEEP_BUCKETS.has(row.shownBucket));
    return { rows, counts, keepers };
  }, [buckets, decisions, session.images, session.status]);
}
