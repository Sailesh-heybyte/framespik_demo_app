import React, { useEffect } from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, {
  Easing,
  cancelAnimation,
  useAnimatedStyle,
  useSharedValue,
  withRepeat,
  withTiming,
} from 'react-native-reanimated';
import { radius } from '../styles/tokens';

// A dot with a soft ring breathing out of it: "live / waiting". Still when not active.
export default function PulseDot({ color, size = 10, isActive = true }) {
  const pulse = useSharedValue(0);

  useEffect(() => {
    if (isActive) {
      pulse.value = withRepeat(withTiming(1, { duration: 1600, easing: Easing.out(Easing.quad) }), -1, false);
    } else {
      cancelAnimation(pulse);
      pulse.value = 0;
    }
  }, [isActive, pulse]);

  const ringStyle = useAnimatedStyle(() => ({
    opacity: 0.45 * (1 - pulse.value),
    transform: [{ scale: 1 + pulse.value * 1.6 }],
  }));

  return (
    <View style={[styles.box, { width: size * 3, height: size * 3 }]}>
      <Animated.View style={[styles.ring, { width: size, height: size, backgroundColor: color }, ringStyle]} />
      <View style={[styles.dot, { width: size, height: size, backgroundColor: color }]} />
    </View>
  );
}

const styles = StyleSheet.create({
  box: { alignItems: 'center', justifyContent: 'center' },
  ring: { position: 'absolute', borderRadius: radius.full },
  dot: { borderRadius: radius.full },
});
