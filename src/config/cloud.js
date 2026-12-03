/*
 * Where the app uploads by default. After deploying cloud/ to Vercel, put its address here
 * (for example 'https://framespik-c3.vercel.app'), then build the APK you share.
 * Empty = no default: the app asks for an address before the first upload.
 * Not a secret: anyone with the app can upload (test setup, no sign-in).
 */
export const DEFAULT_CLOUD_URL = 'https://cloud-rho-three.vercel.app';

// DemoCloud on the PC (scripts/demo-cloud.js) over the hotspot or USB uses plain http.
export function isTestCloud(url) {
  return url.startsWith('http://');
}
