import React, { useMemo } from 'react';
import { ScrollView, StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import Chip from './Chip';
import { BUCKETS } from '../../cull/desktopRules';
import { BUCKET_COLORS } from '../../cull/constants';
import { t } from '../../i18n';
import { space } from '../../styles/tokens';

const AI_BUCKETS = ['selected', 'highlight'];

/*
 * The desktop's filter rail: AI selections (Selected, Highlights), For review (Blurred, Closed
 * eyes, and Duplicates / Maybe when there are any), My selections and Warnings only.
 * A group chip turns its whole group on, or off when any of it is on.
 */
export default function FilterGroups({ counts, view, pickCount, warningCount, onView }) {
  const visible = useMemo(() => new Set(view.visible), [view.visible]);
  const reviewBuckets = useMemo(() => {
    const list = ['blurry', 'closedEyes'];
    if (counts.duplicate) list.push('duplicate');
    if (counts.maybe) list.push('maybe');
    return list;
  }, [counts.duplicate, counts.maybe]);

  const total = list => list.reduce((sum, bucket) => sum + (counts[bucket] || 0), 0);
  const groupState = list => {
    const on = list.filter(bucket => visible.has(bucket)).length;
    return { isOn: on === list.length, isPartial: on > 0 && on < list.length };
  };
  const toggleGroup = list => {
    const next = new Set(visible);
    if (list.some(bucket => next.has(bucket))) {
      list.forEach(bucket => next.delete(bucket));
    } else {
      list.forEach(bucket => next.add(bucket));
    }
    onView({ visible: [...next], warningsOnly: false });
  };
  const toggleBucket = bucket => {
    const next = new Set(visible);
    if (next.has(bucket)) {
      next.delete(bucket);
    } else {
      next.add(bucket);
    }
    onView({ visible: [...next], warningsOnly: false });
  };

  const row = (title, list) => (
    <View style={styles.group}>
      <AppText variant="caption" tone="tertiary">
        {title}
      </AppText>
      <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.row}>
        <Chip label={t('cullAll')} count={total(list)} {...groupState(list)} onPress={() => toggleGroup(list)} />
        {list.map(bucket => (
          <Chip
            key={bucket}
            label={BUCKETS[bucket].label}
            count={counts[bucket] || 0}
            dotColor={BUCKET_COLORS[bucket].dot}
            isOn={visible.has(bucket)}
            onPress={() => toggleBucket(bucket)}
          />
        ))}
      </ScrollView>
    </View>
  );

  return (
    <View style={styles.root}>
      {row(t('cullGroupAi'), AI_BUCKETS)}
      {row(t('cullGroupReview'), reviewBuckets)}
      <View style={styles.row}>
        <Chip
          label={t('cullMySelections')}
          count={pickCount}
          isOn={view.mySelectionsOn}
          onPress={() => onView({ mySelectionsOn: !view.mySelectionsOn })}
        />
        <Chip
          label={t('cullWarningsOnly')}
          count={warningCount}
          isOn={view.warningsOnly}
          disabled={!warningCount}
          onPress={() => onView({ warningsOnly: !view.warningsOnly })}
        />
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  root: { gap: space.s12 },
  group: { gap: space.s6 },
  row: { flexDirection: 'row', gap: space.s8 },
});
