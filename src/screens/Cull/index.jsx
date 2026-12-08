import React, { useCallback, useEffect, useMemo, useState } from 'react';
import { FlatList, StyleSheet, View, useWindowDimensions } from 'react-native';
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import { SlidersHorizontal, Sparkles } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import ProgressBar from '../../components/ProgressBar';
import ScreenHeader from '../../components/ScreenHeader';
import CullTile from './CullTile';
import FilterGroups from './FilterGroups';
import PhotoSheet from './PhotoSheet';
import PlanSheet from './PlanSheet';
import ViewBar from './ViewBar';
import { BUCKETS, compositionKind, orientationKind, resolveShootType, sortPhotos } from '../../cull/desktopRules';
import { useCullRows } from '../../cull/useCullRows';
import { usePublishCull } from '../../cull/usePublishCull';
import { refreshCullSession, setCullDecision, startCull } from '../../engine';
import { useCullStore } from '../../store/useCullStore';
import { useEventsStore } from '../../store/useEventsStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, space } from '../../styles/tokens';

const COLUMNS = 3;
const GAP = space.s8;
const PAD = space.s20;

/*
 * The desktop's CullStep on the phone: the cull runs as photos arrive (each is analysed when it
 * lands), the plan decides what is kept, and the filters, sort, tiles and decisions are the
 * desktop's own (src/cull/desktopRules.js).
 */
