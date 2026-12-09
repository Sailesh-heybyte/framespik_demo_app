/*
 * White-balance menu from desktop v5.0.3 constants.js:342-365.
 * extract_edit_rules.js does not copy these two lists into desktopEditRules.js.
 */
export const EDIT_WB_OPTIONS = [
  { id: 'asShot', label: 'As Shot' },
  { id: 'auto', label: 'Auto' },
  { id: 'daylight', label: 'Daylight' },
  { id: 'cloudy', label: 'Cloudy' },
  { id: 'shade', label: 'Shade' },
  { id: 'tungsten', label: 'Tungsten' },
  { id: 'fluorescent', label: 'Fluorescent' },
  { id: 'flash', label: 'Flash' },
  { id: 'custom', label: 'Custom' },
];

/** Temperature, tint. Null means leave the sliders where the user put them. */
export const EDIT_WB_BIAS = {
  asShot: [0, 0],
  auto: [0, 0],
  daylight: [18, 4],
  cloudy: [32, 6],
  shade: [48, 8],
  tungsten: [-55, 4],
  fluorescent: [-28, 18],
  flash: [12, -4],
  custom: null,
};

/** EditSliders.jsx:722-725, the branch with no photo path. */
export const WHITE_BALANCE_AUTO_WITHOUT_PHOTO = { whiteBalance: 'auto', warmth: 0, tint: 0 };

/** EditSliders.jsx:750-754. Auto is handled by the caller before this. */
export function whiteBalancePatch(id) {
  const bias = EDIT_WB_BIAS[id];
  return {
    whiteBalance: id,
    ...(bias ? { warmth: bias[0], tint: bias[1] } : {}),
  };
}
