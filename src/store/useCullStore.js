import { create } from 'zustand';
import { ALL_BUCKETS, DEFAULT_PLAN } from '../cull/desktopRules';

const EMPTY_SESSION = {
  sessionId: '',
  status: 'idle', // idle | running | done | error
  percent: 0,
  processed: 0,
  total: 0,
  error: '',
  plan: null, // the plan the shown cull ran with (the desktop's runPlan)
  summary: {},
  images: [], // the engine's rows, one per file, as the desktop gets them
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

const EMPTY_VIEW = {
  visible: [...ALL_BUCKETS],
  mySelectionsOn: false,
  warningsOnly: false,
  orientation: 'all',
  composition: 'all',
  sort: 'capture',
};

/*
 * Cull and auto-edit state. Only src/engine writes the session and decisions (from native events
 * and answers); screens read it and change the plan and the view. Decisions are the desktop's:
 * imageId -> { flag: 'pick' | '', stars: 0-5, bucketOverride }.
 */
export const useCullStore = create(set => ({
  eventId: '',
  nativeCull: null, // null = unknown | true | false
  session: { ...EMPTY_SESSION },
  decisions: {},
  plan: { ...DEFAULT_PLAN },
  view: { ...EMPTY_VIEW },
  edit: { ...EMPTY_EDIT },

  openEvent: eventId =>
    set({
      eventId,
      session: { ...EMPTY_SESSION },
      decisions: {},
      plan: { ...DEFAULT_PLAN },
      view: { ...EMPTY_VIEW },
      edit: { ...EMPTY_EDIT },
      nativeCull: null,
    }),

  setNativeCull: nativeCull => set({ nativeCull }),

  setSession: patch =>
    set(state => ({
      session: { ...EMPTY_SESSION, ...state.session, ...patch },
    })),

  // Progress events carry no rows: the rows already shown stay until a full session arrives.
  mergeSession: patch =>
    set(state => {
      const next = { ...state.session, ...patch };
      if (!patch.images) {
        next.images = state.session.images;
      }
      return { session: next };
    }),

  setDecisions: decisions => set({ decisions: decisions || {} }),

  // The desktop's decide(): merged, and dropped once it holds nothing.
  decide: (imageId, change) =>
    set(state => {
      const merged = { ...(state.decisions[imageId] || {}), ...change };
      const next = { ...state.decisions };
      if (!merged.flag && !merged.stars && !('bucketOverride' in merged)) {
        delete next[imageId];
      } else {
        next[imageId] = merged;
      }
      return { decisions: next };
    }),

  setPlan: plan => set({ plan }),

  setView: patch => set(state => ({ view: { ...state.view, ...patch } })),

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

  resetEdit: () => set({ edit: { ...EMPTY_EDIT } }),
}));
