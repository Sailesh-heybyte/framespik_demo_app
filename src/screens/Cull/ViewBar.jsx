import React from 'react';
import { ScrollView, StyleSheet } from 'react-native';
import Chip from './Chip';
import { COMPOSITION_FILTERS, ORIENTATION_FILTERS, SORTS } from '../../cull/desktopRules';
import { t } from '../../i18n';
import { space } from '../../styles/tokens';

// The desktop's sort and view filters: sort order, orientation and people in frame.
export default function ViewBar({ view, onView }) {
  return (
    <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.row}>
      {SORTS.map(sort => (
        <Chip
          key={`sort-${sort.id}`}
          label={sort.label}
          isOn={view.sort === sort.id}
          onPress={() => onView({ sort: sort.id })}
        />
      ))}
      {ORIENTATION_FILTERS.map(([id, label]) => (
        <Chip
          key={`orient-${id}`}
          label={id === 'all' ? t('cullAnyOrientation') : label}
          isOn={view.orientation === id}
          onPress={() => onView({ orientation: id })}
        />
      ))}
      {COMPOSITION_FILTERS.map(([id, label]) => (
        <Chip
          key={`people-${id}`}
          label={id === 'all' ? t('cullAnyPeople') : label}
          isOn={view.composition === id}
          onPress={() => onView({ composition: id })}
        />
      ))}
    </ScrollView>
  );
}

const styles = StyleSheet.create({
  row: { gap: space.s8 },
});
