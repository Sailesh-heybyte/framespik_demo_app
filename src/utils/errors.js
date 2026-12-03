import { t } from '../i18n';

const MAX_LENGTH = 160;

// One readable line: native errors can carry a whole stack trace.
export function getErrorMessage(error) {
  const text = typeof error?.message === 'string' ? error.message : '';
  if (!text) {
    return t('errorGeneric');
  }
  const firstLine = text.split('\n')[0].trim();
  return firstLine.length > MAX_LENGTH ? `${firstLine.slice(0, MAX_LENGTH - 1)}…` : firstLine;
}
