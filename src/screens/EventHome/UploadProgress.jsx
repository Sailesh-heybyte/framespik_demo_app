import React from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import ProgressBar from '../../components/ProgressBar';
import PulseDot from '../../components/PulseDot';
import { cancelUpload } from '../../engine';
import { t } from '../../i18n';
import { formatBytes } from '../../utils/format';
import { colors, space } from '../../styles/tokens';

function line(upload) {
  if (upload.state === 'connecting') {
    return t('uploadConnecting');
  }
  if (upload.state === 'waitingScan') {
    return t('uploadWaitingScan', { count: upload.waitingScans ?? 0 });
  }
  if (upload.state === 'waitingCull') {
    return t('uploadWaitingCull', { count: upload.waitingCulls ?? 0 });
  }
  return t('uploadProgress', {
    done: upload.photosDone,
    total: upload.photosTotal,
    sent: formatBytes(upload.bytesSent),
    size: formatBytes(upload.bytesTotal),
  });
}

// While the upload runs: a gliding bar, how far it is, and a way to stop it.
export default function UploadProgress({ upload }) {
  const progress = upload.bytesTotal ? upload.bytesSent / upload.bytesTotal : 0;
  return (
    <Animated.View entering={FadeIn.duration(240)} style={styles.box}>
      <ProgressBar progress={progress} />
      <View style={styles.row}>
        <PulseDot color={colors.accent} size={8} isActive />
        <AppText variant="small" tone="secondary" style={styles.flex}>
          {line(upload)}
        </AppText>
        <Button title={t('uploadCancel')} look="ghost" size="sm" onPress={cancelUpload} />
      </View>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  box: { gap: space.s8 },
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  flex: { flex: 1 },
});
