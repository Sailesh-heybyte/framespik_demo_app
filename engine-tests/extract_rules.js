// Builds src/cull/desktopRules.js from the desktop source, declaration by declaration.
// Usage: node extract_rules.js <desktop react/src> <out.js>
const fs = require('fs');
const path = require('path');
const parser = require('@babel/parser');

const [desktopSrc, outFile] = process.argv.slice(2);
const tool = path.join(desktopSrc, 'screens/Addons/Tools/photoCulling');
const wanted = [
  ['constants.js', ['SHOOT_TYPES', 'CLOSED_EYES_EXPECTED', 'STRENGTHS', 'DETECTIONS', 'STRICTNESS_STOPS',
    'SELECTION_STOPS', 'TARGET_MIN', 'TARGET_MAX', 'DEFAULT_PLAN', 'BUCKETS', 'FILTER_GROUPS', 'ALL_BUCKETS', 'SORTS']],
  ['cullStep/cullStepFilters.js', ['RESULT_ORDER', 'ORIENTATION_FILTERS', 'COMPOSITION_FILTERS', 'faceTotal',
    'peopleInFrame', 'compositionKind', 'orientationKind']],
  ['helpers.js', ['resolveShootType', 'closedEyesExpected', 'eyesChecked', 'engineLevel', 'clampTarget',
    'targetCountFor', 'KEEPER_BUCKETS', 'joinNotes', 'warningFor', 'hasClosedFace', 'imageBucket', 'HELD_BACK',
    'imageKey', 'rankOf', 'bucketsForPlan', 'ensureGroupKeeper', 'nameCompare', 'sortPhotos']],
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
 * The desktop's culling rules, copied from Framespik desktop v5.0.3 so the phone shows
 * exactly what the desktop shows for the same cull. Generated, declaration by declaration, by
 * engine-tests/extract_rules.js from resources/react/src/screens/Addons/Tools/photoCulling/
 * (constants.js, helpers.js, cullStep/cullStepFilters.js). Do not edit by hand:
 * engine-tests/compare_rules.js checks this copy against the desktop's own files.
 */

`;
fs.writeFileSync(outFile, `${head}${parts.join('\n\n')}\n`);
console.log(`${parts.length} declarations written`);
