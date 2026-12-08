import React, { useState } from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeIn, LinearTransition } from 'react-native-reanimated';
import { CloudCheck, CloudUpload } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import Card from '../../components/Card';
import PressableScale from '../../components/PressableScale';
import CloudSheet from './CloudSheet';
import UploadProgress from './UploadProgress';
import { startUpload } from '../../engine';
import { DEFAULT_CLOUD_URL, isTestCloud } from '../../config/cloud';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const BUSY = ['connecting', 'uploading', 'waitingScan', 'waitingCull'];

function countUploaded(photos) {
  return Object.values(photos).filter(photo => photo.uploadState === 'done').length;
}

// The one button: every photo, with its face scan, to the cloud.
export default function UploadCard() {
  const upload = useReceiverStore(state => state.upload);
  const total = useReceiverStore(state => state.photoOrder.length);
  const uploaded = useReceiverStore(state => countUploaded(state.photos));
  const [isSheetOpen, setIsSheetOpen] = useState(false);

  if (!total) {
    return null;
  }

  const cloudUrl = upload.cloudUrl || DEFAULT_CLOUD_URL;
  const isBusy = BUSY.includes(upload.state);
  const left = total - uploaded;
  const isAllUp = left === 0;
  const isResume = uploaded > 0 && (upload.state === 'failed' || upload.state === 'cancelled');
  let buttonTitle = left === 1 ? t('uploadButtonOne') : t('uploadButton', { count: left });
  if (isResume) {
    buttonTitle = t('uploadRetry');
  }

  return (
    <Animated.View layout={LinearTransition.duration(260)}>
      <Card>
        <View style={styles.head}>
          <View style={[styles.icon, isAllUp && styles.iconDone]}>
            {isAllUp ? (
              <CloudCheck size={20} strokeWidth={1.5} color={colors.success} />
            ) : (
              <CloudUpload size={20} strokeWidth={1.5} color={colors.cold} />
            )}
          </View>
          <View style={styles.flex}>
            <AppText variant="title">{t('uploadTitle')}</AppText>
            <AppText variant="small" tone="secondary">
              {t('uploadHint')}
            </AppText>
          </View>
        </View>

        <PressableScale
          onPress={() => setIsSheetOpen(true)}
          style={styles.cloudRow}
          accessibilityRole="button"
        >
          <View style={styles.flex}>
            <AppText variant="caption" tone="secondary">
              {isTestCloud(cloudUrl) ? t('uploadTestMode') : t('uploadLive')}
            </AppText>
            <AppText variant="label" numberOfLines={1} tone={cloudUrl ? 'primary' : 'tertiary'}>
              {cloudUrl || t('uploadNoAddress')}
            </AppText>
          </View>
          <AppText variant="label" tone="accent">
            {t('uploadChange')}
          </AppText>
        </PressableScale>

        {isBusy ? <UploadProgress upload={upload} /> : null}

        {!isBusy && isAllUp ? (
          <Animated.View entering={FadeIn.duration(300)} style={styles.doneRow}>
            <AppText variant="label" tone="success">
              {t('uploadDone', { count: total })}
            </AppText>
          </Animated.View>
        ) : null}

        {!isBusy && !isAllUp ? (
          <>
            {upload.state === 'failed' ? (
              <AppText variant="small" tone="danger">
                {upload.error ? `${t('uploadFailed')}: ${upload.error}` : t('uploadFailed')}
              </AppText>
            ) : null}
            {upload.state === 'cancelled' ? (
              <AppText variant="small" tone="secondary">
                {t('uploadCancelled')}
              </AppText>
            ) : null}
            {upload.state === 'done' ? (
              <AppText variant="small" tone="accent">
                {t('uploadNew', { count: left })}
              </AppText>
            ) : null}
            <Button
              title={buttonTitle}
              look="primary"
              Icon={CloudUpload}
              onPress={() => (cloudUrl ? startUpload(cloudUrl) : setIsSheetOpen(true))}
            />
          </>
        ) : null}
      </Card>
      <CloudSheet isOpen={isSheetOpen} onClose={() => setIsSheetOpen(false)} />
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  head: { flexDirection: 'row', alignItems: 'center', gap: space.s12 },
  icon: {
    width: 44,
    aspectRatio: 1,
    borderRadius: radius.md,
    alignItems: 'center',
    justifyContent: 'center',
    backgroundColor: colors.coldSubtle,
  },
  iconDone: { backgroundColor: colors.successSubtle },
  flex: { flex: 1 },
  cloudRow: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: space.s8,
    padding: space.s12,
    borderRadius: radius.md,
    backgroundColor: colors.bgSurface,
  },
  doneRow: { paddingVertical: space.s4 },
});
