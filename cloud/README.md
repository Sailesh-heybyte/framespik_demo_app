# Framespik C³ Cloud (Vercel)

The live cloud the phone app uploads to, and the gallery page your friends open.

- `api/v1.js`: the phone's API (`/v1/health`, `/v1/events/<event>/uploads`, `/v1/events/<event>/complete`) and the gallery's data (`/v1/events`, `/v1/events/<event>`).
- `lib/store.js`: storage in **Vercel Blob**, under `events/<eventId>/…` (same layout as DemoCloud).
- `index.html`: the gallery: events, then photos, people and face boxes with each face's scan data.

The photo files never pass through the Vercel function (it only accepts request bodies up to 4.5 MB). For each file the phone asks `/uploads`, gets a short-lived Blob token that allows only that one path, and sends the file straight to Blob.

Test setup: no sign-in, so anyone with the app can upload. Blob's free Hobby allowance is 1 GB of storage a month.

## Deploy (once)

1. Make a free account at vercel.com.
2. On the PC:
   ```
   cd C:\fpk\c3\cloud
   npx vercel login
   npx vercel --prod
   ```
   Accept the suggested settings (framework: Other). Note the address it prints, e.g. `https://framespik-c3-cloud.vercel.app`.
3. In the Vercel dashboard, open the project → **Storage** → **Create** → **Blob**:
   - Name: `framespik-c3`
   - Access: **Public**
   - Connect it to this project, all environments.

   This adds the `BLOB_READ_WRITE_TOKEN` setting to the project. It stays in Vercel; never copy it into code.
4. Deploy again so the function sees the token:
   ```
   npx vercel --prod
   ```
5. Check it: open `https://<your address>/v1/health`. It should show `{"ok":true,"name":"Framespik Cloud","mode":"live"}`, and `https://<your address>/` should show the gallery ("Nothing uploaded yet").

## Point the app at it

In `src/config/cloud.js`, set `DEFAULT_CLOUD_URL` to your address (https, no slash at the end). Then build the APK you share (see the main README).
