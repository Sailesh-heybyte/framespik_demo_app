import { create } from 'zustand';

/*
 * Live state of the camera receiver for the open event. Only src/engine writes it
 * (from native engine events); screens only read it, e.g.
 *   const photoOrder = useReceiverStore(state => state.photoOrder);
 */
const EMPTY = {
  eventId: '',
  status: 'off', // off | starting | on
  error: '',
  info: null, // { port, password, users, addresses, running, ... }
  cameras: {}, // user -> { user, ip, connectedAt, isConnected }
  photos: {}, // id -> photo (jpegPath, rawPath, thumbPath, width, height, camera, stem, receivedAt)
  photoOrder: [], // newest first
  incoming: {}, // "cam1/DSC01.JPG" -> { camera, fileName, bytes }
  lastFailure: null,
  models: { state: 'unknown', progress: 0, error: '' }, // face models: missing | downloading | ready | failed
  people: [], // [{ id, faceCount, photoCount, photoIds, coverCrop }]
  // state: idle | connecting | uploading | waitingScan | done | failed | cancelled
  upload: { state: 'idle', cloudUrl: '', photosDone: 0, photosTotal: 0, bytesSent: 0, bytesTotal: 0, error: '' },
};

export const useReceiverStore = create(set => ({
  ...EMPTY,

  openEvent: eventId => set({ ...EMPTY, eventId }),

  setStatus: (status, error = '') => set({ status, error }),

  setInfo: info =>
    set(state => {
      const cameras = { ...state.cameras };
      (info.cameras || []).forEach(camera => {
        cameras[camera.user] = { ...camera, isConnected: true };
      });
      return { info, cameras, status: info.running ? 'on' : 'off' };
    }),

  setModels: models => set(state => ({ models: { ...state.models, ...models } })),

  setPeople: people => set({ people }),

  setUpload: upload => set({ upload: { ...EMPTY.upload, ...upload } }),

  setPhotos: list =>
    set(() => {
      const photos = {};
      list.forEach(photo => {
        photos[photo.id] = photo;
      });
      const photoOrder = [...list].sort((a, b) => b.receivedAt - a.receivedAt).map(photo => photo.id);
      return { photos, photoOrder };
    }),

  putPhoto: photo =>
    set(state => {
      const isNew = !state.photos[photo.id];
      const incoming = { ...state.incoming };
      Object.keys(incoming).forEach(key => {
        if (incoming[key].camera === photo.camera && key.toUpperCase().includes(`/${photo.stem}.`)) {
          delete incoming[key];
        }
      });
      return {
        photos: { ...state.photos, [photo.id]: photo },
        photoOrder: isNew ? [photo.id, ...state.photoOrder] : state.photoOrder,
        incoming,
      };
    }),

  setCamera: (camera, isConnected) =>
    set(state => ({
      cameras: { ...state.cameras, [camera.user]: { ...state.cameras[camera.user], ...camera, isConnected } },
    })),

  setIncoming: (camera, fileName, bytes) =>
    set(state => ({ incoming: { ...state.incoming, [`${camera}/${fileName}`]: { camera, fileName, bytes } } })),

  failIncoming: (camera, fileName, reason) =>
    set(state => {
      const incoming = { ...state.incoming };
      delete incoming[`${camera}/${fileName}`];
      return { incoming, lastFailure: { camera, fileName, reason, at: Date.now() } };
    }),
}));
