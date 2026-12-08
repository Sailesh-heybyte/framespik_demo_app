import { ALL_BUCKETS, KEEP_BUCKETS } from '../cull/constants';
import { useReceiverStore } from '../store/useReceiverStore';
import { useCullStore } from '../store/useCullStore';

const BUCKET_WEIGHTS = {
  H: { highlight: 8, selected: 14, maybe: 35, duplicate: 18, blurry: 15, closedEyes: 10 },
  M: { highlight: 12, selected: 22, maybe: 38, duplicate: 14, blurry: 10, closedEyes: 4 },
  L: { highlight: 16, selected: 28, maybe: 42, duplicate: 8, blurry: 4, closedEyes: 2 },
};

let mockCullTimer = null;
let mockEditTimer = null;

function hashBucket(id, strictness) {
  const weights = BUCKET_WEIGHTS[strictness] || BUCKET_WEIGHTS.M;
  let n = 0;
  for (let i = 0; i < id.length; i += 1) {
    n = (Math.imul(n, 31) + id.charCodeAt(i)) >>> 0;
  }
  const total = ALL_BUCKETS.reduce((sum, key) => sum + weights[key], 0);
  let pick = n % total;
  for (const bucket of ALL_BUCKETS) {
    pick -= weights[bucket];
    if (pick < 0) {
      return bucket;
    }
  }
  return 'maybe';
}

function starForBucket(bucket) {
  if (bucket === 'highlight') {
    return 5;
  }
  if (bucket === 'selected') {
    return 4;
  }
  if (bucket === 'maybe') {
    return 2;
  }
  return 0;
}

function photoRows() {
  const { photos, photoOrder } = useReceiverStore.getState();
  return photoOrder.map(id => {
    const photo = photos[id];
    return {
      photoId: id,
      thumbPath: photo?.thumbPath || photo?.jpegPath || '',
      stem: photo?.stem || id,
    };
  });
}

function clearTimers() {
  if (mockCullTimer) {
    clearInterval(mockCullTimer);
    mockCullTimer = null;
  }
  if (mockEditTimer) {
    clearInterval(mockEditTimer);
    mockEditTimer = null;
  }
}

export function stopMockJobs() {
  clearTimers();
}

export function runMockCull(eventId, strictness) {
  clearTimers();
  const rows = photoRows();
  const sessionId = `mock-${Date.now()}`;
  const cull = useCullStore.getState();
  cull.setNativeCull(false);
  cull.setSession({
    sessionId,
    status: 'running',
    percent: 0,
    processed: 0,
    total: rows.length,
    strictness,
    error: '',
    images: [],
  });

  if (!rows.length) {
    cull.setSession({ status: 'done', percent: 100, processed: 0, total: 0, images: [] });
    return;
  }

  let processed = 0;
  const images = [];
  mockCullTimer = setInterval(() => {
    const row = rows[processed];
    const bucket = hashBucket(row.photoId, strictness);
    images.push({
      photoId: row.photoId,
      thumbPath: row.thumbPath,
      stem: row.stem,
      bucket,
      starRating: starForBucket(bucket),
      bucketOverride: '',
    });
    processed += 1;
    const percent = Math.round((processed / rows.length) * 100);
    useCullStore.getState().setSession({
      status: processed >= rows.length ? 'done' : 'running',
      percent,
      processed,
      images: [...images],
    });
    if (processed >= rows.length) {
      clearTimers();
    }
  }, 48);
}

export function runMockEdit(eventId, strength, scope) {
  clearTimers();
  const cull = useCullStore.getState();
  const session = cull.session;
  let queue =
    scope === 'keepers'
      ? session.images.filter(row => {
          const override = cull.decisions[row.photoId]?.bucketOverride;
          const bucket = override || row.bucket;
          return KEEP_BUCKETS.has(bucket);
        })
      : session.images;

  if (!queue.length) {
    queue = photoRows().map(row => ({ photoId: row.photoId, thumbPath: row.thumbPath }));
  }

  cull.setEdit({
    status: 'running',
    strength,
    scope,
    percent: 0,
    processed: 0,
    total: queue.length,
    error: '',
    previews: {},
  });

  if (!queue.length) {
    cull.setEdit({ status: 'done', percent: 100, processed: 0, total: 0 });
    return;
  }

  let processed = 0;
  mockEditTimer = setInterval(() => {
    const row = queue[processed];
    const photo = useReceiverStore.getState().photos[row.photoId];
    const previewPath = photo?.jpegPath || photo?.thumbPath || row.thumbPath || '';
    if (previewPath) {
      useCullStore.getState().setPreview(row.photoId, previewPath);
    }
    processed += 1;
    const percent = Math.round((processed / queue.length) * 100);
    useCullStore.getState().setEdit({
      status: processed >= queue.length ? 'done' : 'running',
      percent,
      processed,
    });
    if (processed >= queue.length) {
      clearTimers();
    }
  }, 40);
}

export function mockCullSession() {
  return JSON.stringify(useCullStore.getState().session);
}

export function mockEditPreview(photoId) {
  const edit = useCullStore.getState().edit;
  const previewPath = edit.previews[photoId] || '';
  return JSON.stringify({
    photoId,
    state: edit.status === 'running' && !previewPath ? 'running' : previewPath ? 'done' : 'idle',
    previewPath,
    mock: true,
  });
}