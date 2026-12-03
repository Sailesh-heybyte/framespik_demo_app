import React, { useEffect, useState } from 'react';
import { KeyboardAvoidingView, Modal, Platform, Pressable, StyleSheet, View } from 'react-native';
import Animated, { Easing, useAnimatedStyle, useSharedValue, withSpring, withTiming } from 'react-native-reanimated';
import { scheduleOnRN } from 'react-native-worklets';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import AppText from './AppText';
import { colors, radius, space } from '../styles/tokens';

const HIDDEN_Y = 600;

// Slides up from the bottom over a soft scrim; slides out before it unmounts.
export default function BottomSheet({ isOpen, onClose, title, children }) {
  const insets = useSafeAreaInsets();
  const [isMounted, setIsMounted] = useState(isOpen);
  const progress = useSharedValue(0);

  useEffect(() => {
    if (isOpen) {
      setIsMounted(true);
      progress.value = withSpring(1, { damping: 24, stiffness: 220, mass: 0.8 });
      return;
    }
    progress.value = withTiming(0, { duration: 200, easing: Easing.in(Easing.quad) }, done => {
      if (done) {
        scheduleOnRN(setIsMounted, false);
      }
    });
  }, [isOpen, progress]);

  const scrimStyle = useAnimatedStyle(() => ({ opacity: progress.value }));
  const sheetStyle = useAnimatedStyle(() => ({ transform: [{ translateY: (1 - progress.value) * HIDDEN_Y }] }));

  if (!isMounted) {
    return null;
  }

  return (
    <Modal transparent visible statusBarTranslucent onRequestClose={onClose} animationType="none">
      <KeyboardAvoidingView style={styles.root} behavior={Platform.OS === 'ios' ? 'padding' : undefined}>
        <Animated.View style={[StyleSheet.absoluteFill, styles.scrim, scrimStyle]}>
          <Pressable style={StyleSheet.absoluteFill} onPress={onClose} />
        </Animated.View>
        <Animated.View style={[styles.sheet, { paddingBottom: insets.bottom + space.s16 }, sheetStyle]}>
          <View style={styles.grabber} />
          {title ? <AppText variant="heading">{title}</AppText> : null}
          <View style={styles.body}>{children}</View>
        </Animated.View>
      </KeyboardAvoidingView>
    </Modal>
  );
}

const styles = StyleSheet.create({
  root: { flex: 1, justifyContent: 'flex-end' },
  scrim: { backgroundColor: colors.scrim },
  sheet: {
    backgroundColor: colors.bgSurface,
    borderTopLeftRadius: radius.xl,
    borderTopRightRadius: radius.xl,
    paddingHorizontal: space.s20,
    paddingTop: space.s8,
    gap: space.s8,
  },
  grabber: {
    alignSelf: 'center',
    width: 40,
    height: 4,
    borderRadius: radius.full,
    backgroundColor: colors.borderStrong,
    marginBottom: space.s8,
  },
  body: { gap: space.s16, paddingTop: space.s8 },
});
