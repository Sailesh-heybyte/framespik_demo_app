/* eslint-env node */
/*
 * DemoCloud: the test-mode cloud. Runs on the PC and keeps what the phone uploads in a folder.
 *
 *   node scripts/demo-cloud.js                 → C:\fpk\DemoCloud (next to the project), port 8090
 *   node scripts/demo-cloud.js --dir D:\Cloud --port 8090
 *
 * The phone reaches it over the USB cable after:   adb -d reverse tcp:8090 tcp:8090
 * Open http://localhost:8090 on the PC to see what arrived.
 *
 * Protocol (the live cloud on Vercel, cloud/, speaks the same):
 *   GET  /v1/health
 *   POST /v1/events/<event>/uploads        { path, size, sha256 } → { method, url, headers }
 *   PUT  /v1/events/<event>/files/<path>   (the url above) X-Content-Sha256 = hex of the body (checked)
 *   POST /v1/events/<event>/complete       summary JSON → manifest.json
 */
const crypto = require('crypto');
const fs = require('fs');
const http = require('http');
const path = require('path');

function argument(name, fallback) {
  const index = process.argv.indexOf(`--${name}`);
  return index > 0 && process.argv[index + 1] ? process.argv[index + 1] : fallback;
}

const ROOT = path.resolve(argument('dir', path.join(__dirname, '..', '..', 'DemoCloud')));
const PORT = Number(argument('port', '8090'));
const SAFE_PART = /^[A-Za-z0-9._-]+$/;

fs.mkdirSync(ROOT, { recursive: true });

function log(text) {
  const time = new Date().toLocaleTimeString();
  process.stdout.write(`${time}  ${text}\n`);
}

function send(response, status, body, contentType = 'application/json') {
  const text = typeof body === 'string' ? body : JSON.stringify(body);
  response.writeHead(status, { 'Content-Type': contentType, 'Content-Length': Buffer.byteLength(text) });
  response.end(text);
}

// "a/b/c.jpg" → absolute path inside ROOT/<event>, or null if any part is unsafe.
function safePath(eventId, relative) {
  const parts = [eventId, ...relative.split('/')].map(part => decodeURIComponent(part));
  if (!parts.length || parts.some(part => !SAFE_PART.test(part) || part === '.' || part === '..')) {
    return null;
  }
  const target = path.join(ROOT, ...parts);
  return target.startsWith(ROOT + path.sep) ? target : null;
}

function megabytes(bytes) {
  return `${(bytes / 1024 / 1024).toFixed(1)} MB`;
}

function receiveFile(request, response, target, label) {
  const expected = String(request.headers['x-content-sha256'] || '').toLowerCase();
  const partFile = `${target}.part`;
  fs.mkdirSync(path.dirname(target), { recursive: true });
  const hash = crypto.createHash('sha256');
  const out = fs.createWriteStream(partFile);
  let bytes = 0;
  request.on('data', chunk => {
    hash.update(chunk);
    bytes += chunk.length;
  });
  request.pipe(out);
  out.on('finish', () => {
    const actual = hash.digest('hex');
    if (expected && expected !== actual) {
      fs.rmSync(partFile, { force: true });
      log(`✗ ${label}  checksum mismatch`);
      send(response, 422, { error: 'checksum mismatch' });
      return;
    }
    fs.renameSync(partFile, target);
    log(`✓ ${label}  ${megabytes(bytes)}`);
    send(response, 201, { bytes, sha256: actual });
  });
  request.on('aborted', () => {
    out.destroy();
    fs.rmSync(partFile, { force: true });
    log(`✗ ${label}  connection dropped`);
  });
}

