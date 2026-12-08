import React from 'react';
import { ScrollView, StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { ALL_BUCKETS, BUCKETS } from '../../cull/constants';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const CHIP_BG = {
  highlight: colors.coldSubtle,
  selected: colors.successSubtle,
  maybe: colors.warningSubtle,
  duplicate: colors.bgMuted,
  blurry: colors.dangerSubtle,
  closedEyes: colors.accentSubtle,
};

export default function BucketChips({ counts, activeBuckets, onToggle }) {
  return (
    <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.row}>
      {ALL_BUCKETS.map(bucket => {
        const on = activeBuckets.includes(bucket);
        const meta = BUCKETS[bucket];
        return (
          <PressableScale
            key={bucket}
            onPress={() => onToggle(bucket)}
            style={[styles.chip, on && styles.chipOn, { backgroundColor: on ? CHIP_BG[bucket] : colors.bgSurface }]}
            accessibilityRole="button"
            accessibilityState={{ selected: on }}
          >
            <View style={[styles.dot, on && styles.dotOn]} />
            <AppText variant="caption" tone={on ? meta.tone : 'tertiary'}>
              {t(meta.labelKey)}
            </AppText>
            <AppText variant="caption" tone="secondary">
              {counts[bucket] || 0}
            </AppText>
          </PressableScale>
        );
      })}
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  row: { gap: space.s8, paddingVertical: space.s4 },
  chip: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s6,
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
  },
  chipOn: { borderColor: colors.accent },
  dot: { width: 6, height: 6, borderRadius: radius.full, backgroundColor: colors.borderStrong },
  dotOn: { backgroundColor: colors.accent },
});