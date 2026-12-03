/*
 * Framespik design tokens, copied from the desktop's docs/design-system/tokens.css (v3, light).
 * Components use only these semantic names. A dark theme later only changes this file.
 */
const palette = {
  neutral0: '#ffffff',
  neutral50: '#f5f5f5',
  neutral100: '#ebebeb',
  neutral200: '#e0e0e0',
  neutral300: '#d0d0d0',
  neutral400: '#a1a1a1',
  neutral500: '#6f6f6f',
  neutral950: '#0b0b0b',
  orange50: '#fff4ed',
  orange500: '#f26a2e',
  orange600: '#d9561c',
  blue50: '#efeefe',
  blue600: '#4441cf',
  green50: '#ebf8ef',
  green500: '#22a559',
  red50: '#fdeeee',
  red500: '#e5484d',
  amber50: '#fff7e6',
  amber500: '#e8a20c',
};

export const colors = {
  bgApp: palette.neutral0,
  bgSurface: palette.neutral0,
  bgSubtle: palette.neutral50,
  bgMuted: palette.neutral100,
  bgInverse: palette.neutral950,
  textPrimary: palette.neutral950,
  textSecondary: palette.neutral500,
  textTertiary: palette.neutral400,
  textInverse: palette.neutral0,
  textOnAccent: palette.neutral0,
  borderSubtle: palette.neutral100,
  borderDefault: palette.neutral200,
  borderStrong: palette.neutral300,
  accent: palette.orange500,
  accentPressed: palette.orange600,
  accentSubtle: palette.orange50,
  accentText: palette.orange600,
  cold: palette.blue600,
  coldSubtle: palette.blue50,
  success: palette.green500,
  successSubtle: palette.green50,
  danger: palette.red500,
  dangerSubtle: palette.red50,
  warning: palette.amber500,
  warningSubtle: palette.amber50,
  // Dimmed layer behind sheets and dialogs.
  scrim: 'rgba(11, 11, 11, 0.4)',
};

// 4-px based spacing scale (--fp-space-*).
export const space = { s2: 2, s4: 4, s6: 6, s8: 8, s12: 12, s16: 16, s20: 20, s24: 24, s32: 32, s40: 40, s48: 48, s64: 64 };

// Cards lg, inner tiles md, inputs and buttons full.
export const radius = { xs: 6, sm: 8, md: 12, lg: 16, xl: 24, card: 20, full: 999 };

export const stroke = { thin: 1, strong: 2 };

// Inter, the desktop font (file names = PostScript names, so iOS and Android both find them).
export const fonts = {
  regular: 'Inter18pt-Regular',
  medium: 'Inter18pt-Medium',
  semiBold: 'Inter18pt-SemiBold',
  bold: 'Inter18pt-Bold',
};

// The 9 desktop type styles. No other font sizes anywhere.
export const type = {
  display: { fontFamily: fonts.semiBold, fontSize: 28, lineHeight: 36, letterSpacing: -0.4 },
  metric: { fontFamily: fonts.medium, fontSize: 32, lineHeight: 40, letterSpacing: -0.8 },
  heading: { fontFamily: fonts.semiBold, fontSize: 20, lineHeight: 28 },
  title: { fontFamily: fonts.semiBold, fontSize: 16, lineHeight: 24 },
  label: { fontFamily: fonts.medium, fontSize: 14, lineHeight: 20 },
  body: { fontFamily: fonts.regular, fontSize: 13, lineHeight: 20 },
  bodyStrong: { fontFamily: fonts.medium, fontSize: 13, lineHeight: 20 },
  small: { fontFamily: fonts.regular, fontSize: 12, lineHeight: 16 },
  caption: { fontFamily: fonts.medium, fontSize: 11, lineHeight: 14 },
};

export const shadow = {
  md: {
    shadowColor: palette.neutral950,
    shadowOpacity: 0.08,
    shadowRadius: 12,
    shadowOffset: { width: 0, height: 4 },
    elevation: 3,
  },
};

// Calm, short motion everywhere (subtle design).
export const motion = { fast: 160, base: 240, slow: 420 };
