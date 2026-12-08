import React, { useCallback, useEffect, useMemo, useState } from 'react';
import { ActivityIndicator, FlatList, StyleSheet, View, useWindowDimensions } from 'react-native';
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import { Sparkles } from 'lucide-react-native';
import Animated, { FadeIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import ScreenHeader from '../../components/ScreenHeader';
import BucketChips from './BucketChips';
import CullTile from './CullTile';
import { ALL_BUCKETS, STRICTNESS } from '../../cull/constants';
import { refreshCullSession, setCullDecision, startCull } from '../../engine';
import { useCullStore } from '../../store/useCullStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const COLUMNS = 3;
const GAP = space.s6;
const PAD = space.s20;

function bucketCounts(rows, decisions) {
  const counts = Object.fromEntries(ALL_BUCKETS.map(id => [id, 0]));
  rows.forEach(row => {
    const override = decisions[row.photoId]?.bucketOverride;
    const bucket = override || row.bucket || 'maybe';
    if (counts[bucket] !== undefined) {
      counts[bucket] += 1;
    }
  });
  return counts;
}

export default function Cull({ navigation }) {
  const insets = useSafeAreaInsets();
  const { width } = useWindowDimensions();
  const session = useCullStore(state => state.session);
  const decisions = useCullStore(state => state.decisions);
  const activeBuckets = useCullStore(state => state.activeBuckets);
  const nativeCull = useCullStore(state => state.nativeCull);
  const photos = useReceiverStore(state => state.photos);
  const total = useReceiverStore(state => state.photoOrder.length);
  const [strictness, setStrictness] = useState(session.strictness || 'M');
  const [isStarting, setIsStarting] = useState(false);

  const isRunning = session.status === 'running';
  const isDone = session.status === 'done';
  const tileSize = (width - PAD * 2 - GAP * (COLUMNS - 1)) / COLUMNS;

  useEffect(() => {
    refreshCullSession();
    if (!isRunning) {
      return undefined;
    }
    const timer = setInterval(refreshCullSession, 400);
    return () => clearInterval(timer);
  }, [isRunning]);

  const rows = useMemo(() => {
    return (session.images || []).map(row => {
      const photo = photos[row.photoId];
      const decision = decisions[row.photoId] || {};
      const shownBucket = decision.bucketOverride || row.bucket || 'maybe';
      const starRating = decision.starRating ?? row.starRating ?? 0;
      const thumbPath = row.thumbPath || photo?.thumbPath || photo?.jpegPath || '';
      return { ...row, shownBucket, starRating, thumbPath };
    });
  }, [session.images, decisions, photos]);

  const filtered = useMemo(
    () => rows.filter(row => activeBuckets.includes(row.shownBucket)),
    [rows, activeBuckets],
  );

  const counts = useMemo(() => bucketCounts(rows, decisions), [rows, decisions]);

  const onRun = useCallback(async () => {
    setIsStarting(true);
    try {
      await startCull(strictness);
    } finally {
      setIsStarting(false);
    }
  }, [strictness]);

  const onStar = useCallback((photoId, starRating) => {
    setCullDecision(photoId, { starRating });
  }, []);

  const openPhoto = useCallback(photoId => navigation.navigate('PhotoDetail', { photoId }), [navigation]);

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.headerPad}>
        <ScreenHeader title={t('cullTitle')} subtitle={t('cullSubtitle', { count: total })} onBack={() => navigation.goBack()} />
      </View>

      <FlatList
        data={filtered}
        keyExtractor={item => item.photoId}
        numColumns={COLUMNS}
        columnWrapperStyle={styles.column}
        contentContainerStyle={[styles.list, { paddingBottom: insets.bottom + space.s24 }]}
        ListHeaderComponent={
          <View style={styles.header}>
            {nativeCull === false ? (
              <Animated.View entering={FadeIn.duration(240)} style={styles.banner}>
                <AppText variant="small" tone="secondary">
                  {t('cullNativeMissing')}
                </AppText>
              </Animated.View>
            ) : null}

            <View style={styles.strictRow}>
              <AppText variant="label">{t('cullStrictness')}</AppText>
              <View style={styles.strictChips}>
                {STRICTNESS.map(row => (
                  <Button
                    key={row.id}
                    title={t(row.labelKey)}
                    look={strictness === row.id ? 'accent' : 'secondary'}
                    size="sm"
                    disabled={isRunning}
                    onPress={() => setStrictness(row.id)}
                    style={styles.strictBtn}
                  />
                ))}
              </View>
            </View>

            {isRunning ? (
              <View style={styles.progress}>
                <ActivityIndicator color={colors.accent} />
                <AppText variant="bodyStrong" tone="accent">
                  {t('cullProgress', { percent: session.percent, done: session.processed, total: session.total })}
                </AppText>
              </View>
            ) : (
              <Button
                title={isDone ? t('cullRunAgain') : t('cullStart')}
                look="accent"
                Icon={Sparkles}
                isLoading={isStarting}
                disabled={!total}
                onPress={onRun}
              />
            )}

            {session.error ? (
              <AppText variant="small" tone="danger">
                {session.error}
              </AppText>
            ) : null}

            {rows.length ? (
              <>
                <BucketChips
                  counts={counts}
                  activeBuckets={activeBuckets}
                  onToggle={bucket => useCullStore.getState().toggleBucket(bucket)}
                />
                <View style={styles.gridHead}>
                  <AppText variant="title">{t('cullGridTitle')}</AppText>
                  <AppText variant="small" tone="secondary">
                    {t('cullGridCount', { count: filtered.length })}
                  </AppText>
                </View>
                <AppText variant="small" tone="secondary">
                  {t('cullStarHint')}
                </AppText>
              </>
            ) : !isRunning ? (
              <View style={styles.empty}>
                <AppText variant="body" tone="secondary">
                  {total ? t('cullEmptyReady') : t('cullEmptyPhotos')}
                </AppText>
              </View>
            ) : null}

            {isDone ? (
              <Button title={t('cullGoEdit')} look="primary" onPress={() => navigation.navigate('Edit')} />
            ) : null}
          </View>
        }
        renderItem={({ item }) => (
          <CullTile
            size={tileSize}
            thumbPath={item.thumbPath}
            bucket={item.shownBucket}
            starRating={item.starRating}
            onStarPick={level => onStar(item.photoId, level)}
            onOpen={() => openPhoto(item.photoId)}
          />
        )}
        ListEmptyComponent={
          isRunning ? null : (
            <AppText variant="small" tone="tertiary" style={styles.filterEmpty}>
              {rows.length ? t('cullFilterEmpty') : ''}
            </AppText>
          )
        }
        initialNumToRender={18}
        windowSize={7}
        removeClippedSubviews
      />
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  headerPad: { paddingHorizontal: PAD },
  list: { paddingHorizontal: PAD, gap: GAP },
  column: { gap: GAP },
  header: { gap: space.s12, marginBottom: space.s12 },
  banner: {
    padding: space.s12,
    borderRadius: radius.md,
    backgroundColor: colors.accentSubtle,
  },
  strictRow: { gap: space.s8 },
  strictChips: { flexDirection: 'row', flexWrap: 'wrap', gap: space.s8 },
  strictBtn: { flexGrow: 1 },
  progress: { flexDirection: 'row', alignItems: 'center', gap: space.s12, paddingVertical: space.s8 },
  gridHead: { flexDirection: 'row', alignItems: 'baseline', justifyContent: 'space-between', marginTop: space.s4 },
  empty: { paddingVertical: space.s24, alignItems: 'center' },
  filterEmpty: { textAlign: 'center', paddingVertical: space.s16 },
});