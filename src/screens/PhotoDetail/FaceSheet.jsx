import React from 'react';
import { Image, ScrollView, StyleSheet, View } from 'react-native';
import BottomSheet from '../../components/BottomSheet';
import FaceDataRow from './FaceDataRow';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

function fixed(value, digits = 2) {
  return typeof value === 'number' ? value.toFixed(digits) : '–';
}

function degrees(tan) {
  return typeof tan === 'number' ? `${Math.round((Math.atan(tan) * 180) / Math.PI)}°` : '–';
}

// Everything the phone learned about one face: the data the cloud will get.
export default function FaceSheet({ face, number, onClose }) {
  const embedding = face?.embedding || [];
  return (
    <BottomSheet isOpen={Boolean(face)} onClose={onClose} title={t('faceTitle', { number })}>
      {face ? (
        <ScrollView style={styles.scroll} contentContainerStyle={styles.content}>
          <View style={styles.cropRow}>
            <Image source={{ uri: `file://${face.cropPath}` }} style={styles.crop} />
          </View>
          <FaceDataRow label={t('facePerson')} value={face.personId || '–'} />
          <FaceDataRow label={t('faceQualityScore')} value={fixed(face.qualityScore)} />
          <FaceDataRow label={t('faceDetConf')} value={fixed(face.detConf, 3)} />
          <FaceDataRow label={t('faceSharpness')} value={fixed(face.sharpness, 0)} />
          <FaceDataRow label={t('faceSize')} value={`${Math.round(face.faceMinDim || 0)} px`} />
          <FaceDataRow label={t('faceYaw')} value={fixed(face.yawRatio)} />
          <FaceDataRow label={t('faceRoll')} value={degrees(face.rollTan)} />
          <FaceDataRow label={t('faceClean')} value={face.isCleanReference ? t('yes') : t('no')} />
          <FaceDataRow label={t('faceGadget')} value={face.isGadget ? t('yes') : t('no')} />
          <FaceDataRow
            label={t('faceEmbedding')}
            value={t('faceEmbeddingValue', { count: embedding.length, first: fixed(embedding[0], 3) })}
          />
          <FaceDataRow label={t('faceLandmarks')} value={t('faceLandmarksValue')} />
        </ScrollView>
      ) : null}
    </BottomSheet>
  );
}

const styles = StyleSheet.create({
  scroll: { maxHeight: 460 },
  content: { paddingBottom: space.s8 },
  cropRow: { alignItems: 'center', paddingBottom: space.s12 },
  crop: { width: 112, aspectRatio: 1, borderRadius: radius.md, backgroundColor: colors.bgMuted },
});
