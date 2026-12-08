import { PermissionsAndroid, Platform } from 'react-native';
import C3Engine from '../native/NativeC3Engine';
import { useReceiverStore } from '../store/useReceiverStore';
import { useEventsStore } from '../store/useEventsStore';
import { useCullStore } from '../store/useCullStore';
import {
  mockCullSession,
  mockEditPreview,
  runMockCull,
  runMockEdit,
  stopMockJobs,
} from './cullMock';

/*
 * The only door from screens to the native photo engine.
 * Native engine events land here and are written into useReceiverStore.
 */

let subscription = null;

function receiver() {
  return useReceiverStore.getState();
}

function cull() {
  return useCullStore.getState();
}

function hasNativeCull() {
  return typeof C3Engine.startCull === 'function';
}

function applyCullSession(json) {
  const session = JSON.parse(json);
  cull().setSession(session);
  if (hasNativeCull()) {
    cull().setNativeCull(true);
  }
}

function handleEvent(json) {
  const event = JSON.parse(json);
  const state = receiver();
  if (event.type === 'receiver') {
    if (event.eventId === state.eventId) {
      state.setInfo(event);
    }
    return;
  }
  if (event.type === 'models') {
    state.setModels({ state: event.state, progress: event.progress ?? 0, error: event.error || '' });
    return;
  }
  if (event.eventId !== state.eventId) {
    return;
  }
  switch (event.type) {
    case 'camera':
      state.setCamera(event.camera, event.state === 'connected');
      break;
    case 'receiving':
      state.setIncoming(event.camera, event.fileName, event.bytes);
      break;
    case 'photo':
      state.putPhoto(event.photo);
      useEventsStore.getState().setPhotoCount(event.eventId, receiver().photoOrder.length);
      break;
    case 'failed':
      state.failIncoming(event.camera, event.fileName, event.reason);
      break;
    case 'models':
      state.setModels({ state: event.state, progress: event.progress ?? 0, error: event.error || '' });
      break;
    case 'people':
      state.setPeople(event.people);
      break;
    case 'upload':
      // The address shown is the one picked on the phone; the engine only learns it at the next start.
      state.setUpload({ ...event, cloudUrl: state.upload.cloudUrl || event.cloudUrl });
      break;
    case 'cull':
      cull().mergeSession(event);
      if (event.error) {
        cull().setSession({ error: event.error });
      }
      break;
    case 'edit':
      cull().setEdit(event);
      if (event.photoId && event.previewPath) {
        cull().setPreview(event.photoId, event.previewPath);
      }
      break;
    default:
      break;
  }
}

// Called once when the app starts.
// An app built before this JavaScript (old native part) has no event channel: skip, never crash.
export function listenToEngine() {
  if (!subscription && typeof C3Engine.onEngineEvent === 'function') {
    subscription = C3Engine.onEngineEvent(handleEvent);
  }
}

export function getEngineInfo() {
  return C3Engine.getEngineInfo();
}

// Opening an event: its photos, people and face models; is the receiver already running for it?
// Photos not face-scanned yet are scanned by the engine from here on.
export async function openEvent(event) {
  receiver().openEvent(event.id);
  cull().openEvent(event.id);
  const eventId = event.id;
  const [stateJson, infoJson, uploadJson] = await Promise.all([
    C3Engine.openEvent(eventId, event.name),
    C3Engine.getReceiverInfo(),
    C3Engine.getUploadInfo(),
  ]);
  receiver().setUpload(JSON.parse(uploadJson));
  const { photos, people, models } = JSON.parse(stateJson);
  receiver().setPhotos(photos);
  receiver().setPeople(people);
  receiver().setModels({ state: models.state, error: models.error || '' });
  useEventsStore.getState().setPhotoCount(eventId, photos.length);
  const info = JSON.parse(infoJson);
  if (info.eventId === eventId) {
    receiver().setInfo(info);
  }
  if (hasNativeCull()) {
    try {
      applyCullSession(await C3Engine.getCullSession());
    } catch {
      // Older native builds have no cull session yet.
    }
  }
}

