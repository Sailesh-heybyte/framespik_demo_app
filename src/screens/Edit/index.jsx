import React, { useCallback, useEffect, useMemo, useState } from 'react';
import { ActivityIndicator, Image, ScrollView, StyleSheet, View, useWindowDimensions } from 'react-native';
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import { ImageOff, Sun } from 'lucide-react-native';
import Animated, { FadeIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import ScreenHeader from '../../components/ScreenHeader';
import PressableScale from '../../components/PressableScale';
import { COLOR_STRENGTH, KEEP_BUCKETS } from '../../cull/constants';
import { getEditPreview, startAutoEdit } from '../../engine';
import { useCullStore } from '../../store/useCullStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const PAD = space.s20;
const STRIP = 72;

export default function Edit({ navigation }) {
  const insets = useSafeAreaInsets();
  const { width } = useWindowDimensions();
  const session = useCullStore(state => state.session);
  const edit = useCullStore(state => state.edit);
  const decisions = useCullStore(state => state.decisions);
  const nativeCull = useCullStore(state => state.nativeCull);
  const photos = useReceiverStore(state => state.photos);
  const [strength, setStrength] = useState(edit.strength || 'M');
  const [scope, setScope] = useState(edit.scope || 'keepers');
  const [focusId, setFocusId] = useState('');
  const [previewPath, setPreviewPath] = useState('');
  const [previewState, setPreviewState] = useState('idle');
  const [isStarting, setIsStarting] = useState(false);

  const queue = useMemo(() => {
    const fromCull = (session.images || []).filter(row => {
      if (scope !== 'keepers') {
        return true;
      }
      const override = decisions[row.photoId]?.bucketOverride;
      const bucket = override || row.bucket;
      return KEEP_BUCKETS.has(bucket);
    });
    if (fromCull.length) {
      return fromCull;
    }
    return Object.keys(photos).map(id => ({ photoId: id }));
  }, [session.images, decisions, photos, scope]);

  const focusRow = queue.find(row => row.photoId === focusId) || queue[0];
  const focusPhoto = focusRow ? photos[focusRow.photoId] : null;
  const beforePath = focusPhoto?.jpegPath || focusPhoto?.thumbPath || focusRow?.thumbPath || '';
  const shownW = width - PAD * 2;

  useEffect(() => {
    if (!focusId && queue[0]?.photoId) {
      setFocusId(queue[0].photoId);
    }
  }, [queue, focusId]);

  useEffect(() => {
    if (!focusRow?.photoId) {
      return undefined;
    }
    let alive = true;
    const load = async () => {
      const info = await getEditPreview(focusRow.photoId);
      if (!alive) {
        return;
      }
      setPreviewState(info.state || 'idle');
      setPreviewPath(info.previewPath || '');
    };
    load();
    if (edit.status === 'running') {
      const timer = setInterval(load, 500);
      return () => {
        alive = false;
        clearInterval(timer);
      };
    }
    return () => {
      alive = false;
    };
  }, [focusRow?.photoId, edit.status, edit.processed]);

  const afterPath = previewPath || edit.previews[focusRow?.photoId] || '';
  const showAfter = Boolean(afterPath) && edit.status !== 'idle';

  const onRun = useCallback(async () => {
    setIsStarting(true);
    try {
      await startAutoEdit(strength, scope);
    } finally {
      setIsStarting(false);
    }
  }, [strength, scope]);

  const isRunning = edit.status === 'running';

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.headerPad}>
        <ScreenHeader title={t('editTitle')} subtitle={t('editSubtitle')} onBack={() => navigation.goBack()} />
      </View>
      <ScrollView contentContainerStyle={[styles.content, { paddingBottom: insets.bottom + space.s24 }]}>
        {nativeCull === false ? (
          <Animated.View entering={FadeIn.duration(240)} style={styles.banner}>
            <AppText variant="small" tone="secondary">
              {t('editNativeMissing')}
            </AppText>
          </Animated.View>
        ) : null}

        <View style={styles.controls}>
          <AppText variant="label">{t('editStrength')}</AppText>
          <View style={styles.chipRow}>
            {COLOR_STRENGTH.map(row => (
              <Button
                key={row.id}
                title={t(row.labelKey)}
                look={strength === row.id ? 'accent' : 'secondary'}
                size="sm"
                disabled={isRunning}
                onPress={() => setStrength(row.id)}
                style={styles.chip}
              />
            ))}
          </View>
          <View style={styles.scopeRow}>
            <Button
              title={t('editScopeKeepers')}
              look={scope === 'keepers' ? 'primary' : 'secondary'}
              size="sm"
              disabled={isRunning}
              onPress={() => setScope('keepers')}
              style={styles.chip}
            />
            <Button
              title={t('editScopeAll')}
              look={scope === 'all' ? 'primary' : 'secondary'}
              size="sm"
              disabled={isRunning}
              onPress={() => setScope('all')}
              style={styles.chip}
            />
          </View>
          {isRunning ? (
            <View style={styles.progress}>
              <ActivityIndicator color={colors.accent} />
              <AppText variant="bodyStrong" tone="accent">
                {t('editProgress', { percent: edit.percent, done: edit.processed, total: edit.total })}
              </AppText>
            </View>
          ) : (
            <Button
              title={edit.status === 'done' ? t('editRunAgain') : t('editStart')}
              look="accent"
              Icon={Sun}
              isLoading={isStarting}
              disabled={!queue.length}
              onPress={onRun}
            />
          )}
          {edit.error ? (
            <AppText variant="small" tone="danger">
              {edit.error}
            </AppText>
          ) : null}
        </View>

        <View style={styles.stageHead}>
          <AppText variant="title">{t('editPreviewTitle')}</AppText>
          <AppText variant="small" tone="secondary">
            {focusPhoto?.stem || focusRow?.photoId || '—'}
          </AppText>
        </View>

        <View style={[styles.compare, { width: shownW }]}>
          <View style={styles.half}>
            <AppText variant="caption" tone="secondary" style={styles.label}>
              {t('editBefore')}
            </AppText>
            <View style={styles.frame}>
              {beforePath ? (
                <Image source={{ uri: `file://${beforePath}` }} style={styles.image} resizeMode="contain" />
              ) : (
                <View style={styles.empty}>
                  <ImageOff size={24} strokeWidth={1.5} color={colors.textTertiary} />
                </View>
              )}
            </View>
          </View>
          <View style={styles.half}>
            <AppText variant="caption" tone="secondary" style={styles.label}>
              {t('editAfter')}
            </AppText>
            <View style={styles.frame}>
              {showAfter && afterPath ? (
                <Image source={{ uri: `file://${afterPath}` }} style={styles.image} resizeMode="contain" />
              ) : previewState === 'running' || isRunning ? (
                <View style={styles.empty}>
                  <ActivityIndicator color={colors.accent} />
                  <AppText variant="small" tone="secondary">
                    {t('editRendering')}
                  </AppText>
                </View>
              ) : (
                <View style={styles.empty}>
                  <AppText variant="small" tone="tertiary">
                    {t('editAfterEmpty')}
                  </AppText>
                </View>
              )}
            </View>
          </View>
        </View>

        {queue.length ? (
          <>
            <AppText variant="label" style={styles.stripTitle}>
              {t('editStrip', { count: queue.length })}
            </AppText>
            <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.strip}>
              {queue.map(item => {
                const photo = photos[item.photoId];
                const uri = photo?.thumbPath || photo?.jpegPath || item.thumbPath;
                const on = item.photoId === (focusRow?.photoId || '');
                return (
                  <PressableScale
                    key={item.photoId}
                    onPress={() => setFocusId(item.photoId)}
                    style={[styles.thumb, on && styles.thumbOn]}
                  >
                    {uri ? <Image source={{ uri: `file://${uri}` }} style={styles.thumbImg} resizeMode="cover" /> : null}
                  </PressableScale>
                );
              })}
            </ScrollView>
          </>
        ) : (
          <AppText variant="body" tone="secondary" style={styles.noQueue}>
            {t('editNoQueue')}
          </AppText>
        )}
      </ScrollView>
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  headerPad: { paddingHorizontal: PAD },
  content: { paddingHorizontal: PAD, gap: space.s16 },
  banner: { padding: space.s12, borderRadius: radius.md, backgroundColor: colors.accentSubtle },
  controls: { gap: space.s12 },
  chipRow: { flexDirection: 'row', flexWrap: 'wrap', gap: space.s8 },
  scopeRow: { flexDirection: 'row', gap: space.s8 },
  chip: { flex: 1 },
  progress: { flexDirection: 'row', alignItems: 'center', gap: space.s12 },
  stageHead: { flexDirection: 'row', alignItems: 'baseline', justifyContent: 'space-between' },
  compare: { flexDirection: 'row', gap: space.s8 },
  half: { flex: 1, gap: space.s6 },
  label: { paddingLeft: space.s4 },
  frame: {
    aspectRatio: 3 / 4,
    borderRadius: radius.md,
    overflow: 'hidden',
    backgroundColor: colors.bgMuted,
    borderWidth: 1,
    borderColor: colors.borderSubtle,
  },
  image: { width: '100%', height: '100%' },
  empty: { flex: 1, alignItems: 'center', justifyContent: 'center', gap: space.s8, padding: space.s12 },
  stripTitle: { marginTop: space.s4 },
  strip: { gap: space.s8, paddingVertical: space.s4 },
  thumb: {
    width: STRIP,
    height: STRIP,
    borderRadius: radius.md,
    overflow: 'hidden',
    backgroundColor: colors.bgMuted,
    borderWidth: 2,
    borderColor: 'transparent',
  },
  thumbOn: { borderColor: colors.accent },
  thumbImg: { width: '100%', height: '100%' },
  noQueue: { textAlign: 'center', paddingVertical: space.s24 },
});