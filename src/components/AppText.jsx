import React from 'react';
import { Text } from 'react-native';
import { colors, type } from '../styles/tokens';

const TONES = {
  primary: colors.textPrimary,
  secondary: colors.textSecondary,
  tertiary: colors.textTertiary,
  inverse: colors.textInverse,
  accent: colors.accentText,
  cold: colors.cold,
  success: colors.success,
  danger: colors.danger,
};

// variant: one of the 9 desktop type styles. tone: a semantic text colour.
export default function AppText({ variant = 'body', tone = 'primary', style, children, ...rest }) {
  return (
    <Text style={[type[variant], { color: TONES[tone] }, style]} {...rest}>
      {children}
    </Text>
  );
}
