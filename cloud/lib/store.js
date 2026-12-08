/*
 * Framespik C³ cloud: everything stored in Vercel Blob, under events/<eventId>/…
 * (same layout as DemoCloud on the PC):
 *   event.json, people.json, manifest.json
 *   photos/<photoId>/<DSC01234.JPG | .ARW>, scan.json, cull.json, edit.json, edit.jpg, crops/<n>.jpg
 *   session.json (whole-shoot stars and buckets)
 *
 * Files never pass through this function (Vercel caps request bodies at 4.5 MB): the phone asks
 * for an upload target, then sends the file straight to Blob with a short-lived client token
 * that only allows that one path.
 */
import { issueSignedToken, list, parseStoreIdFromDelegationToken, presignUrl, put } from '@vercel/blob';
import { generateClientTokenFromReadWriteToken } from '@vercel/blob/client';

const SAFE_PART = /^[A-Za-z0-9._-]+$/;
const MAX_FILE_BYTES = 200 * 1024 * 1024;
const TOKEN_VALID_MS = 15 * 60 * 1000;
// Blob's upload API version, as used by @vercel/blob 2.9.0 (pinned in package.json).
const BLOB_API_VERSION = '13';
const BLOB_API_URL = 'https://vercel.com/api/blob';
// Overwritten JSON (people.json, scan.json) should not be served stale for long.
const CACHE_SECONDS = '60';

export class BadRequest extends Error {}

export function checkPart(part, what) {
  if (typeof part !== 'string' || !SAFE_PART.test(part) || part === '.' || part === '..') {
    throw new BadRequest(`bad ${what}`);
  }
  return part;
}

function checkPath(path) {
  if (typeof path !== 'string' || !path) {
    throw new BadRequest('bad path');
  }
  const parts = path.split('/');
  if (parts.length > 4) {
    throw new BadRequest('bad path');
  }
  parts.forEach(part => checkPart(part, 'path'));
  return path;
}

function contentTypeOf(path) {
  const lower = path.toLowerCase();
  if (lower.endsWith('.jpg') || lower.endsWith('.jpeg')) {
    return 'image/jpeg';
  }
  if (lower.endsWith('.json')) {
    return 'application/json';
  }
  if (lower.endsWith('.xmp')) {
    return 'application/rdf+xml';
  }
  return 'application/octet-stream';
}

function storeIdOf(token) {
  return token.split('_')[3] || '';
}

/**
 * How this deployment reaches Blob: a read-write token (older store connection), or Vercel's own
 * project login (OIDC, newer connections). Shown by /v1/health; never the values themselves.
 */
export function authMode() {
  if (process.env.BLOB_READ_WRITE_TOKEN) {
    return 'readWriteToken';
  }
  if (process.env.VERCEL_OIDC_TOKEN || process.env.BLOB_STORE_ID) {
    return 'oidc';
  }
  return 'none';
}

function putHeaders(contentType, bytes, storeId) {
  return {
    'x-api-version': BLOB_API_VERSION,
    'x-vercel-blob-store-id': storeId,
    'x-vercel-blob-access': 'public',
    'x-add-random-suffix': '0',
    'x-allow-overwrite': '1',
    'x-cache-control-max-age': CACHE_SECONDS,
    'x-content-type': contentType,
    'x-content-length': String(bytes),
    'content-type': contentType,
  };
}

// Read-write token: a client token limited to this one path.
async function tokenTarget(pathname, bytes, contentType) {
  const clientToken = await generateClientTokenFromReadWriteToken({
    pathname,
    maximumSizeInBytes: bytes,
    allowOverwrite: true,
    addRandomSuffix: false,
    validUntil: Date.now() + TOKEN_VALID_MS,
  });
  return {
    method: 'PUT',
    url: `${BLOB_API_URL}/?${new URLSearchParams({ pathname }).toString()}`,
    headers: { authorization: `Bearer ${clientToken}`, ...putHeaders(contentType, bytes, storeIdOf(clientToken)) },
  };
}

// OIDC: a presigned PUT url for this one path (no bearer token travels to the phone).
async function presignedTarget(pathname, bytes, contentType) {
  const validUntil = Date.now() + TOKEN_VALID_MS;
  const signed = await issueSignedToken({ pathname, operations: ['put'], validUntil });
  const { presignedUrl } = await presignUrl(signed, {
    operation: 'put',
    pathname,
    access: 'public',
    validUntil,
    maximumSizeInBytes: bytes,
    allowOverwrite: true,
    addRandomSuffix: false,
    cacheControlMaxAge: Number(CACHE_SECONDS),
  });
  return {
    method: 'PUT',
    url: presignedUrl,
    headers: putHeaders(contentType, bytes, parseStoreIdFromDelegationToken(signed.delegationToken)),
  };
}

/** Where and how the phone sends one file: { method, url, headers }. */
export async function uploadTarget(eventId, path, size) {
  checkPart(eventId, 'event');
  checkPath(path);
  const bytes = Number(size);
  if (!Number.isFinite(bytes) || bytes <= 0 || bytes > MAX_FILE_BYTES) {
    throw new BadRequest('bad size');
  }
  const pathname = `events/${eventId}/${path}`;
  const contentType = contentTypeOf(path);
  return authMode() === 'readWriteToken'
    ? tokenTarget(pathname, bytes, contentType)
    : presignedTarget(pathname, bytes, contentType);
}

