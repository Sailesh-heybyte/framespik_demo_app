import React, { useEffect, useState } from 'react';
import { Image, ScrollView, StyleSheet, View, useWindowDimensions } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import AppText from '../../components/AppText';
import ScreenHeader from '../../components/ScreenHeader';
import FaceBox from './FaceBox';
import FaceSheet from './FaceSheet';
import ScanStatus from './ScanStatus';
import { getFaces } from '../../engine';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const PAD = space.s20;

// One photo, big, with a box on every face the phone found. Tap a box for its data.
export default function PhotoDetail({ navigation, route }) {
  const { photoId } = route.params;
  const { width } = useWindowDimensions();
  const photo = useReceiverStore(state => state.photos[photoId]);
  const scanState = photo?.scanState;
  const [scan, setScan] = useState(null);
  const [selected, setSelected] = useState(-1);

  // The faces file exists once the scan is done; read it again if the photo is re-scanned.
  useEffect(() => {
    if (scanState === 'done') {
      getFaces(photoId).then(setScan);
    }
  }, [photoId, scanState]);

  if (!photo) {
    return null;
  }

  const faces = scan?.faces || [];
  const [imageW, imageH] = scan?.WH || [photo.width || 3, photo.height || 2];
  const shownW = width - PAD * 2;
  const scale = shownW / imageW;
  const source = photo.jpegPath || photo.thumbPath;

  return (
    <SafeAreaView style={styles.safe} edges={['top', 'left', 'right', 'bottom']}>
      <View style={styles.pad}>
        <ScreenHeader
          title={t('photoTitle', { camera: photo.camera, name: photo.stem })}
          onBack={() => navigation.goBack()}
        />
      </View>
      <ScrollView contentContainerStyle={styles.content}>
        <View style={[styles.frame, { width: shownW, height: imageH * scale }]}>
          {source ? (
            <Image
              source={{ uri: `file://${source}` }}
              style={StyleSheet.absoluteFill}
              resizeMode="contain"
              resizeMethod="resize"
            />
          ) : null}
          {faces.map((face, index) => (
            <FaceBox
              key={face.index ?? index}
              face={face}
              number={index + 1}
              scale={scale}
              isSelected={selected === index}
              onPress={() => setSelected(index)}
            />
          ))}
        </View>
        <ScanStatus photo={photo} />
        {photo.starRating ? (
          <AppText variant="small" tone="secondary">
            {t('photoCullLine', {
              stars: photo.starRating,
              role: photo.cullRole || '',
              bucket: photo.bucket || '',
            })}
          </AppText>
        ) : null}
        {photo.editPath ? (
          <AppText variant="small" tone="secondary">
            {t('photoEditLine', {
              kelvin: photo.editTemperatureK ? `${photo.editTemperatureK}K` : 'camera',
              ev: photo.editExposureEv ?? 0,
            })}
          </AppText>
        ) : null}
        {faces.length ? (
          <AppText variant="small" tone="secondary">
            {t('photoTapFace')}
          </AppText>
        ) : null}
      </ScrollView>
      <FaceSheet face={faces[selected]} number={selected + 1} onClose={() => setSelected(-1)} />
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  safe: { flex: 1, backgroundColor: colors.bgApp },
  pad: { paddingHorizontal: PAD },
  content: { paddingHorizontal: PAD, gap: space.s12, paddingBottom: space.s24 },
  frame: { borderRadius: radius.md, overflow: 'hidden', backgroundColor: colors.bgMuted },
});
