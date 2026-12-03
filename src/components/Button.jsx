import React from 'react';
import { ActivityIndicator, StyleSheet, View } from 'react-native';
import AppText from './AppText';
import PressableScale from './PressableScale';
import { colors, radius, space } from '../styles/tokens';

// Desktop Button: style primary (black) / accent (orange) / secondary (white) / ghost. size md / sm.
const LOOKS = {
  primary: { background: colors.bgInverse, border: colors.bgInverse, tone: 'inverse' },
  accent: { background: colors.accent, border: colors.accent, tone: 'inverse' },
  secondary: { background: colors.bgSurface, border: colors.borderDefault, tone: 'primary' },
  ghost: { background: 'transparent', border: 'transparent', tone: 'primary' },
};

export default function Button({
  title,
  onPress,
  look = 'primary',
  size = 'md',
  Icon,
  isLoading = false,
  disabled = false,
  style,
}) {
  const current = LOOKS[look];
  const isOff = disabled || isLoading;
  return (
    <PressableScale
      onPress={onPress}
      disabled={isOff}
      accessibilityRole="button"
      accessibilityState={{ disabled: isOff, busy: isLoading }}
      style={[
        styles.base,
        size === 'sm' ? styles.small : styles.medium,
        { backgroundColor: current.background, borderColor: current.border },
        isOff && styles.off,
        style,
      ]}
    >
      {isLoading ? (
        <ActivityIndicator color={current.tone === 'inverse' ? colors.textInverse : colors.textPrimary} />
      ) : (
        <View style={styles.row}>
          {Icon ? (
            <Icon size={18} strokeWidth={1.5} color={current.tone === 'inverse' ? colors.textInverse : colors.textPrimary} />
          ) : null}
          <AppText variant="label" tone={current.tone}>
            {title}
          </AppText>
        </View>
      )}
    </PressableScale>
  );
}

const styles = StyleSheet.create({
  base: { borderRadius: radius.full, borderWidth: 1, alignItems: 'center', justifyContent: 'center' },
  medium: { minHeight: 52, paddingHorizontal: space.s24 },
  small: { minHeight: 40, paddingHorizontal: space.s16 },
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  off: { opacity: 0.5 },
});
