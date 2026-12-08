import React from 'react';
import { StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { colors, radius, space } from '../../styles/tokens';

/*
 * One Lightroom slider. The value is the desktop's panel number (-100..100, or 0..100
 * for fade, grain and vignette's unsigned siblings). Steps of 1, the same as the panel.
 */
export default function SliderRow({ label, value, low, high, onChange }) {
  const shown = Number(value) || 0;
  const span = high - low || 1;
  const fill = ((shown - low) / span) * 100;
  const nudge = step => onChange(Math.max(low, Math.min(high, shown + step)));
  return (
    <View style={styles.row}>
      <View style={styles.head}>
        <AppText variant="small">{label}</AppText>
        <AppText variant="small" tone="secondary">
          {shown > 0 ? `+${shown}` : String(shown)}
        </AppText>
      </View>
      <View style={styles.track}>
        <View style={[styles.fill, { width: `${fill}%` }]} />
      </View>
      <View style={styles.steps}>
        <PressableScale onPress={() => nudge(-1)} style={styles.step}>
          <AppText variant="small">−</AppText>
        </PressableScale>
        <PressableScale onPress={() => nudge(1)} style={styles.step}>
          <AppText variant="small">+</AppText>
        </PressableScale>
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  row: { gap: space.s4 },
  head: { flexDirection: 'row', justifyContent: 'space-between' },
  track: { height: 4, borderRadius: radius.pill, backgroundColor: colors.bgMuted, overflow: 'hidden' },
  fill: { height: 4, backgroundColor: colors.accent },
  steps: { flexDirection: 'row', gap: space.s8 },
  step: {
    minWidth: 36,
    alignItems: 'center',
    paddingVertical: space.s4,
    borderRadius: radius.sm,
    backgroundColor: colors.bgSubtle,
  },
});
