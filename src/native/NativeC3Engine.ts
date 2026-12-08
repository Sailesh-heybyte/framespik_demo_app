/*
 * The native photo engine (Kotlin, android/app/src/main/java/com/framespik/c3/engine).
 * This file is the contract React Native codegen reads; it is TypeScript only because
 * codegen needs the types. Screens never import it: they use src/engine/index.js.
 * Rich answers travel as JSON strings, so the contract stays small and stable.
 */
import type { CodegenTypes, TurboModule } from 'react-native';
import { TurboModuleRegistry } from 'react-native';

export type EngineInfo = {
  version: string;
  device: string;
  cores: number;
  freeBytes: number;
};

export interface Spec extends TurboModule {
  getEngineInfo(): Promise<EngineInfo>;
  // Starts the camera receiver (FTP on port 2121) for one event. Resolves receiver info JSON.
  startReceiving(eventId: string, eventName: string): Promise<string>;
  stopReceiving(): Promise<void>;
  getReceiverInfo(): Promise<string>;
  // Opens an event: { photos, people, models } as JSON. Photos not face-scanned yet get scanned.
  openEvent(eventId: string, eventName: string): Promise<string>;
  // One photo's face scan: { WH, faces: [{ embedding, facePosition, landmarks5, landmarks106, … }] }.
  getFaces(photoId: string): Promise<string>;
  // The one button: every photo of the open event with its face scan, to the cloud. Resolves upload info JSON.
  startUpload(cloudUrl: string): Promise<string>;
  cancelUpload(): void;
  // { state: 'idle' | 'connecting' | 'uploading' | 'waitingScan' | 'waitingCull' | 'done' | 'failed' | 'cancelled', cloudUrl, … }
  getUploadInfo(): Promise<string>;
  // Download the face models again after a failure, then scan what is waiting.
  retryModels(): void;
  openHotspotSettings(): void;
  // Cull session for the open event. Options JSON: { strictness: 'H'|'M'|'L', shootType?: string }.
  // Resolves session JSON: { sessionId, status, percent, processed, total, images: [...] }.
  startCull(optionsJson: string): Promise<string>;
  getCullSession(): Promise<string>;
  // Decision JSON: { starRating?: number, bucketOverride?: string }. Resolves updated session JSON.
  setCullDecision(photoId: string, decisionJson: string): Promise<string>;
  // Auto colour. Options: { strength: 'H'|'M'|'L', scope: 'keepers'|'all', paths: string[] }.
  // paths are the files the Cull screen's keepers (or all rows) point at.
  startAutoEdit(optionsJson: string): Promise<string>;
  // { photoId, state, previewPath } for one developed preview JPEG.
  getEditPreview(photoId: string): Promise<string>;
  // Built-in Lightroom presets from the edit-data blob.
  listEditPresets(): Promise<string>;
  // Opens the Android document picker and imports one .xmp, .lrtemplate or DNG preset.
  importEditPreset(): Promise<string>;
  // Panel JSON for one photo (sliders). Renders a preview and writes the sidecar.
  setEditPanel(photoId: string, panelJson: string): Promise<string>;
  // The Cull screen's rows: { photos: [{ imageId, path, bucket, stars, flag, cullRole, burst... }] }.
  setCullResults(json: string): Promise<void>;
  // Engine events, one JSON object each: { type: 'receiver' | 'camera' | 'receiving' | 'photo' | 'failed' | 'models' | 'people' | 'upload' | 'cull' | 'edit', ... }
  readonly onEngineEvent: CodegenTypes.EventEmitter<string>;
}

export default TurboModuleRegistry.getEnforcing<Spec>('C3Engine');
