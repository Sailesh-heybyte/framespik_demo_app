import React from 'react';
import { Image, StyleSheet, View } from 'react-native';
import Animated, { ZoomIn } from 'react-native-reanimated';
import AppText from '../../components/AppText';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

// One person found in the photos: their best face, round, with how many photos they are in.
export default function PersonChip({ person }) {
  return (
    <Animated.View entering={ZoomIn.springify().damping(16)} style={styles.chip}>
      <View style={styles.ring}>
        {person.coverCrop ? <Image source={{ uri: `file://${person.coverCrop}` }} style={styles.face} /> : null}
      </View>
      <AppText variant="caption" tone="secondary">
        {person.photoCount === 1 ? t('personPhoto') : t('personPhotos', { count: person.photoCount })}
      </AppText>
    </Animated.View>
  );
}

const styles = StyleSheet.create({
  chip: { alignItems: 'center', gap: space.s4, width: 64 },
  ring: {
    width: 56,
    aspectRatio: 1,
    borderRadius: radius.full,
    padding: 2,
    borderWidth: 2,
    borderColor: colors.accent,
    overflow: 'hidden',
  },
  face: { flex: 1, borderRadius: radius.full, backgroundColor: colors.bgMuted },
});
