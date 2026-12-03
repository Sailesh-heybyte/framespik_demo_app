import React from 'react';
import { Pressable } from 'react-native';
import Animated, { useAnimatedStyle, useSharedValue, withTiming } from 'react-native-reanimated';
import { motion } from '../styles/tokens';

const AnimatedPressable = Animated.createAnimatedComponent(Pressable);

// A pressable that eases down a little while touched. Every tappable thing uses it.
export default function PressableScale({ style, children, disabled, ...rest }) {
  const scale = useSharedValue(1);
  const animated = useAnimatedStyle(() => ({ transform: [{ scale: scale.value }] }));
  return (
    <AnimatedPressable
      {...rest}
      disabled={disabled}
      onPressIn={() => {
        scale.value = withTiming(0.97, { duration: motion.fast });
      }}
      onPressOut={() => {
        scale.value = withTiming(1, { duration: motion.base });
      }}
      style={[style, animated]}
    >
      {children}
    </AnimatedPressable>
  );
}