function readJson(file) {
  try {
    return JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch (e) {
    return null;
  }
}

function escapeHtml(text) {
  return String(text).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
}

// A plain page on the PC: every event and what arrived for it.
function indexPage() {
  const events = fs
    .readdirSync(ROOT, { withFileTypes: true })
    .filter(entry => entry.isDirectory())
    .map(entry => {
      const dir = path.join(ROOT, entry.name);
      const event = readJson(path.join(dir, 'event.json')) || {};
      const manifest = readJson(path.join(dir, 'manifest.json'));
      const people = readJson(path.join(dir, 'people.json'));
      const photosDir = path.join(dir, 'photos');
      const photos = fs.existsSync(photosDir) ? fs.readdirSync(photosDir) : [];
      const rows = photos
        .map(id => {
          const scan = readJson(path.join(photosDir, id, 'scan.json'));
          const files = fs.readdirSync(path.join(photosDir, id)).filter(name => !name.endsWith('.part'));
          const faces = scan ? scan.faces.length : '…';
          const record = (scan && scan.photo) || {};
          const cull = record.starRating ? `${record.starRating}★ ${record.cullRole || ''} ${record.bucket || ''}` : '…';
          return `<tr><td>${escapeHtml(id)}</td><td>${faces}</td><td>${escapeHtml(cull)}</td><td>${escapeHtml(files.join(', '))}</td></tr>`;
        })
        .join('');
      const peopleCount = people && people.people ? people.people.length : 0;
      const status = manifest ? 'complete' : 'uploading or partial';
      return `<h2>${escapeHtml(event.name || entry.name)}</h2>
        <p>${photos.length} photos · ${peopleCount} people · ${status}</p>
        <table><tr><th>Photo</th><th>Faces</th><th>Cull</th><th>Files</th></tr>${rows}</table>`;
    })
    .join('');
  return `<!doctype html><meta charset="utf-8"><title>DemoCloud</title>
    <style>body{font:14px system-ui;margin:32px;color:#0b0b0b}td,th{padding:4px 12px;text-align:left;border-bottom:1px solid #ebebeb}
    th{color:#6f6f6f;font-weight:500}h2{margin-top:32px}</style>
    <h1>DemoCloud</h1><p>${escapeHtml(ROOT)}</p>${events || '<p>Nothing uploaded yet.</p>'}`;
}

const server = http.createServer((request, response) => {
  const url = new URL(request.url, 'http://localhost');
  const parts = url.pathname.split('/').filter(Boolean);

  if (request.method === 'GET' && url.pathname === '/') {
    send(response, 200, indexPage(), 'text/html; charset=utf-8');
    return;
  }
  if (request.method === 'GET' && url.pathname === '/v1/health') {
    send(response, 200, { ok: true, name: 'DemoCloud', mode: 'test' });
    return;
  }
  // /v1/events/<event>/files/<path…>
  if (request.method === 'PUT' && parts[0] === 'v1' && parts[1] === 'events' && parts[3] === 'files') {
    const relative = parts.slice(4).join('/');
    const target = safePath(parts[2], relative);
    if (!target || !relative) {
      send(response, 400, { error: 'bad path' });
      return;
    }
    receiveFile(request, response, target, `${decodeURIComponent(parts[2])}/${decodeURIComponent(relative)}`);
    return;
  }
  // /v1/events/<event>/uploads → where to send one file (here: this server's own PUT url)
  if (request.method === 'POST' && parts[0] === 'v1' && parts[1] === 'events' && parts[3] === 'uploads') {
    let body = '';
    request.on('data', chunk => {
      body += chunk;
    });
    request.on('end', () => {
      const ask = readJsonText(body);
      const relative = String(ask.path || '');
      if (!safePath(parts[2], relative) || !relative) {
        send(response, 400, { error: 'bad path' });
        return;
      }
      const encoded = relative.split('/').map(encodeURIComponent).join('/');
      send(response, 200, {
        method: 'PUT',
        url: `http://${request.headers.host}/v1/events/${parts[2]}/files/${encoded}`,
        headers: { 'X-Content-Sha256': String(ask.sha256 || '') },
      });
    });
    return;
  }
  // /v1/events/<event>/complete
  if (request.method === 'POST' && parts[0] === 'v1' && parts[1] === 'events' && parts[3] === 'complete') {
    const target = safePath(parts[2], 'manifest.json');
    if (!target) {
      send(response, 400, { error: 'bad event' });
      return;
    }
    let body = '';
    request.on('data', chunk => {
      body += chunk;
    });
    request.on('end', () => {
      const summary = readJsonText(body);
      fs.mkdirSync(path.dirname(target), { recursive: true });
      fs.writeFileSync(target, JSON.stringify({ ...summary, receivedAt: Date.now() }, null, 2));
      const cull = summary.cull || {};
      const cullLine = cull.Best == null ? '' : `, cull ${cull.Best} best / ${cull.Review || 0} review / ${cull.Rejected || 0} rejected`;
      log(`★ event complete: ${summary.photos} photos, ${summary.faces} faces, ${summary.people} people${cullLine}`);
      send(response, 200, { ok: true });
    });
    return;
  }
  send(response, 404, { error: 'not found' });
});

function readJsonText(text) {
  try {
    return JSON.parse(text);
  } catch (e) {
    return {};
  }
}

server.listen(PORT, '0.0.0.0', () => {
  log(`DemoCloud is listening on port ${PORT}`);
  log(`Saving to ${ROOT}`);
  log(`Phone over USB: adb -d reverse tcp:${PORT} tcp:${PORT}   then the app uses http://127.0.0.1:${PORT}`);
  log(`See what arrived: http://localhost:${PORT}`);
});
