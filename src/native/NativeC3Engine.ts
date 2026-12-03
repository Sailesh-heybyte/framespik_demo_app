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
  // { state: 'idle' | 'connecting' | 'uploading' | 'waitingScan' | 'done' | 'failed' | 'cancelled', cloudUrl, … }
  getUploadInfo(): Promise<string>;
  // Download the face models again after a failure, then scan what is waiting.
  retryModels(): void;
  openHotspotSettings(): void;
  // Engine events, one JSON object each: { type: 'receiver' | 'camera' | 'receiving' | 'photo' | 'failed' | 'models' | 'people' | 'upload', ... }
  readonly onEngineEvent: CodegenTypes.EventEmitter<string>;
}

export default TurboModuleRegistry.getEnforcing<Spec>('C3Engine');
