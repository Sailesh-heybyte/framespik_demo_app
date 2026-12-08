import React, { useCallback, useEffect, useState } from 'react';
import { FlatList, StyleSheet, View, useWindowDimensions } from 'react-native';
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import AppText from '../../components/AppText';
import ScreenHeader from '../../components/ScreenHeader';
import CameraList from './CameraList';
import FailureNote from './FailureNote';
import ModelBanner from './ModelBanner';
import PeopleStrip from './PeopleStrip';
import PhotoTile from './PhotoTile';
import ReceiverCard from './ReceiverCard';
import SonySetupSheet from './SonySetupSheet';
import UploadCard from './UploadCard';
import CullCard from './CullCard';
import WaitingState from './WaitingState';
import { openEvent, refreshReceiverInfo } from '../../engine';
import { useEventsStore } from '../../store/useEventsStore';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { formatDate } from '../../utils/format';
import { colors, space } from '../../styles/tokens';

const COLUMNS = 3;
const GAP = space.s6;
const PAD = space.s20;
// The hotspot address appears a moment after the hotspot is switched on.
const INFO_REFRESH_MS = 3000;

// One event: receive from the camera, then every photo as it lands.
export default function EventHome({ navigation, route }) {
  const { eventId } = route.params;
  const insets = useSafeAreaInsets();
  const { width } = useWindowDimensions();
  const event = useEventsStore(state => state.events.find(item => item.id === eventId));
  const photoOrder = useReceiverStore(state => state.photoOrder);
  const isOn = useReceiverStore(state => state.status === 'on');
  const [isSetupOpen, setIsSetupOpen] = useState(false);

  useEffect(() => {
    if (event) {
      openEvent(event);
    }
    // Only when another event is opened.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [eventId]);

  useEffect(() => {
    if (!isOn) {
      return undefined;
    }
    const timer = setInterval(refreshReceiverInfo, INFO_REFRESH_MS);
    return () => clearInterval(timer);
  }, [isOn]);

  const openPhoto = useCallback(photoId => navigation.navigate('PhotoDetail', { photoId }), [navigation]);

  if (!event) {
    return null;
  }

  const tileSize = (width - PAD * 2 - GAP * (COLUMNS - 1)) / COLUMNS;

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right']}>
      <View style={styles.headerPad}>
        <ScreenHeader
          title={event.name}
          subtitle={t('eventCreatedOn', { date: formatDate(event.createdAt) })}
          onBack={() => navigation.goBack()}
        />
      </View>
      <FlatList
        data={photoOrder}
        keyExtractor={item => item}
        numColumns={COLUMNS}
        renderItem={({ item }) => <PhotoTile id={item} size={tileSize} onOpen={openPhoto} />}
        columnWrapperStyle={styles.column}
        contentContainerStyle={[styles.list, { paddingBottom: insets.bottom + space.s24 }]}
        ListHeaderComponent={
          <View style={styles.header}>
            <ReceiverCard event={event} onOpenSetup={() => setIsSetupOpen(true)} />
            <UploadCard />
            <CullCard navigation={navigation} />
            <CameraList />
            <FailureNote />
            <ModelBanner />
            <PeopleStrip />
            {photoOrder.length ? (
              <View style={styles.photosHead}>
                <AppText variant="title">{t('photosTitle')}</AppText>
                <AppText variant="small" tone="secondary">
                  {t('photosCount', { count: photoOrder.length })}
                </AppText>
              </View>
            ) : null}
          </View>
        }
        ListEmptyComponent={<WaitingState />}
        initialNumToRender={18}
        windowSize={7}
        removeClippedSubviews
      />
      <SonySetupSheet isOpen={isSetupOpen} onClose={() => setIsSetupOpen(false)} />
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  headerPad: { paddingHorizontal: PAD },
  list: { paddingHorizontal: PAD, gap: GAP },
  column: { gap: GAP },
  header: { gap: space.s12, marginBottom: space.s12 },
  photosHead: { flexDirection: 'row', alignItems: 'baseline', justifyContent: 'space-between', marginTop: space.s8 },
});
