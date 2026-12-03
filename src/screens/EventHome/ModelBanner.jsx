import React from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeInDown, FadeOut } from 'react-native-reanimated';
import { ScanFace } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import Card from '../../components/Card';
import ProgressBar from '../../components/ProgressBar';
import { retryFaceModels } from '../../engine';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, space } from '../../styles/tokens';

// Only while the face models download (once per phone) or when that failed.
export default function ModelBanner() {
  const models = useReceiverStore(state => state.models);

  if (models.state !== 'downloading' && models.state !== 'failed') {
    return null;
  }
  const isFailed = models.state === 'failed';
  return (
    <Animated.View entering={FadeInDown.duration(320)} exiting={FadeOut}>
      <Card>
        <View style={styles.row}>
          <ScanFace size={20} strokeWidth={1.5} color={isFailed ? colors.danger : colors.cold} />
          <AppText variant="label" style={styles.flex}>
            {isFailed ? t('modelsFailed') : t('modelsDownloading', { percent: Math.round(models.progress * 100) })}
          </AppText>
        </View>
        {isFailed ? (
          <>
            {models.error ? (
              <AppText variant="small" tone="danger">
                {models.error}
              </AppText>
            ) : null}
            <Button title={t('modelsRetry')} look="secondary" size="sm" onPress={retryFaceModels} />
          </>
        ) : (
          <>
            <ProgressBar progress={models.progress} color={colors.cold} />
            <AppText variant="small" tone="secondary">
              {t('modelsDownloadingHint')}
            </AppText>
          </>
        )}
      </Card>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: space.s8 },
  flex: { flex: 1 },
});
