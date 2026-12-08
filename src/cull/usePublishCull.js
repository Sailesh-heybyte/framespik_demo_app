import { useEffect, useRef } from 'react';
import { setCullResults } from '../engine';

/*
 * The upload reads what the Cull screen shows (bucket after the plan and your override,
 * your stars or the engine's, the pick flag). Saved whenever those rows change.
 */
export function usePublishCull(rows) {
  const timer = useRef(null);
  useEffect(() => {
    if (timer.current) clearTimeout(timer.current);
    timer.current = setTimeout(() => {
      const photos = (rows || []).map(row => ({
        imageId: row.id,
        photoId: row.photoId || '',
        path: row.path || '',
        fileName: row.fileName || '',
        bucket: row.shownBucket || row.bucket || '',
        stars: row.stars || 0,
        flag: row.flag || '',
        cullRole: row.cullRole || '',
        burstId: row.burstId || '',
        burstIndex: row.burstIndex || 0,
        burstSize: row.burstSize || 1,
        isBurstWinner: Boolean(row.isBurstWinner),
      }));
      setCullResults(JSON.stringify({ photos })).catch(() => {});
    }, 400);
    return () => {
      if (timer.current) clearTimeout(timer.current);
    };
  }, [rows]);
}