async function askForNotifications() {
  if (Platform.OS === 'android' && Platform.Version >= 33) {
    await PermissionsAndroid.request(PermissionsAndroid.PERMISSIONS.POST_NOTIFICATIONS);
  }
}

export async function startReceiving(event) {
  receiver().setStatus('starting');
  await askForNotifications();
  try {
    const info = JSON.parse(await C3Engine.startReceiving(event.id, event.name));
    receiver().setInfo(info);
  } catch (e) {
    receiver().setStatus('off', e?.message || '');
  }
}

export async function stopReceiving() {
  await C3Engine.stopReceiving();
  receiver().setStatus('off');
}

// The hotspot address can change when the hotspot is switched on; the screen re-asks.
export async function refreshReceiverInfo() {
  const info = JSON.parse(await C3Engine.getReceiverInfo());
  if (info.eventId === receiver().eventId) {
    receiver().setInfo(info);
  }
}

// One photo's faces: { WH: [w, h], faces: [{ facePosition, landmarks5, landmarks106, qualityScore, personId, … }] }.
export async function getFaces(photoId) {
  return JSON.parse(await C3Engine.getFaces(photoId));
}

// The one button. Test mode: cloudUrl is DemoCloud on the PC (scripts/demo-cloud.js).
export async function startUpload(cloudUrl) {
  receiver().setUpload({ ...receiver().upload, state: 'connecting', error: '', cloudUrl });
  try {
    receiver().setUpload(JSON.parse(await C3Engine.startUpload(cloudUrl)));
  } catch (e) {
    receiver().setUpload({ ...receiver().upload, state: 'failed', error: e?.message || '' });
  }
}

export function cancelUpload() {
  C3Engine.cancelUpload();
}

export function retryFaceModels() {
  receiver().setModels({ state: 'missing', error: '' });
  C3Engine.retryModels();
}

export function openHotspotSettings() {
  C3Engine.openHotspotSettings();
}

export async function refreshCullSession() {
  if (!hasNativeCull()) {
    return JSON.parse(mockCullSession());
  }
  try {
    const json = await C3Engine.getCullSession();
    applyCullSession(json);
    return JSON.parse(json);
  } catch {
    cull().setNativeCull(false);
    return cull().session;
  }
}

export async function startCull(strictness = 'M', shootType = 'Wedding') {
  const eventId = receiver().eventId;
  const options = JSON.stringify({ strictness, shootType });
  stopMockJobs();
  if (!hasNativeCull()) {
    runMockCull(eventId, strictness);
    return cull().session;
  }
  try {
    applyCullSession(await C3Engine.startCull(options));
    return cull().session;
  } catch (e) {
    cull().setNativeCull(false);
    runMockCull(eventId, strictness);
    cull().setSession({ error: e?.message || '' });
    return cull().session;
  }
}

export async function setCullDecision(photoId, decision) {
  const payload = JSON.stringify(decision);
  cull().setDecision(photoId, decision);
  if (!hasNativeCull()) {
    return cull().session;
  }
  try {
    applyCullSession(await C3Engine.setCullDecision(photoId, payload));
  } catch {
  }
  return cull().session;
}

export async function startAutoEdit(strength = 'M', scope = 'keepers') {
  const eventId = receiver().eventId;
  const options = JSON.stringify({ strength, scope });
  stopMockJobs();
  cull().setEdit({ strength, scope, error: '' });
  if (!hasNativeCull()) {
    runMockEdit(eventId, strength, scope);
    return cull().edit;
  }
  try {
    const json = await C3Engine.startAutoEdit(options);
    cull().setEdit(JSON.parse(json));
    cull().setNativeCull(true);
    return cull().edit;
  } catch (e) {
    cull().setNativeCull(false);
    runMockEdit(eventId, strength, scope);
    cull().setEdit({ error: e?.message || '' });
    return cull().edit;
  }
}

export async function getEditPreview(photoId) {
  if (!hasNativeCull()) {
    return JSON.parse(mockEditPreview(photoId));
  }
  try {
    return JSON.parse(await C3Engine.getEditPreview(photoId));
  } catch {
    return JSON.parse(mockEditPreview(photoId));
  }
}
