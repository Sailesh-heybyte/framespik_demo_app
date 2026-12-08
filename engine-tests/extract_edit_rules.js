// Builds src/edit/desktopEditRules.js from the desktop source, declaration by declaration.
// Usage: node extract_edit_rules.js <desktop react/src> <out.js>
const fs = require('fs');
const path = require('path');
const parser = require('@babel/parser');

const [desktopSrc, outFile] = process.argv.slice(2);
const tool = path.join(desktopSrc, 'screens/Addons/Tools/photoCulling');
const wanted = [
  ['constants.js', ['COLOR_STRENGTHS', 'EDIT_PROFILES', 'EDIT_PROFILE_BIAS', 'EDIT_BASE_PROFILES', 'EDIT_LIGHT',
    'EDIT_PRESENCE', 'EDIT_WB_SLIDERS', 'EDIT_CARRIED', 'CROP_ASPECTS', 'HSL_CENTERS', 'EDIT_GROUP_KEYS',
    'PORTRAIT_GROUPS', 'PORTRAIT_CONTROLS']],
  ['editCopy.js', ['SLIDER_KEYS', 'BASE_GRADE', 'OWN_FRAMING', 'NOT_COPIED', 'sliderZeros', 'presetBase', 'copyEdit',
    'framingOf', 'pastedEdit', 'presetEdit']],
  ['editSliders/editSlidersConfig.js', ['AUTO_FAILED', 'OPEN_AT_START', 'HSL_COLORS', 'GRADE_REGIONS',
    'RAINBOW', 'PRESET_USER_GROUP_NAMES', 'CURVE_PAD', 'MASK_SLIDER_ROWS']],
  ['editSliders/editValueFormat.js', ['lookLabel', 'flattenGroups', 'orderPresetGroups', 'clamp01', 'formatExposure',
    'formatFixed', 'formatIso', 'formatFocal', 'formatAperture', 'formatShutter']],
  ['helpers.js', ['clampGrade', 'HSL_NAMES', 'developNumber', 'colorEngineStrength', 'engineGrade', 'developPayload', 'MASK_SLIDERS',
    'masksPayload', 'sliderOr', 'extraParts', 'cropNumber', 'cropOf', 'cropIsWhole', 'cropPayload', 'CURVE_CHANNELS', 'curvePayload']],
];

function declaredName(node) {
  const decl = node.type.startsWith('Export') ? node.declaration : node;
  if (!decl) return null;
  if (decl.type === 'FunctionDeclaration') return decl.id.name;
  if (decl.type === 'VariableDeclaration') return decl.declarations[0].id.name;
  return null;
}

const parts = [];
for (const [file, names] of wanted) {
  const source = fs.readFileSync(path.join(tool, file), 'utf8');
  const ast = parser.parse(source, { sourceType: 'module', plugins: ['jsx'] });
  for (const name of names) {
    const node = ast.program.body.find(item => declaredName(item) === name);
    if (!node) throw new Error(`${name} not found in ${file}`);
    const start = node.leadingComments?.length ? node.leadingComments[0].start : node.start;
    parts.push(source.slice(start, node.end));
  }
}
const head = `/*
 * The desktop's edit-panel rules, copied from Framespik desktop v5.0.3 so the phone sends
 * exactly what the desktop sends for the same sliders. Generated, declaration by declaration, by
 * engine-tests/extract_edit_rules.js from resources/react/src/screens/Addons/Tools/photoCulling/
 * (constants.js, helpers.js, editCopy.js, editSliders/editSlidersConfig.js). Do not edit by hand:
 * engine-tests/compare_edit_rules.js checks this copy against the desktop's own files.
 */

`;
fs.mkdirSync(path.dirname(outFile), { recursive: true });
fs.writeFileSync(outFile, `${head}${parts.join('\n\n')}\n`);
console.log(`${parts.length} declarations written`);
