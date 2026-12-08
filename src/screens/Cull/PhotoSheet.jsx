import React from 'react';
import { Image, StyleSheet, View } from 'react-native';
import { AlertTriangle, Check, Star } from 'lucide-react-native';
import AppText from '../../components/AppText';
import BottomSheet from '../../components/BottomSheet';
import PressableScale from '../../components/PressableScale';
import Chip from './Chip';
import { BUCKETS, RESULT_ORDER } from '../../cull/desktopRules';
import { BUCKET_COLORS } from '../../cull/constants';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

/*
 * One photo, as the desktop's focus view: its bucket, the engine's reason, any warning, your
 * stars and pick, and moving it to another bucket (back to the engine's own clears the move).
 */
export default function PhotoSheet({ row, onClose, onDecide, onBucket }) {
  if (!row) {
    return <BottomSheet isOpen={false} onClose={onClose} />;
  }
  const tone = BUCKET_COLORS[row.shownBucket];
  const isPicked = row.flag === 'pick';
  return (
    <BottomSheet isOpen onClose={onClose} title={row.fileName}>
      {row.thumbPath ? (
        <Image source={{ uri: `file://${row.editPath || row.thumbPath}` }} style={styles.image} resizeMode="contain" />
      ) : null}
      <View style={styles.line}>
        {tone ? <View style={[styles.dot, { backgroundColor: tone.dot }]} /> : null}
        <AppText variant="label">{BUCKETS[row.shownBucket]?.label || row.shownBucket}</AppText>
        {row.shownBucket !== row.metricBucket ? (
          <AppText variant="small" tone="tertiary">
            {t('cullMovedFrom', { bucket: BUCKETS[row.metricBucket]?.label || row.metricBucket })}
          </AppText>
        ) : null}
      </View>
      {row.reason ? (
        <AppText variant="small" tone="secondary">
          {row.reason}
        </AppText>
      ) : null}
      {row.warning ? (
        <View style={styles.warn}>
          <AlertTriangle size={14} strokeWidth={2} color={colors.warning} />
          <AppText variant="small" tone="secondary" style={styles.flex}>
            {row.warning}
          </AppText>
        </View>
      ) : null}

      <View style={styles.line}>
        <PressableScale
          onPress={() => onDecide({ flag: isPicked ? '' : 'pick' })}
          style={[styles.pick, isPicked && styles.pickOn]}
          accessibilityRole="button"
          accessibilityState={{ selected: isPicked }}
        >
          <Check size={14} strokeWidth={2.5} color={isPicked ? colors.textInverse : colors.textPrimary} />
          <AppText variant="caption" tone={isPicked ? 'inverse' : 'primary'}>
            {t('cullPick')}
          </AppText>
        </PressableScale>
        <View style={styles.stars}>
          {[1, 2, 3, 4, 5].map(level => (
            <PressableScale
              key={level}
              onPress={() => onDecide({ stars: level })}
              hitSlop={6}
              accessibilityRole="button"
              accessibilityLabel={t('cullStarsLabel', { count: level })}
            >
              <Star
                size={22}
                strokeWidth={1.5}
                color={level <= row.stars ? colors.warning : colors.borderStrong}
                fill={level <= row.stars ? colors.warning : 'transparent'}
              />
            </PressableScale>
          ))}
        </View>
      </View>

      <View style={styles.wrap}>
        {RESULT_ORDER.map(bucket => (
          <Chip
            key={bucket}
            label={BUCKETS[bucket].label}
            dotColor={BUCKET_COLORS[bucket].dot}
            isOn={row.shownBucket === bucket}
            onPress={() => onBucket(bucket)}
          />
        ))}
      </View>
    </BottomSheet>
  );
}

const styles = StyleSheet.create({
  image: { width: '100%', aspectRatio: 1.5, borderRadius: radius.md, backgroundColor: colors.bgMuted },
  line: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  dot: { width: 10, height: 10, borderRadius: radius.full },
  warn: {
    flexDirection: 'row',
    gap: space.s8,
    padding: space.s12,
    borderRadius: radius.md,
    backgroundColor: colors.warningSubtle,
  },
  flex: { flex: 1 },
  pick: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s6,
    paddingHorizontal: space.s12,
    paddingVertical: space.s8,
    borderRadius: radius.full,
    borderWidth: 1,
    borderColor: colors.borderDefault,
  },
  pickOn: { backgroundColor: colors.success, borderColor: colors.success },
  stars: { flexDirection: 'row', gap: space.s6, marginLeft: 'auto' },
  wrap: { flexDirection: 'row', flexWrap: 'wrap', gap: space.s8 },
});
