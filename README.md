# Framespik C³ (Android)

Send photos from camera to cloud using your phone.
A Sony α7 IV (or any FTP camera) joins the phone's hotspot and sends RAW + JPEG; the phone
face-scans every photo (same models and steps as the desktop) and uploads with one button.

Android first. Test mode only for now: no login, demo events, uploads stay on the phone.

## Run

```
cd C:\fpk\c3
npm install
npx react-native start --reset-cache        # window 1
npm run android -- --active-arch-only       # window 2 (emulator or USB phone)
```

Phone build to share (WhatsApp etc.):
```
cd C:\fpk\c3\android
.\gradlew assembleRelease -PreactNativeArchitectures=arm64-v8a
# → android\app\build\outputs\apk\release\app-release.apk
```

## Where things are

| Path | What |
|---|---|
| `android/app/src/main/java/com/framespik/c3/engine/` | Native photo engine (Kotlin): camera receiver, face scan, upload |
| `src/native/NativeC3Engine.ts` | The engine's contract for React Native codegen (the one TypeScript file) |
| `src/engine/index.js` | The only door from screens to the engine |
| `src/styles/tokens.js` | Desktop design tokens (tokens.css v3) |
| `src/store/` | Zustand stores |
| `src/screens/` | Screens |
| `src/i18n/en.js` | Every visible string |

## Phases
0. New app, engine bridge, demo events ✓
1. Camera → phone over the hotspot (FTP receiver, connect screen, live gallery) ✓
   Test without the camera: `scripts\fake-camera.ps1` (PC joins the phone hotspot)
2. Face scan on the phone (SCRFD + ArcFace + 106 points + quality, desktop album_v3) ✓
   Models download once on first scan (~190 MB, use Wi-Fi), into the app's private files.
   Per photo: `events/<id>/faces/<photoId>.json` (WH, faces with embedding 512, facePosition, landmarks5/106, quality); people in `people.json`.
3. One-button upload (test mode: DemoCloud on the PC) ✓
   PC: `node scripts/demo-cloud.js` (saves to C:\fpk\DemoCloud, page at http://localhost:8090)
   Phone by USB: `adb -d reverse tcp:8090 tcp:8090`; the app uploads to http://127.0.0.1:8090
   Cloud layout per event: event.json, people.json, manifest.json,
   photos/<photoId>/<JPG, ARW>, scan.json (faces: embedding 512, facePosition, landmarks5/106, quality), crops/<n>.jpg
   Live cloud: Vercel + Vercel Blob, see cloud/README.md. Set its address in src/config/cloud.js.
4. Cull + edit: the desktop's own engine (photoCulling/cullGrade), translated to run on the phone,
   checked against the desktop's Python on the same photos. Screens rebuilt from the desktop PhotoCulling screen. ← next

## Shareable APK (friends' phones)

The release APK carries the screens inside it, so it runs without the PC. It only talks https
(the Vercel cloud); DemoCloud over http works in debug builds only.

1. Deploy cloud/ (cloud/README.md) and set `DEFAULT_CLOUD_URL` in src/config/cloud.js.
2. Build:
   ```
   cd C:\fpk\c3\android
   .\gradlew assembleRelease -PreactNativeArchitectures=arm64-v8a
   ```
3. The file: `android\app\build\outputs\apk\release\app-release.apk`. Send it to friends; they allow
   "Install unknown apps" for the app they open it with. Signed with this PC's debug key: fine for
   testing, not for the Play Store (that needs its own release key, kept outside the repo).
