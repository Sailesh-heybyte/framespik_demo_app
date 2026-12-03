import React from 'react';
import { StyleSheet } from 'react-native';
import Animated, { ZoomIn } from 'react-native-reanimated';
import { AlertCircle, ScanFace } from 'lucide-react-native';
import AppText from '../../components/AppText';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

// Top-right of a tile: how many faces the scan found, or that it failed.
export default function ScanBadge({ photo }) {
  if (photo.scanState === 'failed') {
    return (
      <Animated.View entering={ZoomIn} style={[styles.badge, styles.failed]}>
        <AlertCircle size={12} strokeWidth={2} color={colors.textOnAccent} />
      </Animated.View>
    );
  }
  if (photo.scanState !== 'done') {
    return null;
  }
  return (
    <Animated.View entering={ZoomIn.springify().damping(14)} style={[styles.badge, styles.done]}>
      <ScanFace size={12} strokeWidth={2} color={colors.textOnAccent} />
      <AppText variant="caption" tone="inverse">
        {t('facesBadge', { count: photo.faceCount ?? 0 })}
      </AppText>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  badge: {
    position: 'absolute',
    top: space.s6,
    right: space.s6,
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s2,
    paddingHorizontal: space.s6,
    paddingVertical: space.s2,
    borderRadius: radius.full,
  },
  done: { backgroundColor: colors.accent },
  failed: { backgroundColor: colors.danger },
});