export default function Cull({ navigation }) {
  const insets = useSafeAreaInsets();
  const { width } = useWindowDimensions();
  const session = useCullStore(state => state.session);
  const decisions = useCullStore(state => state.decisions);
  const plan = useCullStore(state => state.plan);
  const view = useCullStore(state => state.view);
  const eventId = useReceiverStore(state => state.eventId);
  const total = useReceiverStore(state => state.photoOrder.length);
  const eventName = useEventsStore(state => state.events.find(event => event.id === eventId)?.name || '');
  const { rows, counts } = useCullRows();
  usePublishCull(rows);
  const [isPlanOpen, setIsPlanOpen] = useState(false);
  const [focusId, setFocusId] = useState('');

  const isRunning = session.status === 'running';
  const isDone = session.status === 'done';
  const hasRows = rows.length > 0;
  const tileSize = (width - PAD * 2 - GAP * (COLUMNS - 1)) / COLUMNS;

  useEffect(() => {
    refreshCullSession();
  }, []);

  // The category comes from the event name when it names one, as the desktop reads it from the folder.
  useEffect(() => {
    if (!plan.shootType) {
      const fromName = resolveShootType(eventName);
      if (fromName) {
        useCullStore.getState().setPlan({ ...plan, shootType: fromName });
      }
    }
  }, [eventName, plan]);

  const shown = useMemo(() => {
    const visible = new Set(view.visible);
    let list = rows.filter(row => visible.has(row.shownBucket) || (view.mySelectionsOn && row.flag === 'pick'));
    if (view.warningsOnly) {
      list = list.filter(row => row.warning);
    }
    if (view.orientation !== 'all') {
      list = list.filter(row => orientationKind(row) === view.orientation);
    }
    if (view.composition !== 'all') {
      list = list.filter(row => compositionKind(row) === view.composition);
    }
    return sortPhotos(list, view.sort);
  }, [rows, view]);

  const pickCount = useMemo(() => Object.values(decisions).filter(entry => entry.flag === 'pick').length, [decisions]);
  const warningCount = useMemo(() => rows.filter(row => row.warning).length, [rows]);
  const focused = rows.find(row => row.id === focusId) || null;

  const onRun = useCallback(async () => {
    setIsPlanOpen(false);
    await startCull(plan);
  }, [plan]);

  const onView = useCallback(patch => useCullStore.getState().setView(patch), []);

  // The desktop's setBucket: moving back to the engine's own bucket clears the move.
  const onBucket = useCallback(
    bucket => {
      if (!focused) {
        return;
      }
      setCullDecision(focused.id, { bucketOverride: bucket === focused.metricBucket ? '' : bucket });
    },
    [focused],
  );

  const shootLabel = resolveShootType(session.plan?.shootType || plan.shootType);

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.headerPad}>
        <ScreenHeader title={t('cullTitle')} subtitle={t('cullSubtitle', { count: total })} onBack={() => navigation.goBack()} />
      </View>

      <FlatList
        data={isDone ? shown : []}
        keyExtractor={item => item.id}
        numColumns={COLUMNS}
        columnWrapperStyle={styles.column}
        contentContainerStyle={[styles.list, { paddingBottom: insets.bottom + space.s24 }]}
        ListHeaderComponent={
          <View style={styles.header}>
            <View style={styles.actions}>
              <Button
                title={isDone ? t('cullRunAgain') : t('cullStart')}
                look="accent"
                Icon={Sparkles}
                disabled={!total || isRunning}
                onPress={() => (shootLabel ? onRun() : setIsPlanOpen(true))}
                style={styles.flex}
              />
              <Button title={t('cullSettings')} look="secondary" Icon={SlidersHorizontal} onPress={() => setIsPlanOpen(true)} />
            </View>
            <AppText variant="small" tone="secondary">
              {shootLabel ? t('cullPlanLine', { shoot: shootLabel }) : t('cullPickShootHint')}
            </AppText>

            {isRunning ? (
              <View style={styles.progress}>
                <AppText variant="bodyStrong" tone="accent">
                  {t('cullProgress', { percent: session.percent, done: session.processed, total: session.total })}
                </AppText>
                <ProgressBar progress={(session.percent || 0) / 100} />
              </View>
            ) : null}

            {session.error ? (
              <AppText variant="small" tone="danger">
                {session.error}
              </AppText>
            ) : null}

            {isDone && hasRows ? (
              <>
                <FilterGroups counts={counts} view={view} pickCount={pickCount} warningCount={warningCount} onView={onView} />
                <ViewBar view={view} onView={onView} />
                <View style={styles.gridHead}>
                  <AppText variant="title">{t('cullGridTitle')}</AppText>
                  <AppText variant="small" tone="secondary">
                    {t('cullGridCount', { count: shown.length, total: rows.length })}
                  </AppText>
                </View>
              </>
            ) : null}

            {!hasRows && !isRunning ? (
              <View style={styles.empty}>
                <AppText variant="body" tone="secondary">
                  {total ? t('cullEmptyReady') : t('cullEmptyPhotos')}
                </AppText>
              </View>
            ) : null}

            {isDone && hasRows ? (
              <Button title={t('cullGoEdit')} look="primary" onPress={() => navigation.navigate('Edit')} />
            ) : null}
          </View>
        }
        renderItem={({ item }) => (
          <CullTile
            size={tileSize}
            thumbPath={item.thumbPath}
            bucket={item.shownBucket}
            label={`${item.fileName} · ${BUCKETS[item.shownBucket]?.label || ''}`}
            warning={item.warning}
            burstSize={Number(item.burstSize) || 1}
            isDone={isDone}
            stars={item.stars}
            flag={item.flag}
            onOpen={() => setFocusId(item.id)}
          />
        )}
        ListEmptyComponent={
          isDone && hasRows ? (
            <AppText variant="small" tone="tertiary" style={styles.filterEmpty}>
              {t('cullFilterEmpty')}
            </AppText>
          ) : null
        }
        initialNumToRender={18}
        windowSize={7}
        removeClippedSubviews
      />

      <PlanSheet
        isOpen={isPlanOpen}
        plan={plan}
        total={rows.length || total}
        isRunning={isRunning}
        onChange={next => useCullStore.getState().setPlan(next)}
        onRun={onRun}
        onClose={() => setIsPlanOpen(false)}
      />
      <PhotoSheet
        row={focused}
        onClose={() => setFocusId('')}
        onDecide={change => focused && setCullDecision(focused.id, change)}
        onBucket={onBucket}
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
  actions: { flexDirection: 'row', gap: space.s8 },
  flex: { flex: 1 },
  progress: { gap: space.s8, paddingVertical: space.s4 },
  gridHead: { flexDirection: 'row', alignItems: 'baseline', justifyContent: 'space-between', marginTop: space.s4 },
  empty: { paddingVertical: space.s24, alignItems: 'center' },
  filterEmpty: { textAlign: 'center', paddingVertical: space.s16 },
});
