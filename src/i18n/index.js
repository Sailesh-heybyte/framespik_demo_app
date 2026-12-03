import en from './en';

// t('key', { name: 'x' }) → the English text with {name} filled in.
export function t(key, params) {
  const text = en[key] ?? key;
  if (!params) {
    return text;
  }
  return text.replace(/\{(\w+)\}/g, (match, name) => (params[name] === undefined ? match : String(params[name])));
}
