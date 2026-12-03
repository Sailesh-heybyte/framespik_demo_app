import React from 'react';
import { StyleSheet } from 'react-native';
import Animated, { FadeIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import { colors, radius, space } from '../../styles/tokens';

// One face drawn over the photo. `scale` maps photo pixels to screen points.
export default function FaceBox({ face, number, scale, isSelected, onPress }) {
  const [[x1, y1], , [x2, y2]] = face.facePosition;
  const box = { left: x1 * scale, top: y1 * scale, width: (x2 - x1) * scale, height: (y2 - y1) * scale };
  return (
    <Animated.View entering={FadeIn.delay(number * 60).duration(260)} style={[styles.place, box]}>
      <PressableScale
        onPress={onPress}
        style={[styles.box, isSelected && styles.selected]}
        accessibilityRole="button"
        hitSlop={space.s6}
      >
        <AppText variant="caption" tone="inverse" style={[styles.tag, isSelected && styles.tagSelected]}>
          {number}
        </AppText>
      </PressableScale>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  place: { position: 'absolute' },
  box: { flex: 1, borderWidth: 2, borderColor: colors.textInverse, borderRadius: radius.xs },
  selected: { borderColor: colors.accent },
  tag: {
    position: 'absolute',
    top: space.s2,
    left: space.s2,
    paddingHorizontal: space.s4,
    borderRadius: radius.xs,
    overflow: 'hidden',
    backgroundColor: colors.scrim,
  },
  tagSelected: { backgroundColor: colors.accent },
});
