/*
 * The phone's copy of the desktop edit rules against the desktop's own helpers.
 * Usage: node compare_edit_rules.js <desktop react/src> <phone desktopEditRules.js>
 */
const path = require('path');
const fs = require('fs');
const babel = require('@babel/core');
const commonjs = require('@babel/plugin-transform-modules-commonjs');

const [desktopSrc, phoneRules] = process.argv.slice(2);
const out = fs.mkdtempSync(path.join(require('os').tmpdir(), 'edit-rules-'));
const tool = path.join(desktopSrc, 'screens/Addons/Tools/photoCulling');

function convert(from, to) {
  let code = babel.transformSync(fs.readFileSync(from, 'utf8'), {
    babelrc: false,
    configFile: false,
    filename: from,
    plugins: [commonjs],
  }).code;
  code = code.replace(/require\("@[^"]*"\)/g, '({})');
  fs.mkdirSync(path.dirname(to), { recursive: true });
  fs.writeFileSync(to, code);
}

convert(path.join(tool, 'constants.js'), path.join(out, 'desk/constants.js'));
convert(path.join(tool, 'helpers.js'), path.join(out, 'desk/helpers.js'));
convert(path.join(tool, 'editCopy.js'), path.join(out, 'desk/editCopy.js'));
convert(phoneRules, path.join(out, 'phone/desktopEditRules.js'));
const desk = require(path.join(out, 'desk/helpers.js'));
const copy = require(path.join(out, 'desk/editCopy.js'));
const phone = require(path.join(out, 'phone/desktopEditRules.js'));

let checks = 0;
let bad = 0;
function same(label, a, b) {
  checks += 1;
  const x = JSON.stringify(a);
  const y = JSON.stringify(b);
  if (x !== y) {
    bad += 1;
    if (bad < 12) console.log('DIFFERS', label, '\n  desktop', y.slice(0, 400), '\n  phone  ', x.slice(0, 400));
  }
}

for (const id of ['H', 'M', 'L', 'x', '']) same(`colorEngineStrength ${id}`, phone.colorEngineStrength(id), desk.colorEngineStrength(id));

const grades = [
  { strength: 100, exposure: 7, contrast: 12, warmth: -8, profile: 'color' },
  { strength: 50, profile: 'monochrome', grayMixer: { red: 10, blue: -22 }, profileOn: true },
  { strength: 100, profileOn: false, contrast: 20, lightOn: false, clarity: 15 },
  { strength: 80, vignette: -20, grain: 14, effectsOn: true, vignetteMid: 40, grainSize: 30 },
  { strength: 100, hsl: { red: { hue: 10, saturation: -5, luminance: 0 } }, hslOn: true },
  { strength: 100, grading: { shadows: { hue: 30, sat: 12, lum: 0 }, blending: 60, balance: -10 } },
  { strength: 100, sharpen: 40, sharpenRadius: 1.2, detailOn: true },
  { strength: 0 },
  null,
];
for (const grade of grades) {
  same(`engineGrade ${JSON.stringify(grade)}`, phone.engineGrade(grade), desk.engineGrade(grade));
  same(`developPayload ${JSON.stringify(grade)}`, phone.developPayload(grade), desk.developPayload(grade));
  same(`developPayload no crop ${JSON.stringify(grade)}`, phone.developPayload(grade, { withCrop: false }), desk.developPayload(grade, { withCrop: false }));
  same(`masksPayload ${JSON.stringify(grade)}`, phone.masksPayload(grade), desk.masksPayload(grade));
  same(`cropPayload ${JSON.stringify(grade)}`, phone.cropPayload(grade), desk.cropPayload(grade));
  same(`curvePayload ${JSON.stringify(grade)}`, phone.curvePayload(grade), desk.curvePayload(grade));
}
const copied = { strength: 100, exposure: 4, crop: [0, 0, 1000, 1000, 0], preset: 'builtin-a' };
same('copyEdit', phone.copyEdit(copied), copy.copyEdit(copied));
same('pastedEdit', phone.pastedEdit({ crop: [1, 2, 3, 4, 5] }, copied), copy.pastedEdit({ crop: [1, 2, 3, 4, 5] }, copied));
same('presetEdit', phone.presetEdit({ warmth: 3 }, { contrast: 10 }, 'builtin-x'), copy.presetEdit({ warmth: 3 }, { contrast: 10 }, 'builtin-x'));
same('presetBase', phone.presetBase(), copy.presetBase());
console.log(`${checks} checks, ${bad} differ`);
console.log(`TOTAL differences: ${bad}`);
process.exit(bad ? 1 : 0);
