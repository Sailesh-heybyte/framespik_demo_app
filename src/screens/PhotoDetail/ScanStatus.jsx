import React from 'react';
import { StyleSheet } from 'react-native';
import Animated, { FadeIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import PulseDot from '../../components/PulseDot';
import { t } from '../../i18n';
import { colors, space } from '../../styles/tokens';

function message(photo) {
  switch (photo.scanState) {
    case 'done':
      return t('photoFaces', { count: photo.faceCount ?? 0, ms: photo.scanMs ?? 0 });
    case 'failed':
      return photo.scanError ? `${t('scanFailed')}: ${photo.scanError}` : t('scanFailed');
    case 'noJpeg':
      return t('photoNoJpeg');
    case 'waitingModels':
      return t('photoWaitingModels');
    default:
      return t('photoScanning');
  }
}

// One line under the photo: what the face scan did for it.
export default function ScanStatus({ photo }) {
  const isBusy = photo.scanState === 'queued' || photo.scanState === 'scanning';
  return (
    <Animated.View key={photo.scanState} entering={FadeIn.duration(240)} style={styles.row}>
      {isBusy ? <PulseDot color={colors.accent} size={8} isActive /> : null}
      <AppText variant="label" tone={photo.scanState === 'failed' ? 'danger' : 'primary'} style={styles.flex}>
        {message(photo)}
      </AppText>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  flex: { flex: 1 },
});

