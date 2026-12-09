// Edit-screen copy for the desktop Colour step (ColorStep.jsx, colorStepConfig.jsx).
// Integrator I5 merges this object into src/i18n/en.js. Keys already in en.js are not repeated.
// EDIT_ENABLED stays false until the host compares pass. I5 turns the screen on from index.jsx.

export const EDIT_ENABLED = false;

const copy = {
  editAuto: 'Auto',
  editAutoReading: 'Reading…',
  editAutoHelp:
    'Auto looks at this photo\'s light, colours and skin tones and fixes them for you. Then pick the look you like: Natural or B&W.',
  editAutoAll: 'Auto all {count}',
  editAutoContinue: 'Continue Auto ({done} of {total})',
  editAutoDone: 'Auto done · {edited} edited',
  editAutoDoneKept: 'Auto done · {edited} edited, {kept} kept',
  editAutoStop: 'Stop',
  editAutoReadingEvent: 'Reading the event…',
  editAutoOf: '{done} of {total}',
  editAutoStyleNatural: 'Natural',
  editAutoStyleNaturalHint: 'Clean, true colour and skin',
  editAutoStyleBw: 'B&W',
  editAutoStyleBwHint: 'Black and white',
  editAutoReset: 'Reset grade',
  editCompare: 'Compare',
  editCompareSplit: 'Split',
  editCompareBefore: 'Before',
  editCompareAfter: 'After',
  editAfterPreset: 'Preset',
  editAfterAi: 'AI Edit',
  editPreparing: 'Preparing preview…',
  editNoKeepers: 'No keepers yet. Run a cull first or correct all photos.',
  editNoPhotos: 'Import a folder to correct its photos.',
  editScopePhotos: 'Photos',
  editCullKeepers: 'Cull keepers',
  editAllPhotos: 'All photos',
  editRunCullFirst: 'Run a cull first',
  editStrengthHighNote: 'Full white balance and levels fix',
  editStrengthMediumNote: 'Natural fix that keeps the mood',
  editStrengthLowNote: 'Gentle nudge toward neutral',
  editZoomFit: '{percent}% · Fit',
  editUploadReady: '{count} edited photos ready',
  editUploadReadyOne: '1 edited photo ready',
  editUploadNone: 'No edited photos. edit.json, edit.xmp and edit.jpg stay off the upload.',
  editUploadDisabled: 'Edits are not available yet, so none are uploaded.',
  editUploadUnwired: 'The edited JPEG, edit.json and edit.xmp are on the phone. This upload does not send them yet.',
  editAutoStyleUnwired: 'B&W stays on the button. Auto on this phone still sends the Natural look only.',
  editAutoStopUnwired: 'Stop is not available. Auto keeps going until it finishes.',
};

export function editT(key, params) {
  const text = copy[key];
  if (typeof text !== 'string') {
    return key;
  }
  if (!params) {
    return text;
  }
  return text.replace(/\{(\w+)\}/g, (match, name) => (params[name] === undefined ? match : String(params[name])));
}

export default copy;
