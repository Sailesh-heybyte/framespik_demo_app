import React from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeInRight } from 'react-native-reanimated';
import { Camera } from 'lucide-react-native';
import AppText from '../../components/AppText';
import PulseDot from '../../components/PulseDot';
import { t } from '../../i18n';
import { formatBytes } from '../../utils/format';
import { colors, radius, space } from '../../styles/tokens';

// One camera: green and breathing while a file is coming in.
export default function CameraChip({ camera, incoming }) {
  return (
    <Animated.View entering={FadeInRight.duration(320)} style={styles.chip}>
      <View style={styles.icon}>
        <Camera size={18} strokeWidth={1.5} color={camera.isConnected ? colors.textPrimary : colors.textTertiary} />
      </View>
      <View style={styles.flex}>
        <AppText variant="label">{camera.user.toUpperCase()}</AppText>
        <AppText variant="small" tone="secondary" numberOfLines={1}>
          {incoming
            ? t('cameraReceiving', { name: incoming.fileName, size: formatBytes(incoming.bytes) })
            : camera.isConnected
              ? t('cameraConnected', { ip: camera.ip })
              : t('cameraLeft')}
        </AppText>
      </View>
      <PulseDot
        color={camera.isConnected ? colors.success : colors.textTertiary}
        size={8}
        isActive={Boolean(incoming)}
      />
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  chip: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s12,
    padding: space.s12,
    borderRadius: radius.md,
    backgroundColor: colors.bgSurface,
  },
  icon: {
    width: 36,
    aspectRatio: 1,
    borderRadius: radius.full,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: colors.bgSubtle,
  },
  flex: { flex: 1 },
});