export async function writeManifest(eventId, summary) {
  checkPart(eventId, 'event');
  const body = JSON.stringify({ ...summary, receivedAt: Date.now() }, null, 2);
  await put(`events/${eventId}/manifest.json`, body, {
    access: 'public',
    addRandomSuffix: false,
    allowOverwrite: true,
    contentType: 'application/json',
    cacheControlMaxAge: Number(CACHE_SECONDS),
  });
}

async function listAll(prefix) {
  const blobs = [];
  let cursor;
  do {
    const page = await list({ prefix, cursor, limit: 1000 });
    blobs.push(...page.blobs);
    cursor = page.hasMore ? page.cursor : undefined;
  } while (cursor);
  return blobs;
}

async function readJson(url) {
  try {
    const response = await fetch(url, { cache: 'no-store' });
    return response.ok ? await response.json() : null;
  } catch (e) {
    return null;
  }
}

/** Every event: name, counts, whether it is complete. */
export async function listEvents() {
  const folders = await list({ prefix: 'events/', mode: 'folded', limit: 1000 });
  const ids = (folders.folders || []).map(folder => folder.split('/')[1]).filter(Boolean);
  return Promise.all(
    ids.map(async id => {
      const blobs = await listAll(`events/${id}/`);
      const byName = name => blobs.find(blob => blob.pathname === `events/${id}/${name}`);
      const event = byName('event.json') ? await readJson(byName('event.json').url) : null;
      const manifest = byName('manifest.json') ? await readJson(byName('manifest.json').url) : null;
      const photoIds = new Set(blobs.map(blob => blob.pathname.split('/')).filter(p => p[2] === 'photos').map(p => p[3]));
      return {
        id,
        name: event?.name || id,
        device: event?.device || '',
        photos: photoIds.size,
        isComplete: Boolean(manifest),
        manifest,
        uploadedAt: event?.uploadedAt || 0,
      };
    }),
  );
}

/** One event: its photos (file URLs, face counts) and people (cover crop URLs). */
export async function readEvent(eventId) {
  checkPart(eventId, 'event');
  const blobs = await listAll(`events/${eventId}/`);
  const urlOf = path => blobs.find(blob => blob.pathname === `events/${eventId}/${path}`)?.url || '';
  const photos = new Map();
  blobs.forEach(blob => {
    const parts = blob.pathname.split('/');
    if (parts[2] !== 'photos' || !parts[3]) {
      return;
    }
    const photo = photos.get(parts[3]) || { id: parts[3], files: {}, crops: {} };
    if (parts[4] === 'crops' && parts[5]) {
      photo.crops[parts[5]] = blob.url;
    } else if (parts[4]) {
      photo.files[parts[4]] = { url: blob.url, size: blob.size };
    }
    photos.set(parts[3], photo);
  });
  const scans = await Promise.all(
    [...photos.values()].map(photo => (photo.files['scan.json'] ? readJson(photo.files['scan.json'].url) : null)),
  );
  const list = [...photos.values()].map((photo, i) => {
    const scan = scans[i];
    const record = scan?.photo || {};
    return {
      ...photo,
      jpegUrl: record.jpegName ? photo.files[record.jpegName]?.url || '' : '',
      rawName: record.rawName || '',
      receivedAt: record.receivedAt || 0,
      starRating: record.stars ?? record.starRating ?? null,
      flag: record.flag || '',
      cullRole: record.cullRole || '',
      bucket: record.bucket || '',
      cullReason: record.reason || '',
      isBurstWinner: Boolean(record.isBurstWinner),
      burstId: record.burstId || '',
      burstIndex: record.burstIndex ?? null,
      burstSize: record.burstSize ?? null,
      editUrl: photo.files['edit.jpg']?.url || '',
      xmpUrl: photo.files['edit.xmp']?.url || '',
      isComplete: Boolean(scan),
      WH: scan?.WH || null,
      faces: (scan?.faces || []).map(face => ({
        index: face.index,
        facePosition: face.facePosition,
        personId: face.personId || '',
        qualityScore: face.qualityScore,
        detConf: face.detConf,
        sharpness: face.sharpness,
        yawRatio: face.yawRatio,
        rollTan: face.rollTan,
        isCleanReference: face.isCleanReference,
        isGadget: face.isGadget,
        embeddingSize: (face.embedding || []).length,
        cropUrl: face.crop ? photo.crops[face.crop.split('/').pop()] || '' : '',
      })),
    };
  });
  list.sort((a, b) => b.receivedAt - a.receivedAt);
  const people = (await readJson(urlOf('people.json'))) || { people: [] };
  return {
    id: eventId,
    event: (await readJson(urlOf('event.json'))) || {},
    manifest: await readJson(urlOf('manifest.json')),
    photos: list,
    people: (people.people || []).map(person => ({
      id: person.id,
      faceCount: person.faceCount,
      photoIds: person.photoIds || [],
      coverUrl: person.coverCrop ? urlOf(person.coverCrop) : '',
    })),
    session: (await readJson(urlOf('session.json'))) || null,
  };
}
