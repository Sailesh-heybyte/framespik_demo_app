import React, { memo } from 'react';
import { Image, StyleSheet, View } from 'react-native';
import { AlertTriangle, Check, ImageOff, Layers, Star } from 'lucide-react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { BUCKET_COLORS } from '../../cull/constants';
import { colors, radius, space } from '../../styles/tokens';

// The desktop's CullTile: bucket dot, warning mark, group size, then stars and your pick.
function CullTile({ size, thumbPath, bucket, label, warning, burstSize, isDone, stars, flag, onOpen }) {
  const tone = BUCKET_COLORS[bucket];
  return (
    <PressableScale
      onPress={onOpen}
      style={[styles.tile, { width: size }]}
      accessibilityRole="button"
      accessibilityLabel={label}
    >
      <View style={styles.frame}>
        {thumbPath ? (
          <Image source={{ uri: `file://${thumbPath}` }} style={styles.image} resizeMode="cover" />
        ) : (
          <View style={styles.empty}>
            <ImageOff size={18} strokeWidth={1.5} color={colors.textTertiary} />
          </View>
        )}
        {tone ? <View style={[styles.dot, { backgroundColor: tone.dot }]} /> : null}
        {warning ? (
          <View style={styles.warn}>
            <AlertTriangle size={12} strokeWidth={2} color={colors.warning} />
          </View>
        ) : null}
        {isDone && burstSize > 1 ? (
          <View style={styles.stack}>
            <Layers size={11} strokeWidth={2} color={colors.textInverse} />
            <AppText variant="caption" tone="inverse">
              {burstSize}
            </AppText>
          </View>
        ) : null}
      </View>
      {isDone ? (
        <View style={styles.foot}>
          <View style={styles.stars}>
            {[1, 2, 3, 4, 5].map(level => (
              <Star
                key={level}
                size={10}
                strokeWidth={1.5}
                color={level <= stars ? colors.warning : colors.borderStrong}
                fill={level <= stars ? colors.warning : 'transparent'}
              />
            ))}
          </View>
          {flag === 'pick' ? <Check size={12} strokeWidth={2.5} color={colors.success} /> : null}
        </View>
      ) : null}
    </PressableScale>
  );
}

export default memo(CullTile);

const styles = StyleSheet.create({
  tile: { gap: space.s4 },
  frame: { aspectRatio: 1, borderRadius: radius.md, overflow: 'hidden', backgroundColor: colors.bgMuted },
  image: { ...StyleSheet.absoluteFill },
  empty: { flex: 1, alignItems: 'center', justifyContent: 'center' },
  dot: {
    position: 'absolute',
    left: space.s6,
    top: space.s6,
    width: 10,
    height: 10,
    borderRadius: radius.full,
    borderWidth: 1.5,
    borderColor: colors.bgSurface,
  },
  warn: {
    position: 'absolute',
    right: space.s4,
    top: space.s4,
    padding: space.s2,
    borderRadius: radius.full,
    backgroundColor: colors.bgSurface,
  },
  stack: {
    position: 'absolute',
    left: space.s4,
    bottom: space.s4,
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s2,
    paddingHorizontal: space.s6,
    paddingVertical: space.s2,
    borderRadius: radius.full,
    backgroundColor: colors.scrim,
  },
  foot: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingHorizontal: space.s2 },
  stars: { flexDirection: 'row', gap: space.s2 },
});
