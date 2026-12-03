import React from 'react';
import { FlatList, StyleSheet, View } from 'react-native';
import AppText from '../../components/AppText';
import PersonChip from './PersonChip';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { space } from '../../styles/tokens';

// Everyone the face scan found so far, most photos first.
export default function PeopleStrip() {
  const people = useReceiverStore(state => state.people);
  if (!people.length) {
    return null;
  }
  return (
    <View style={styles.box}>
      <View style={styles.head}>
        <AppText variant="title">{t('peopleTitle')}</AppText>
        <AppText variant="small" tone="secondary">
          {t('peopleCount', { count: people.length })}
        </AppText>
      </View>
      <FlatList
        horizontal
        data={people}
        keyExtractor={item => item.id}
        renderItem={({ item }) => <PersonChip person={item} />}
        showsHorizontalScrollIndicator={false}
        contentContainerStyle={styles.list}
      />
    </View>
  );
}

const styles = StyleSheet.create({
  box: { gap: space.s8 },
  head: { flexDirection: 'row', alignItems: 'baseline', justifyContent: 'space-between' },
  list: { gap: space.s8 },
});
