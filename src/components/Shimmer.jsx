import React, { useEffect } from 'react';
import { StyleSheet } from 'react-native';
import Animated, {
  Easing,
  cancelAnimation,
  useAnimatedStyle,
  useSharedValue,
  withRepeat,
  withTiming,
} from 'react-native-reanimated';
import { colors } from '../styles/tokens';

// A soft light that breathes over its parent while work is going on.
export default function Shimmer() {
  const glow = useSharedValue(0);

  useEffect(() => {
    glow.value = withRepeat(withTiming(1, { duration: 900, easing: Easing.inOut(Easing.quad) }), -1, true);
    return () => cancelAnimation(glow);
  }, [glow]);

  const style = useAnimatedStyle(() => ({ opacity: 0.08 + glow.value * 0.22 }));

  return <Animated.View pointerEvents="none" style={[StyleSheet.absoluteFill, styles.layer, style]} />;
}

const styles = StyleSheet.create({
  layer: { backgroundColor: colors.bgSurface },
});
