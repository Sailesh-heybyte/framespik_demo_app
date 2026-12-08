import React, { memo } from 'react';
import { Image, StyleSheet, View } from 'react-native';
import { ImageOff, Star } from 'lucide-react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { BUCKETS } from '../../cull/constants';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const BUCKET_BG = {
  highlight: colors.coldSubtle,
  selected: colors.successSubtle,
  maybe: colors.warningSubtle,
  duplicate: colors.bgMuted,
  blurry: colors.dangerSubtle,
  closedEyes: colors.accentSubtle,
};

const BUCKET_BORDER = {
  highlight: colors.cold,
  selected: colors.success,
  maybe: colors.warning,
  duplicate: colors.borderStrong,
  blurry: colors.danger,
  closedEyes: colors.accent,
};

function StarRow({ rating, onPick }) {
  return (
    <View style={styles.stars}>
      {[1, 2, 3, 4, 5].map(level => (
        <PressableScale
          key={level}
          onPress={() => onPick(level)}
          hitSlop={4}
          accessibilityRole="button"
          accessibilityLabel={`${level} stars`}
        >
          <Star
            size={14}
            strokeWidth={1.5}
            color={level <= rating ? colors.warning : colors.borderStrong}
            fill={level <= rating ? colors.warning : 'transparent'}
          />
        </PressableScale>
      ))}
    </View>
  );
}

function CullTile({ size, thumbPath, bucket, starRating, onStarPick, onOpen }) {
  const meta = BUCKETS[bucket];
  const tone = meta?.tone || 'secondary';
  return (
    <View style={{ width: size }}>
      <PressableScale onPress={onOpen} style={styles.tile} accessibilityRole="button">
        {thumbPath ? (
          <Image source={{ uri: `file://${thumbPath}` }} style={styles.image} resizeMode="cover" />
        ) : (
          <View style={styles.empty}>
            <ImageOff size={18} strokeWidth={1.5} color={colors.textTertiary} />
          </View>
        )}
        <View style={[styles.bucket, { backgroundColor: BUCKET_BG[bucket] || colors.bgMuted, borderColor: BUCKET_BORDER[bucket] || colors.borderDefault }]}>
          <AppText variant="caption" tone={tone} numberOfLines={1}>
            {meta ? t(meta.labelKey) : bucket}
          </AppText>
        </View>
      </PressableScale>
      <StarRow rating={starRating} onPick={onStarPick} />
    </View>
  );
}

export default memo(CullTile);

const styles = StyleSheet.create({
  tile: { aspectRatio: 1, borderRadius: radius.md, overflow: 'hidden', backgroundColor: colors.bgMuted },
  image: { ...StyleSheet.absoluteFill },
  empty: { flex: 1, alignItems: 'center', justifyContent: 'center' },
  bucket: {
    position: 'absolute',
    left: space.s4,
    top: space.s4,
    paddingHorizontal: space.s6,
    paddingVertical: space.s2,
    borderRadius: radius.full,
    borderWidth: 1,
    maxWidth: '90%',
  },
  stars: { flexDirection: 'row', justifyContent: 'center', gap: space.s2, paddingTop: space.s4 },
});