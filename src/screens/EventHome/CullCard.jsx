import React from 'react';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeIn, LinearTransition } from 'react-native-reanimated';
import { Sparkles, Sun } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import Card from '../../components/Card';
import PressableScale from '../../components/PressableScale';
import { KEEP_BUCKETS } from '../../cull/constants';
import { useCullStore } from '../../store/useCullStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

function keeperCount(session, decisions) {
  return (session.images || []).filter(row => {
    const override = decisions[row.photoId]?.bucketOverride;
    const bucket = override || row.bucket;
    return KEEP_BUCKETS.has(bucket);
  }).length;
}

export default function CullCard({ navigation }) {
  const total = useReceiverStore(state => state.photoOrder.length);
  const session = useCullStore(state => state.session);
  const decisions = useCullStore(state => state.decisions);
  const edit = useCullStore(state => state.edit);

  if (!total) {
    return null;
  }

  const isRunning = session.status === 'running';
  const isDone = session.status === 'done';
  const keepers = isDone ? keeperCount(session, decisions) : 0;
  const editDone = edit.status === 'done';

  return (
    <Animated.View layout={LinearTransition.duration(260)}>
      <Card>
        <View style={styles.head}>
          <View style={[styles.icon, isDone && styles.iconDone]}>
            <Sparkles size={20} strokeWidth={1.5} color={isDone ? colors.success : colors.accent} />
          </View>
          <View style={styles.flex}>
            <AppText variant="title">{t('cullCardTitle')}</AppText>
            <AppText variant="small" tone="secondary">
              {t('cullCardHint')}
            </AppText>
          </View>
        </View>

        {isRunning ? (
          <AppText variant="label" tone="accent">
            {t('cullProgress', {
              percent: session.percent,
              done: session.processed,
              total: session.total || total,
            })}
          </AppText>
        ) : null}

        {isDone ? (
          <Animated.View entering={FadeIn.duration(300)} style={styles.summary}>
            <AppText variant="label" tone="success">
              {t('cullCardDone', { keepers, total: session.total || total })}
            </AppText>
            {editDone ? (
              <AppText variant="small" tone="secondary">
                {t('cullCardEditDone', { count: edit.processed || keepers })}
              </AppText>
            ) : null}
          </Animated.View>
        ) : null}

        <View style={styles.actions}>
          <Button
            title={isDone ? t('cullCardReview') : t('cullCardOpen')}
            look="accent"
            Icon={Sparkles}
            disabled={isRunning}
            onPress={() => navigation.navigate('Cull')}
            style={styles.flex}
          />
          <PressableScale
            onPress={() => navigation.navigate('Edit')}
            style={styles.editLink}
            accessibilityRole="button"
            disabled={!isDone && !editDone}
          >
            <Sun size={16} strokeWidth={1.5} color={isDone || editDone ? colors.accentText : colors.textTertiary} />
            <AppText variant="label" tone={isDone || editDone ? 'accent' : 'tertiary'}>
              {t('cullCardEdit')}
            </AppText>
          </PressableScale>
        </View>
      </Card>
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
    backgroundColor: colors.accentSubtle,
  },
  iconDone: { backgroundColor: colors.successSubtle },
  flex: { flex: 1 },
  summary: { gap: space.s4 },
  actions: { flexDirection: 'row', alignItems: 'center', gap: space.s12 },
  editLink: { flexDirection: 'row', alignItems: 'center', gap: space.s6, paddingHorizontal: space.s8, paddingVertical: space.s8 },
});