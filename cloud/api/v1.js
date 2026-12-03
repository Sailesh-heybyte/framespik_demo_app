/*
 * The phone's cloud API (same paths as DemoCloud on the PC; vercel.json sends /v1/* here):
 *   GET  /v1/health
 *   POST /v1/events/<event>/uploads    { path, size, sha256 } → { method, url, headers }: the phone
 *                                      then sends the file there itself (straight to Blob)
 *   POST /v1/events/<event>/complete   summary → manifest.json
 * And for the gallery page:
 *   GET  /v1/events                    every event
 *   GET  /v1/events/<event>            its photos, faces and people
 *
 * Test setup, as decided: no sign-in, anyone with the app can upload.
 */
import { BadRequest, authMode, listEvents, readEvent, uploadTarget, writeManifest } from '../lib/store.js';

function send(res, status, body) {
  res.status(status).setHeader('Cache-Control', 'no-store').json(body);
}

function bodyOf(req) {
  if (req.body && typeof req.body === 'object') {
    return req.body;
  }
  try {
    return JSON.parse(req.body || '{}');
  } catch (e) {
    throw new BadRequest('bad JSON');
  }
}

export default async function handler(req, res) {
  const route = String(req.query.route || '')
    .split('/')
    .filter(Boolean);
  try {
    if (req.method === 'GET' && route[0] === 'health' && route.length === 1) {
      send(res, 200, { ok: true, name: 'Framespik Cloud', mode: 'live', storage: authMode() });
      return;
    }
    if (route[0] === 'events' && route.length === 1 && req.method === 'GET') {
      send(res, 200, { events: await listEvents() });
      return;
    }
    if (route[0] === 'events' && route.length === 2 && req.method === 'GET') {
      send(res, 200, await readEvent(route[1]));
      return;
    }
    if (route[0] === 'events' && route[2] === 'uploads' && route.length === 3 && req.method === 'POST') {
      const body = bodyOf(req);
      send(res, 200, await uploadTarget(route[1], body.path, body.size));
      return;
    }
    if (route[0] === 'events' && route[2] === 'complete' && route.length === 3 && req.method === 'POST') {
      await writeManifest(route[1], bodyOf(req));
      send(res, 200, { ok: true });
      return;
    }
    send(res, 404, { error: 'not found' });
  } catch (e) {
    if (e instanceof BadRequest) {
      send(res, 400, { error: e.message });
      return;
    }
    // Never log or return tokens: only the error's message, which the phone shows to help debug.
    const message = String(e?.message || e).replace(/vercel_blob_\w+/g, '[token]');
    console.error('cloud error:', message);
    send(res, 500, { error: 'cloud error', detail: message.slice(0, 300) });
  }
}
