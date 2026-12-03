import React, { useEffect, useState } from 'react';
import { FlatList, StyleSheet, View } from 'react-native';
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import Animated, { FadeIn } from 'react-native-reanimated';
import { Plus } from 'lucide-react-native';
import AppText from '../../components/AppText';
import Button from '../../components/Button';
import Card from '../../components/Card';
import EngineStatus from '../../components/EngineStatus';
import ListGap from '../../components/ListGap';
import CreateEventSheet from './CreateEventSheet';
import EventRow from './EventRow';
import { useEventsStore } from '../../store/useEventsStore';
import { t } from '../../i18n';
import { colors, space } from '../../styles/tokens';

export default function Events({ navigation }) {
  const insets = useSafeAreaInsets();
  const events = useEventsStore(state => state.events);
  const isLoaded = useEventsStore(state => state.isLoaded);
  const loadEvents = useEventsStore(state => state.loadEvents);
  const [isCreating, setIsCreating] = useState(false);

  useEffect(() => {
    loadEvents();
  }, [loadEvents]);

  function openEvent(event) {
    navigation.navigate('EventHome', { eventId: event.id });
  }

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.head}>
        <AppText variant="caption" tone="accent">
          {t('appName')}
        </AppText>
        <AppText variant="display">{t('eventsTitle')}</AppText>
        <AppText variant="small" tone="secondary">
          {t('eventsTestMode')}
        </AppText>
      </View>

      <FlatList
        data={events}
        keyExtractor={item => item.id}
        renderItem={({ item, index }) => <EventRow event={item} index={index} onPress={() => openEvent(item)} />}
        contentContainerStyle={[styles.list, { paddingBottom: insets.bottom + 120 }]}
        ItemSeparatorComponent={ListGap}
        ListEmptyComponent={
          isLoaded ? (
            <Animated.View entering={FadeIn.duration(400)}>
              <Card>
                <AppText variant="title">{t('eventsEmptyTitle')}</AppText>
                <AppText variant="body" tone="secondary">
                  {t('eventsEmptyText')}
                </AppText>
              </Card>
            </Animated.View>
          ) : null
        }
        ListFooterComponent={<EngineStatus />}
        ListFooterComponentStyle={styles.footer}
      />

      <View style={[styles.bottom, { paddingBottom: insets.bottom + space.s16 }]}>
        <Button title={t('createDemoEvent')} Icon={Plus} onPress={() => setIsCreating(true)} />
      </View>

      <CreateEventSheet
        isOpen={isCreating}
        onClose={() => setIsCreating(false)}
        onCreated={event => {
          setIsCreating(false);
          openEvent(event);
        }}
      />
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  head: { paddingHorizontal: space.s20, paddingTop: space.s16, paddingBottom: space.s16, gap: space.s4 },
  list: { paddingHorizontal: space.s20 },
  footer: { marginTop: space.s24 },
  bottom: { position: 'absolute', left: 0, right: 0, bottom: 0, paddingHorizontal: space.s20, paddingTop: space.s12, backgroundColor: colors.bgApp },
});
