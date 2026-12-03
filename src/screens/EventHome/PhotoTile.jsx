import React, { memo } from 'react';
import { Image, StyleSheet, View } from 'react-native';
import Animated, { ZoomIn } from 'react-native-reanimated';
import { CloudCheck, ImageOff } from 'lucide-react-native';
import AppText from '../../components/AppText';
import PressableScale from '../../components/PressableScale';
import Shimmer from '../../components/Shimmer';
import ScanBadge from './ScanBadge';
import { useReceiverStore } from '../../store/useReceiverStore';
import { t } from '../../i18n';
import { colors, radius, space } from '../../styles/tokens';

const BUSY = ['queued', 'scanning'];

function kindLabel(photo) {
  if (photo.jpegPath && photo.rawPath) {
    return t('kindRawJpeg');
  }
  return photo.rawPath ? t('kindRaw') : t('kindJpeg');
}

// One photo in the grid. New photos pop in; a soft shimmer while faces are scanned.
function PhotoTile({ id, size, onOpen }) {
  const photo = useReceiverStore(state => state.photos[id]);
  if (!photo) {
    return null;
  }
  return (
    <Animated.View entering={ZoomIn.springify().damping(18)} style={{ width: size }}>
      <PressableScale onPress={() => onOpen(id)} style={styles.tile} accessibilityRole="button">
        {photo.thumbPath ? (
          <Image source={{ uri: `file://${photo.thumbPath}` }} style={styles.image} resizeMode="cover" />
        ) : (
          <View style={styles.empty}>
            <ImageOff size={20} strokeWidth={1.5} color={colors.textTertiary} />
          </View>
        )}
        {BUSY.includes(photo.scanState) ? <Shimmer /> : null}
        <ScanBadge photo={photo} />
        <View style={styles.badge}>
          <AppText variant="caption" tone="inverse">
            {kindLabel(photo)}
          </AppText>
        </View>
        {photo.uploadState === 'done' ? (
          <Animated.View entering={ZoomIn.springify().damping(14)} style={styles.uploaded}>
            <CloudCheck size={14} strokeWidth={2} color={colors.textOnAccent} />
          </Animated.View>
        ) : null}
      </PressableScale>
    </Animated.View>
  );
}

export default memo(PhotoTile);

const styles = StyleSheet.create({
  tile: { aspectRatio: 1, borderRadius: radius.md, overflow: 'hidden', backgroundColor: colors.bgMuted },
  image: { ...StyleSheet.absoluteFill },
  empty: { flex: 1, alignItems: 'center', justifyContent: 'center' },
  badge: {
    position: 'absolute',
    left: space.s6,
    bottom: space.s6,
    paddingHorizontal: space.s6,
    paddingVertical: space.s2,
    borderRadius: radius.full,
    backgroundColor: colors.scrim,
  },
  uploaded: {
    position: 'absolute',
    right: space.s6,
    bottom: space.s6,
    padding: space.s4,
    borderRadius: radius.full,
    backgroundColor: colors.success,
  },
});
