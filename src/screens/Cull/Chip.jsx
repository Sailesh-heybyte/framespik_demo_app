import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { colors, radius, space } from '../../styles/tokens';

// One filter or option chip: an optional coloured dot, a label and an optional count.
export default function Chip({ label, count, dotColor, isOn, isPartial = false, onPress, disabled = false }) {
  return (
    <PressableScale
      onPress={onPress}
      disabled={disabled}
      style={[styles.chip, isOn && styles.on, isPartial && styles.partial, disabled && styles.off]}
      accessibilityRole="button"
      accessibilityState={{ selected: isOn, disabled }}
    >
      {dotColor ? <View style={[styles.dot, { backgroundColor: dotColor }]} /> : null}
      <AppText variant="caption" tone={isOn ? 'primary' : 'secondary'}>
        {label}
      </AppText>
      {count !== undefined ? (
        <AppText variant="caption" tone="tertiary">
          {count}
        </AppText>
      ) : null}
    </PressableScale>
  );
}

const styles = StyleSheet.create({
  chip: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s6,
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
    backgroundColor: colors.bgSurface,
  },
  on: { borderColor: colors.textPrimary, backgroundColor: colors.bgSubtle },
  partial: { borderStyle: 'dashed', borderColor: colors.textSecondary },
  off: { opacity: 0.4 },
  dot: { width: 8, height: 8, borderRadius: radius.full },
});
