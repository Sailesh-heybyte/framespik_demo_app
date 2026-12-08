/*
 * The phone's copy of the desktop culling rules (src/cull/desktopRules.js) against the
 * desktop's own helpers.js, on a real finish_session result and every plan setting.
 * Usage: node compare_rules.js <desktop react/src> <phone desktopRules.js> <session.json>
 */
const path = require('path');
const fs = require('fs');
const babel = require('@babel/core');
const commonjs = require('@babel/plugin-transform-modules-commonjs');

const [desktopSrc, phoneRules, sessionFile] = process.argv.slice(2);
// Every file is turned into CommonJS before anything is required, so no loader hook is needed.
const out = fs.mkdtempSync(path.join(require('os').tmpdir(), 'rules-'));
const tool = path.join(desktopSrc, 'screens/Addons/Tools/photoCulling');
function convert(from, to) {
  let code = babel.transformSync(fs.readFileSync(from, 'utf8'), {
    babelrc: false,
    configFile: false,
    filename: from,
    plugins: [commonjs],
  }).code;
  code = code
    .replace(/require\("@utils\/tools\/cullActivity"\)/g, '({ cullStage: () => "" })')
    .replace(/require\("@api\/local\/workspaceJobs"\)/g, '({ getWorkspaceLocalThumbnailUrl: () => "" })')
    .replace(/require\("@[^"]*"\)/g, '({})');
  fs.mkdirSync(path.dirname(to), { recursive: true });
  fs.writeFileSync(to, code);
}
convert(path.join(tool, 'constants.js'), path.join(out, 'desk/constants.js'));
convert(path.join(tool, 'helpers.js'), path.join(out, 'desk/helpers.js'));
convert(path.join(tool, 'cullStep/cullStepFilters.js'), path.join(out, 'desk/cullStep/cullStepFilters.js'));
convert(phoneRules, path.join(out, 'phone/desktopRules.js'));
const desk = require(path.join(out, 'desk/helpers.js'));
const filters = require(path.join(out, 'desk/cullStep/cullStepFilters.js'));
const phone = require(path.join(out, 'phone/desktopRules.js'));
const images = JSON.parse(fs.readFileSync(sessionFile, 'utf8')).images;

let checks = 0;
let bad = 0;
function same(label, a, b) {
  checks += 1;
  const x = JSON.stringify(a);
  const y = JSON.stringify(b);
  if (x !== y) {
    bad += 1;
    if (bad < 10) console.log('DIFFERS', label, '\n  desktop', y.slice(0, 300), '\n  phone  ', x.slice(0, 300));
  }
}
const plans = [];
for (const strength of ['extreme', 'few', 'standard', 'more']) {
  for (const detectHighlights of [true, false]) plans.push({ mode: 'auto', strength, detectHighlights });
}
for (const targetPercent of [10, 25, 30, 45, 60]) {
  for (const detectHighlights of [true, false]) {
    plans.push({ mode: 'target', targetPercent, detectHighlights, targetCount: desk.targetCountFor(targetPercent, images.length) });
  }
}
for (const plan of plans) {
  same(`bucketsForPlan ${JSON.stringify(plan)}`, [...phone.bucketsForPlan(images, plan)], [...desk.bucketsForPlan(images, plan)]);
}
for (const image of images) {
  for (const bucket of ['highlight', 'selected', 'maybe', 'duplicate', 'blurry', 'closedEyes']) {
    same(`warningFor ${image.fileName} ${bucket}`, phone.warningFor(image, bucket), desk.warningFor(image, bucket));
  }
  same(`hasClosedFace ${image.fileName}`, phone.hasClosedFace(image), desk.hasClosedFace(image));
  same(`imageBucket ${image.fileName}`, phone.imageBucket(image), desk.imageBucket(image));
  same(`compositionKind ${image.fileName}`, phone.compositionKind(image), filters.compositionKind(image));
  same(`orientationKind ${image.fileName}`, phone.orientationKind(image), filters.orientationKind(image));
}
for (const sort of ['capture', 'name', 'duplicates', 'rank']) {
  same(`sortPhotos ${sort}`, phone.sortPhotos(images, sort).map(r => r.fileName), desk.sortPhotos(images, sort).map(r => r.fileName));
}
for (const shoot of ['', 'Wedding', 'Haldi', 'New Born Baby Photoshoot', 'newborn', 'Product Photoshoot']) {
  for (const eyesChoice of ['', 'on', 'off']) {
    const plan = { shootType: shoot, eyesChoice };
    same(`eyesChecked ${shoot} ${eyesChoice}`, phone.eyesChecked(plan), desk.eyesChecked(plan));
  }
}
for (const id of ['H', 'M', 'L', 'x']) same(`engineLevel ${id}`, phone.engineLevel(id), desk.engineLevel(id));
console.log(`${images.length} images, ${checks} checks, ${bad} differ`);
process.exit(bad ? 1 : 0);
