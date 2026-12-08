import { create } from 'zustand';
import { ALL_BUCKETS } from '../cull/constants';

const EMPTY_SESSION = {
  sessionId: '',
  status: 'idle', // idle | running | done | error | cancelled
  percent: 0,
  processed: 0,
  total: 0,
  strictness: 'M',
  error: '',
  images: [], // { photoId, bucket, starRating, bucketOverride, thumbPath }
};

const EMPTY_EDIT = {
  status: 'idle', // idle | running | done | error | cancelled
  strength: 'M',
  scope: 'keepers',
  percent: 0,
  processed: 0,
  total: 0,
  error: '',
  previews: {}, // photoId -> local file path
};

/*
 * Cull and auto-edit session state. Only src/engine writes it (from native events
 * and API responses); screens read it and call engine actions.
 */
export const useCullStore = create(set => ({
  eventId: '',
  nativeCull: null, // null = unknown | true | false
  session: { ...EMPTY_SESSION },
  decisions: {}, // photoId -> { starRating, bucketOverride }
  activeBuckets: [...ALL_BUCKETS],
  edit: { ...EMPTY_EDIT },

  openEvent: eventId =>
    set({
      eventId,
      session: { ...EMPTY_SESSION },
      decisions: {},
      activeBuckets: [...ALL_BUCKETS],
      edit: { ...EMPTY_EDIT },
      nativeCull: null,
    }),

  setNativeCull: nativeCull => set({ nativeCull }),

  setSession: patch =>
    set(state => ({
      session: { ...EMPTY_SESSION, ...state.session, ...patch },
    })),

  mergeSession: patch =>
    set(state => {
      const next = { ...state.session, ...patch };
      if (patch.images) {
        next.images = patch.images;
      }
      return { session: next };
    }),

  setDecision: (photoId, decision) =>
    set(state => ({
      decisions: { ...state.decisions, [photoId]: { ...state.decisions[photoId], ...decision } },
    })),

  setActiveBuckets: activeBuckets => set({ activeBuckets }),

  toggleBucket: bucket =>
    set(state => {
      const on = new Set(state.activeBuckets);
      if (on.has(bucket)) {
        on.delete(bucket);
      } else {
        on.add(bucket);
      }
      return { activeBuckets: [...on] };
    }),

  setEdit: patch =>
    set(state => ({
      edit: { ...EMPTY_EDIT, ...state.edit, ...patch },
    })),

  setPreview: (photoId, previewPath) =>
    set(state => ({
      edit: {
        ...state.edit,
        previews: { ...state.edit.previews, [photoId]: previewPath },
      },
    })),

  resetCull: () =>
    set({
      session: { ...EMPTY_SESSION },
      decisions: {},
      activeBuckets: [...ALL_BUCKETS],
    }),

  resetEdit: () => set({ edit: { ...EMPTY_EDIT } }),
}));